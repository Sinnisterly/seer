#include "loathe/log.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <cstdio>
#include <deque>
#include <mutex>

namespace loathe::log {

namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;
HANDLE g_console = nullptr;
Level g_level = Level::Info;
uint64_t g_seq = 0;
std::deque<Entry> g_ring;
std::function<void(const Entry&)> g_sink;
constexpr size_t kRing = 2000;

std::string clock_text()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buf[16];
    snprintf(buf, sizeof buf, "%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

}

void init(const std::wstring& file, bool console)
{
    std::lock_guard lock(g_mutex);
    if (!file.empty() && !g_file) {
        // Keep the previous run as <name>.prev.log.
        std::wstring prev = file;
        auto dot = prev.rfind(L".log");
        prev = (dot == std::wstring::npos ? prev : prev.substr(0, dot)) + L".prev.log";
        MoveFileExW(file.c_str(), prev.c_str(), MOVEFILE_REPLACE_EXISTING);
        g_file = _wfopen(file.c_str(), L"wb");
        if (g_file) {
            // Lines written before the file was open.
            for (auto& e : g_ring)
                fprintf(g_file, "%s [%s] %s: %s\r\n", e.time.c_str(), level_name(e.level), e.tag.c_str(), e.text.c_str());
            fflush(g_file);
        }
    }
    if (console && !g_console) {
        if (AllocConsole()) SetConsoleTitleW(L"loathe log");
        g_console = GetStdHandle(STD_OUTPUT_HANDLE);
    }
}

void shutdown()
{
    std::lock_guard lock(g_mutex);
    if (g_file) {
        fflush(g_file);
        fclose(g_file);
        g_file = nullptr;
    }
    g_sink = nullptr;
}

void set_level(Level level) { g_level = level; }
Level level() { return g_level; }

const char* level_name(Level level)
{
    switch (level) {
    case Level::Debug: return "debug";
    case Level::Info: return "info";
    case Level::Warn: return "warn";
    case Level::Error: return "error";
    }
    return "info";
}

Level level_from(std::string_view name, Level fallback)
{
    if (util::iequals(name, "debug")) return Level::Debug;
    if (util::iequals(name, "info")) return Level::Info;
    if (util::iequals(name, "warn") || util::iequals(name, "warning")) return Level::Warn;
    if (util::iequals(name, "error")) return Level::Error;
    return fallback;
}

// Redact dashboard query keys before dispatch to any log sink.
static void redact(std::string& s)
{
    for (size_t i = 0; (i = s.find_first_of("?&", i)) != std::string::npos; ++i) {
        if (s.compare(i + 1, 2, "t=") != 0) continue;
        auto end = s.find_first_not_of("0123456789abcdefABCDEF", i + 3);
        if ((end == std::string::npos ? s.size() : end) - (i + 3) >= 32)
            s.replace(i + 3, 32, "[redacted]");
    }
}

void write(Level level, std::string_view tag, std::string_view text)
{
    if (level < g_level) return;
    Entry e;
    e.time = clock_text();
    e.level = level;
    e.tag = tag;
    e.text = text;
    redact(e.tag);
    redact(e.text);
    tag = e.tag;
    text = e.text;
    std::function<void(const Entry&)> sink;
    {
        std::lock_guard lock(g_mutex);
        e.seq = ++g_seq;
        g_ring.push_back(e);
        if (g_ring.size() > kRing) g_ring.pop_front();
        if (g_file) {
            fprintf(g_file, "%s [%s] %.*s: %.*s\r\n", e.time.c_str(), level_name(level), (int)tag.size(), tag.data(), (int)text.size(), text.data());
            fflush(g_file);
        }
        if (g_console) {
            std::wstring w = util::widen(std::format("{} [{}] {}: {}\n", e.time, level_name(level), tag, text));
            DWORD n;
            WriteConsoleW(g_console, w.c_str(), (DWORD)w.size(), &n, nullptr);
        }
        sink = g_sink;
    }
    if (sink) sink(e);
}

std::vector<Entry> recent(uint64_t after_seq, size_t max)
{
    std::lock_guard lock(g_mutex);
    std::vector<Entry> out;
    for (auto& e : g_ring)
        if (e.seq > after_seq) out.push_back(e);
    if (out.size() > max) out.erase(out.begin(), out.end() - max);
    return out;
}

void set_sink(std::function<void(const Entry&)> sink)
{
    std::lock_guard lock(g_mutex);
    g_sink = std::move(sink);
}

}
