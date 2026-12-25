#include "loathe/dashboard.hpp"
#include "core/internal.hpp"
#include "loathe/log.hpp"
#include "loathe/settings.hpp"
#include "loathe/util.hpp"
#include "server/api.hpp"
#include "server/sha1.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace loathe::dashboard {

namespace {

struct Client
{
    SOCKET s = INVALID_SOCKET;
    bool ws = false;
    // Outgoing websocket frames, drained by write_loop so no caller ever waits on the network.
    std::mutex out_mutex;
    std::condition_variable out_changed;
    std::deque<std::pair<std::string, std::string>> out;  // event name ("" for an answer), frame
    size_t logs = 0;     // queued log events
    size_t answers = 0;  // queued or sending answers
    bool closed = false;
    // Guarded by g_mutex: what accept_loop may drop when the slots are full.
    uint64_t age = 0;
    bool keyed = false;
    bool dropped = false;
};

std::mutex g_mutex;
// Held through all of start() and stop(), joins included, so a start cannot assign onto a
// thread that stop has not joined yet. The threads stop() joins never take it.
std::mutex g_life;
std::atomic<bool> g_running{ false };
std::string g_error;  // why the last start failed, guarded by g_mutex
SOCKET g_listen = INVALID_SOCKET;
int g_port = 0;
std::string g_token;
// Never destroyed: at process exit Windows has already killed this thread, and
// destroying a joinable std::thread would call std::terminate.
std::thread& g_accept = *new std::thread;
std::thread& g_watchdog = *new std::thread;
std::map<SOCKET, std::shared_ptr<Client>> g_clients;
std::atomic<ULONGLONG> g_last_activity{ 0 };
std::string g_page;  // gzipped dashboard
std::string g_csp;   // its Content Security Policy, made by the dashboard build

std::string random_token()
{
    uint8_t b[16];
    // No guessable fallback: without a real random key the server does not start.
    if (BCryptGenRandom(nullptr, b, sizeof b, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
    std::string out;
    for (auto x : b) out += std::format("{:02x}", x);
    return out;
}

// shutdown alone does not wake a thread already blocked in recv or send on Windows.
void cut(SOCKET s)
{
    shutdown(s, SD_BOTH);
    CancelIoEx(reinterpret_cast<HANDLE>(s), nullptr);
}

bool send_all(SOCKET s, const char* data, size_t n)
{
    while (n) {
        int w = send(s, data, (int)std::min<size_t>(n, 1 << 16), 0);  // small pieces, so SO_SNDTIMEO measures progress
        if (w <= 0) return false;
        data += w;
        n -= w;
    }
    return true;
}

std::string frame(uint8_t opcode, const std::string& payload)
{
    std::string f;
    f += (char)(0x80 | opcode);
    if (payload.size() < 126) f += (char)payload.size();
    else if (payload.size() < 65536) {
        f += (char)126;
        f += (char)(payload.size() >> 8);
        f += (char)(payload.size() & 0xFF);
    } else {
        f += (char)127;
        for (int i = 7; i >= 0; i--) f += (char)((uint64_t)payload.size() >> (i * 8) & 0xFF);
    }
    f += payload;
    return f;
}

// Queues a frame for this client. Memory stays bounded while it is not reading: it keeps as many log
// lines as log::recent does, and only the newest of each other event, which all describe current state.
void queue(Client& c, const std::string& event, std::string f)
{
    std::lock_guard lock(c.out_mutex);
    if (c.closed) return;
    if (event.empty()) c.answers++;
    else if (event != "log") std::erase_if(c.out, [&](auto& m) { return m.first == event; });
    else if (c.logs == 2000) c.out.erase(std::find_if(c.out.begin(), c.out.end(), [](auto& m) { return m.first == "log"; }));
    else c.logs++;
    c.out.emplace_back(event, std::move(f));
    c.out_changed.notify_all();
}

// Sends an answer and waits for it to leave, so a client cannot make requests faster than it reads.
void answer(Client& c, uint8_t opcode, const std::string& payload)
{
    queue(c, "", frame(opcode, payload));
    std::unique_lock lock(c.out_mutex);
    c.out_changed.wait(lock, [&] { return c.closed || !c.answers; });
}

// Nothing in here may log: a log line is queued on this same client.
void write_loop(Client& c)
{
    std::unique_lock lock(c.out_mutex);
    while (true) {
        c.out_changed.wait(lock, [&] { return c.closed || !c.out.empty(); });
        if (c.closed) return;
        auto [event, f] = std::move(c.out.front());
        c.out.pop_front();
        if (event == "log") c.logs--;
        lock.unlock();
        bool sent = send_all(c.s, f.data(), f.size());
        lock.lock();
        if (event.empty()) c.answers--;
        if (!sent) {
            c.closed = true;
            cut(c.s);  // wakes ws_loop
        }
        c.out_changed.notify_all();
    }
}

// Runs write_loop for as long as ws_loop does, however that ends.
struct Writer
{
    Client& c;
    std::thread t{ write_loop, std::ref(c) };
    ~Writer()
    {
        {
            std::lock_guard lock(c.out_mutex);
            c.closed = true;
        }
        c.out_changed.notify_all();
        cut(c.s);  // a send that is stuck returns
        t.join();
    }
};

bool recv_exact(SOCKET s, char* out, size_t n)
{
    while (n) {
        int r = recv(s, out, (int)n, 0);
        if (r <= 0) return false;
        out += r;
        n -= r;
    }
    return true;
}

void http_reply(SOCKET s, const char* status, const char* type, const std::string& body, const char* extra = "")
{
    std::string head = std::format(
        "HTTP/1.1 {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nCache-Control: no-store\r\n"
        "X-Frame-Options: DENY\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n{}\r\n",
        status, type, body.size(), extra);
    send_all(s, head.data(), head.size());
    send_all(s, body.data(), body.size());
}

std::string header(const std::string& req, const std::string& name)
{
    std::string l = util::lower(req);
    auto p = l.find("\r\n" + util::lower(name) + ":");
    if (p == std::string::npos) return {};
    p += name.size() + 3;
    auto e = req.find("\r\n", p);
    return util::trim(req.substr(p, e - p));
}

std::string query(const std::string& path, const std::string& key)
{
    auto q = path.find('?');
    if (q == std::string::npos) return {};
    for (auto& kv : util::split(path.substr(q + 1), '&')) {
        auto eq = kv.find('=');
        if (eq != std::string::npos && kv.substr(0, eq) == key) return kv.substr(eq + 1);
    }
    return {};
}

bool host_ok(const std::string& host)
{
    // Blocks DNS rebinding: only our own loopback names are accepted.
    return host == std::format("127.0.0.1:{}", g_port) || host == std::format("localhost:{}", g_port);
}

bool origin_ok(const std::string& origin)
{
    return origin.empty() || origin == std::format("http://127.0.0.1:{}", g_port) || origin == std::format("http://localhost:{}", g_port);
}

// How deep a request may nest, counting its own braces. Copying or dumping JSON recurses once per
// level, so a far deeper one would overflow the game's stack.
constexpr int kMaxDepth = 256;

// Reads the raw text, before anything recursive sees it. Brackets inside strings are only text.
bool too_deep(const std::string& text)
{
    int depth = 0;
    bool in_string = false;
    for (size_t i = 0; i < text.size(); i++) {
        char ch = text[i];
        if (in_string) {
            if (ch == '\\') i++;
            else if (ch == '"') in_string = false;
        } else if (ch == '"') in_string = true;
        else if (ch == '[' || ch == '{') {
            if (++depth > kMaxDepth) return true;
        } else if (ch == ']' || ch == '}') depth--;
    }
    return false;
}

// Refuses such a request. Its id is read without building the nested part, so the caller hears at once.
json refuse_deep(const std::string& text)
{
    json res = { { "ok", false }, { "error", std::format("the request is nested more than {} levels deep", kMaxDepth) } };
    json top = json::parse(text, [](int depth, json::parse_event_t, json&) { return depth < 2; }, false);
    if (top.is_object() && top.contains("id") && top["id"].is_primitive()) res["id"] = top["id"];
    return res;
}

void ws_loop(std::shared_ptr<Client> c)
{
    while (g_running) {
        char h[2];
        if (!recv_exact(c->s, h, 2)) break;
        uint8_t op = h[0] & 0x0F;
        bool masked = h[1] & 0x80;
        uint64_t len = h[1] & 0x7F;
        if (len == 126) {
            char b[2];
            if (!recv_exact(c->s, b, 2)) break;
            len = (uint8_t)b[0] << 8 | (uint8_t)b[1];
        } else if (len == 127) {
            char b[8];
            if (!recv_exact(c->s, b, 8)) break;
            len = 0;
            for (int i = 0; i < 8; i++) len = len << 8 | (uint8_t)b[i];
        }
        if (len > (8u << 20) || !masked) break;  // A shared menu's definitions are the biggest request. Browsers always mask.
        char mask[4];
        if (!recv_exact(c->s, mask, 4)) break;
        std::string payload(len, '\0');
        if (len && !recv_exact(c->s, payload.data(), len)) break;
        for (size_t i = 0; i < len; i++) payload[i] ^= mask[i % 4];
        if (op == 0x8) { answer(*c, 0x8, ""); break; }
        if (op == 0x9) { answer(*c, 0xA, payload); continue; }
        if (op != 0x1) continue;
        touch();
        json res;
        if (too_deep(payload)) res = refuse_deep(payload);
        else if (json req = json::parse(payload, nullptr, false); req.is_discarded()) res = { { "ok", false }, { "error", "not JSON" } };
        else res = api::handle(req);
        answer(*c, 0x1, res.dump(-1, ' ', false, json::error_handler_t::replace));
    }
}

void serve_one(const std::shared_ptr<Client>& c);

// Runs one connection. Nothing thrown here may reach the thread boundary, or the
// whole game would close, so everything is caught.
void serve(std::shared_ptr<Client> c)
{
    try {
        serve_one(c);
    } catch (const std::exception& e) {
        log::warn("Dashboard", "Connection dropped: {}", e.what());
    } catch (...) {
        log::warn("Dashboard", "Connection dropped");
    }
    // Forget it first: once closed, the handle value can be reused by the next connection.
    {
        std::lock_guard lock(g_mutex);
        g_clients.erase(c->s);
    }
    closesocket(c->s);
}

void serve_one(const std::shared_ptr<Client>& c)
{
    // A client that connects and sends nothing must not hold a slot forever.
    // One deadline for all the headers: a byte now and then does not buy more time.
    const ULONGLONG deadline = GetTickCount64() + 10000;
    std::string req;
    char buf[4096];
    while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        DWORD left = (DWORD)(deadline - now);
        setsockopt(c->s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&left, sizeof left);
        int r = recv(c->s, buf, sizeof buf, 0);
        if (r <= 0) break;
        req.append(buf, r);
    }
    auto end = req.find("\r\n\r\n");
    if (end == std::string::npos || end + 4 > 16384) {
        http_reply(c->s, "400 Bad Request", "text/plain", "Invalid headers.");
        return;
    }
    req.resize(end + 4);
    auto line_end = req.find("\r\n");
    auto parts = util::split(req.substr(0, line_end), ' ');
    if (parts.size() < 2 || parts[0] != "GET") {
        http_reply(c->s, "405 Method Not Allowed", "text/plain", "Only GET is supported.");
    } else if (!host_ok(header(req, "host"))) {
        http_reply(c->s, "403 Forbidden", "text/plain", "Wrong host.");
    } else {
        std::string path = parts[1];
        std::string route = path.substr(0, path.find('?'));
        bool token_ok = !g_token.empty() && query(path, "t") == g_token;
        if (token_ok) {
            std::lock_guard lock(g_mutex);
            c->keyed = true;
        }
        if (route == "/ws" && util::lower(header(req, "upgrade")) == "websocket") {
            if (!token_ok || !origin_ok(header(req, "origin"))) {
                http_reply(c->s, "403 Forbidden", "text/plain", "Not allowed.");
            } else {
                std::string accept = server::base64(server::sha1(header(req, "sec-websocket-key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
                std::string head = std::format("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {}\r\n\r\n", accept);
                send_all(c->s, head.data(), head.size());
                DWORD forever = 0;  // an open dashboard can be quiet for a long time
                setsockopt(c->s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&forever, sizeof forever);
                // Only a socket that takes nothing for five minutes is given up on.
                DWORD stalled = 300000;
                setsockopt(c->s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&stalled, sizeof stalled);
                {
                    std::lock_guard lock(g_mutex);
                    c->ws = true;
                }
                log::info("Dashboard", "Dashboard connected");
                {
                    Writer writer{ *c };
                    ws_loop(c);
                }
                log::info("Dashboard", "Dashboard disconnected");
            }
        } else if (route == "/" || route == "/index.html") {
            if (!token_ok) {
                http_reply(c->s, "403 Forbidden", "text/html; charset=utf-8",
                           "<!doctype html><meta charset=utf-8><title>Dashboard</title><body style=\"font:15px system-ui;background:#0f1218;color:#e6e9ef;padding:40px\">"
                           "<h2>This link needs its key</h2><p>Open the dashboard from the game (default Ctrl+F8).</p>");
            } else if (g_page.empty() || g_csp.empty()) {
                http_reply(c->s, "404 Not Found", "text/plain", "This build has no dashboard.");
            } else {
                touch();
                http_reply(c->s, "200 OK", "text/html; charset=utf-8", g_page,
                           ("Content-Encoding: gzip\r\nContent-Security-Policy: " + g_csp + "\r\n").c_str());
            }
        } else if (route == "/export") {
            // The exported menu DLL. Needs the key, and only the dashboard page itself may ask:
            // a request from another site is refused even if it somehow has the key.
            std::string site = util::lower(header(req, "sec-fetch-site"));
            if (!token_ok || !origin_ok(header(req, "origin")) || (!site.empty() && site != "same-origin" && site != "none")) {
                http_reply(c->s, "403 Forbidden", "text/plain", "Not allowed.");
            } else {
                touch();
                std::string why;
                std::string bytes = detail::build_export(why);
                if (bytes.empty()) {
                    http_reply(c->s, "409 Conflict", "text/plain; charset=utf-8", why.empty() ? "Could not export the menu." : why);
                } else {
                    std::string name = detail::export_file_name();
                    for (char& ch : name)
                        if (ch == '"' || ch == '\\' || ch < 0x20) ch = '_';
                    http_reply(c->s, "200 OK", "application/octet-stream", bytes, std::format("Content-Disposition: attachment; filename=\"{}\"\r\n", name).c_str());
                }
            }
        } else if (route == "/health") {
            http_reply(c->s, "200 OK", "application/json", token_ok ? R"({"ok":true})" : R"({"ok":false})");
        } else {
            http_reply(c->s, "404 Not Found", "text/plain", "Not found.");
        }
    }
}

void accept_loop()
{
    uint64_t age = 0;
    while (g_running) {
        SOCKET s = accept(g_listen, nullptr, nullptr);
        if (s == INVALID_SOCKET) break;
        auto c = std::make_shared<Client>();
        c->s = s;
        c->age = ++age;
        {
            std::lock_guard lock(g_mutex);
            // Full: the oldest connection without the key makes room. One with it is never dropped.
            size_t live = 0;
            Client* stranger = nullptr;
            for (auto& [_, o] : g_clients) {
                if (o->dropped) continue;
                live++;
                if (!o->keyed && (!stranger || o->age < stranger->age)) stranger = o.get();
            }
            if (live >= 16) {
                if (!stranger) { closesocket(s); continue; }
                stranger->dropped = true;
                cut(stranger->s);
            }
            g_clients[s] = c;
        }
        std::thread(serve, c).detach();
    }
}

BOOL CALLBACK find_main_window(HWND h, LPARAM p)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) {
        *reinterpret_cast<HWND*>(p) = h;
        return FALSE;
    }
    return TRUE;
}

void watchdog()
{
    HWND main = nullptr;
    ULONGLONG hung_since = 0;
    while (g_running) {
        for (int i = 0; i < 50 && g_running; i++) Sleep(100);
        if (!g_running) break;
        auto s = settings::get();
        ULONGLONG idle = GetTickCount64() - g_last_activity.load();
        if (idle > (ULONGLONG)s.idle_minutes * 60000) {
            log::info("Dashboard", "Nothing happened for {} minute{}, stopping the dashboard server. Press {} to start it again.",
                      s.idle_minutes, s.idle_minutes == 1 ? "" : "s", s.key_dashboard);
            std::thread(stop).detach();
            return;
        }
        // A game window that stops answering for a minute counts as a crash or hang.
        if (!main || !IsWindow(main)) {
            EnumWindows(find_main_window, reinterpret_cast<LPARAM>(&main));
        }
        if (main && IsHungAppWindow(main)) {
            if (!hung_since) hung_since = GetTickCount64();
            if (GetTickCount64() - hung_since > 60000) {
                log::warn("Dashboard", "The game window stopped responding, stopping the dashboard server");
                std::thread(stop).detach();
                return;
            }
        } else {
            hung_since = 0;
        }
    }
}

void broadcast(const std::string& event, const json& data)
{
    if (!g_running) return;
    std::string msg = json{ { "event", event }, { "data", data } }.dump(-1, ' ', false, json::error_handler_t::replace);
    std::vector<std::shared_ptr<Client>> list;
    {
        std::lock_guard lock(g_mutex);
        for (auto& [s, c] : g_clients)
            if (c->ws) list.push_back(c);
    }
    for (auto& c : list) queue(*c, event, frame(0x1, msg));
}

}

bool start()
{
    std::lock_guard life(g_life);
    // Logging can call back into broadcast(), so nothing below logs while holding g_mutex.
    std::unique_lock lock(g_mutex);
    if (g_running) return true;
    if (!detail::mod().dashboard) return false;
    if (g_page.empty())
        if (auto p = detail::resource("DASHBOARD")) g_page = std::move(*p);
    if (g_csp.empty())
        if (auto p = detail::resource("DASHBOARD_CSP")) g_csp = std::move(*p);
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        g_error = "Windows networking did not start";
        return false;
    }
    int want = settings::get().port;
    for (int port = want; port < want + 10; port++) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) break;
        BOOL excl = TRUE;
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof excl);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons((u_short)port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(s, (sockaddr*)&addr, sizeof addr) == 0 && listen(s, 8) == 0) {
            g_listen = s;
            g_port = port;
            break;
        }
        closesocket(s);
    }
    if (g_listen == INVALID_SOCKET) {
        g_error = std::format("ports {} to {} are all taken", want, want + 9);
        lock.unlock();
        log::error("Dashboard", "Ports {} to {} are all taken, dashboard is off", want, want + 9);
        return false;
    }
    g_token = random_token();
    if (g_token.empty()) {
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        g_error = "could not make a random key";
        lock.unlock();
        log::error("Dashboard", "Could not make a random key, dashboard is off");
        return false;
    }
    g_running = true;
    g_error.clear();
    g_last_activity = GetTickCount64();
    detail::set_emitter(broadcast);
    g_accept = std::thread(accept_loop);
    g_watchdog = std::thread(watchdog);
    lock.unlock();
    api::start_watches();
    log::info("Dashboard", "Dashboard ready on loopback port {}. Use the dashboard hotkey to open it.", g_port);
    return true;
}

void stop()
{
    // At process exit the thread holding it may already be gone, so do not wait for it.
    std::unique_lock life(g_life, std::defer_lock);
    if (!detail::shutting_down()) life.lock();
    {
        std::lock_guard lock(g_mutex);
        if (!g_running.exchange(false)) return;
        detail::set_emitter(nullptr);
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        // serve() closes each socket itself once its read fails.
        for (auto& [s, _] : g_clients) cut(s);
    }
    api::stop_watches();
    if (!detail::shutting_down()) {
        if (g_accept.joinable() && g_accept.get_id() != std::this_thread::get_id()) g_accept.join();
        if (g_watchdog.joinable() && g_watchdog.get_id() != std::this_thread::get_id()) g_watchdog.join();
    } else {
        // During process exit threads are already gone; just let go of them.
        if (g_accept.joinable()) g_accept.detach();
        if (g_watchdog.joinable()) g_watchdog.detach();
    }
    log::info("Dashboard", "Dashboard server stopped");
}

bool running() { return g_running; }

std::string status(std::string* why)
{
    if (!detail::mod().dashboard) {
        if (why) *why = "turned off in seer.ini";
        return "off";
    }
    if (g_running) return "ready";
    std::lock_guard lock(g_mutex);
    if (!g_error.empty()) {
        if (why) *why = g_error;
        return "error";
    }
    return "stopped";
}

bool open()
{
    if (!start()) return false;
    std::wstring u = util::widen(url());
    ShellExecuteW(nullptr, L"open", u.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return true;
}

std::string url() { return g_running ? std::format("http://127.0.0.1:{}/?t={}", g_port, g_token) : std::string(); }
int port() { return g_running ? g_port : 0; }
void touch() { g_last_activity = GetTickCount64(); }

}

bool loathe::detail::dashboard_connected()
{
    std::lock_guard lock(dashboard::g_mutex);
    for (auto& [_, c] : dashboard::g_clients)
        if (c->ws) return true;
    return false;
}
