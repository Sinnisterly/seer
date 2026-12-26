#include "self/code.hpp"

#include "core/internal.hpp"
#include "loathe/files.hpp"
#include "loathe/log.hpp"
#include "loathe/memory.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <Zydis/Zydis.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace loathe::code {

namespace fs = std::filesystem;

void Listing::add(std::string_view s)
{
    if (truncated) return;
    if (text.size() + s.size() > kMaxText) {
        truncated = true;
        return;
    }
    const std::wstring w = util::widen(s);  // game names need not be good UTF-8
    text += util::narrow(w);
    units += w.size();
}

void Listing::link(std::string_view s, const json& to)
{
    const size_t start = units;
    add(s);
    if (to.is_object() && units > start && links.size() < 5000) links.push_back({ { "start", start }, { "end", units }, { "to", to } });
}

json reply(const std::string& language, const std::string& title, Listing l, const std::string& note, const json& views)
{
    return { { "ready", true }, { "language", language }, { "title", title }, { "text", std::move(l.text) },
             { "links", std::move(l.links) }, { "views", views }, { "note", note }, { "truncated", l.truncated } };
}

json note(const std::string& title, const std::string& why) { return reply("signature", title, {}, why); }

// ---------- assembly ----------

namespace {

constexpr int kMaxInstructions = 4000;

struct Decoded
{
    uintptr_t at;
    ZydisDecodedInstruction ins;
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    uintptr_t target;  // of a direct call or jump
    bool call, jump;
};

std::vector<Decoded> decode(uintptr_t start)
{
    ZydisDecoder d;
#if defined(_WIN64)
    ZydisDecoderInit(&d, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
#else
    ZydisDecoderInit(&d, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32);
#endif
    uintptr_t end = 0;
#if defined(_WIN64)
    DWORD64 image = 0;
    if (const auto* f = RtlLookupFunctionEntry(start, &image, nullptr); f && image + f->BeginAddress <= start)
        end = (uintptr_t)image + f->EndAddress;
#endif
    std::vector<Decoded> out;
    uintptr_t at = start, furthest = start;  // without an exception table: how far jumps reach
    while ((int)out.size() < kMaxInstructions && (!end || at < end)) {
        uint8_t bytes[ZYDIS_MAX_INSTRUCTION_LENGTH]{};
        size_t have = sizeof bytes;
        while (have && !mem::read(at, bytes, have)) have--;  // the end of a readable page
        Decoded x{};
        x.at = at;
        if (!have || !ZYAN_SUCCESS(ZydisDecoderDecodeFull(&d, bytes, have, &x.ins, x.ops))) break;
        x.call = x.ins.meta.category == ZYDIS_CATEGORY_CALL;
        x.jump = x.ins.meta.category == ZYDIS_CATEGORY_UNCOND_BR || x.ins.meta.category == ZYDIS_CATEGORY_COND_BR;
        if ((x.call || x.jump) && x.ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && x.ops[0].imm.is_relative) {
            ZyanU64 to = 0;
            if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&x.ins, x.ops, at, &to))) x.target = (uintptr_t)to;
        }
        at += x.ins.length;
        const auto category = x.ins.meta.category;
        const bool leaves = category == ZYDIS_CATEGORY_RET || category == ZYDIS_CATEGORY_UNCOND_BR;
        if (x.jump && x.target > furthest && x.target < start + 0x10000) furthest = x.target;
        out.push_back(x);
        if (!end && (x.ins.mnemonic == ZYDIS_MNEMONIC_INT3 || (leaves && at > furthest))) break;
    }
    return out;
}

}

void assembly(Listing& out, uintptr_t start, const Namer& namer, std::vector<uintptr_t>* targets)
{
    const auto code = decode(start);
    if (targets) {
        for (const auto& x : code)
            if (x.target) targets->push_back(x.target);
        return;
    }
    std::set<uintptr_t> starts, labels;
    for (const auto& x : code) starts.insert(x.at);
    for (const auto& x : code)
        if (x.jump && starts.contains(x.target)) labels.insert(x.target);

    ZydisFormatter f;
    ZydisFormatterInit(&f, ZYDIS_FORMATTER_STYLE_INTEL);
    for (const auto& x : code) {
        if (labels.contains(x.at)) out.add("L_" + util::hex(x.at - start).substr(2) + ":\n");
        out.add(util::hex(x.at, sizeof(void*) * 2).substr(2) + "  ");
        std::optional<Named> named;
        if (x.target && !labels.contains(x.target) && namer) named = namer(x.target);
        if (x.jump && labels.contains(x.target))
            out.add(std::string(ZydisMnemonicGetString(x.ins.mnemonic)) + " L_" + util::hex(x.target - start).substr(2));
        else if (named) {
            out.add(std::string(ZydisMnemonicGetString(x.ins.mnemonic)) + " ");
            out.link(named->name, named->to);
        } else {
            char buf[256];
            if (ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&f, &x.ins, x.ops, x.ins.operand_count_visible, buf,
                                                             sizeof buf, x.at, nullptr)))
                out.add(buf);
        }
        out.add("\n");
    }
    if ((int)code.size() == kMaxInstructions) out.truncated = true;
    if (code.empty()) out.add("(no readable code at " + util::hex(start) + ")\n");
}

// ---------- unpacking ----------

// Plain gzip (RFC 1951/1952), for the files built into this DLL. No library in Seer inflates.
namespace {

struct Bits
{
    const uint8_t* p;
    const uint8_t* end;
    uint32_t have = 0;
    int count = 0;
    bool bad = false;

    uint32_t take(int n)
    {
        while (count < n) {
            if (p == end) {
                bad = true;
                return 0;
            }
            have |= (uint32_t)*p++ << count;
            count += 8;
        }
        const uint32_t v = have & ((1u << n) - 1);
        have >>= n;
        count -= n;
        return v;
    }
};

struct Huffman
{
    std::array<uint16_t, 16> counts{};
    std::array<uint16_t, 288> symbols{};

    void build(const uint8_t* lengths, int n)
    {
        counts = {};
        std::array<uint16_t, 16> next{};
        for (int i = 0; i < n; i++) counts[lengths[i]]++;
        counts[0] = 0;
        for (int i = 1; i < 16; i++) next[i] = next[i - 1] + counts[i - 1];
        for (int i = 0; i < n; i++)
            if (lengths[i]) symbols[next[lengths[i]]++] = (uint16_t)i;
    }

    int read(Bits& b) const
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16 && !b.bad; len++) {
            code |= (int)b.take(1);
            if (code - first < counts[len]) return symbols[index + code - first];
            index += counts[len];
            first = (first + counts[len]) << 1;
            code <<= 1;
        }
        b.bad = true;
        return -1;
    }
};

}

bool gunzip(std::string_view gz, std::string& out, size_t max)
{
    static constexpr uint16_t kLength[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                            67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static constexpr uint16_t kDistance[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513,
                                              769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static constexpr uint8_t kOrder[] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    out.clear();
    if (gz.size() < 18 || (uint8_t)gz[0] != 0x1F || (uint8_t)gz[1] != 0x8B || gz[2] != 8) return false;
    const auto* in = reinterpret_cast<const uint8_t*>(gz.data());
    const uint8_t flags = in[3];
    size_t at = 10;
    if (flags & 4) at += 2 + in[10] + (in[11] << 8);
    for (const int named : { 8, 16 })
        if (flags & named) {
            while (at < gz.size() && in[at]) at++;
            at++;
        }
    if (flags & 2) at += 2;
    if (at >= gz.size() - 8) return false;
    uint32_t size = 0;
    std::memcpy(&size, in + gz.size() - 4, 4);
    if (size > max) return false;
    out.reserve(size);

    Bits b{ in + at, in + gz.size() - 8 };
    for (bool last = false; !last && !b.bad;) {
        last = b.take(1);
        const uint32_t type = b.take(2);
        if (type == 0) {
            b.have = 0, b.count = 0;
            const uint32_t n = b.take(16);
            if (b.take(16) != (n ^ 0xFFFF) || out.size() + n > size || (size_t)(b.end - b.p) < n) return false;
            out.append(reinterpret_cast<const char*>(b.p), n);
            b.p += n;
            continue;
        }
        if (type == 3) return false;
        Huffman literal, distance;
        std::array<uint8_t, 320> len{};
        if (type == 1) {
            for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            literal.build(len.data(), 288);
            len.fill(5);
            distance.build(len.data(), 30);
        } else {
            const int literals = 257 + (int)b.take(5), distances = 1 + (int)b.take(5), codes = 4 + (int)b.take(4);
            if (literals > 286 || distances > 30) return false;
            std::array<uint8_t, 19> first{};
            for (int i = 0; i < codes; i++) first[kOrder[i]] = (uint8_t)b.take(3);
            Huffman lengths;
            lengths.build(first.data(), 19);
            for (int i = 0; i < literals + distances && !b.bad;) {
                const int s = lengths.read(b);
                if (s >= 0 && s < 16) {
                    len[i++] = (uint8_t)s;
                    continue;
                }
                if (s < 0 || (s == 16 && !i)) return false;
                const uint8_t value = s == 16 ? len[i - 1] : 0;
                int repeat = s == 16 ? 3 + (int)b.take(2) : s == 17 ? 3 + (int)b.take(3) : 11 + (int)b.take(7);
                if (i + repeat > literals + distances) return false;
                while (repeat--) len[i++] = value;
            }
            literal.build(len.data(), literals);
            distance.build(len.data() + literals, distances);
        }
        while (!b.bad) {
            const int s = literal.read(b);
            if (s < 0 || s > 285) return false;
            if (s == 256) break;
            if (s < 256) {
                if (out.size() >= size) return false;
                out += (char)s;
                continue;
            }
            const int i = s - 257, extra = i < 8 || i == 28 ? 0 : i / 4 - 1;
            const size_t n = kLength[i] + b.take(extra);
            const int d = distance.read(b);
            if (d < 0 || d > 29) return false;
            const size_t back = kDistance[d] + b.take(d < 4 ? 0 : d / 2 - 1);
            if (back > out.size() || out.size() + n > size) return false;
            for (size_t k = 0; k < n; k++) out += out[out.size() - back];
        }
    }
    return !b.bad && out.size() == size;
}

// ---------- the C# reader ----------

namespace {

constexpr auto kTimeLimit = std::chrono::seconds(20);
constexpr size_t kMaxReply = 4 << 20, kMaxRequest = 30 * 1024, kMaxFile = 32 << 20;
const char* const kBlocked =
    "Windows or your antivirus blocked the C# reader, so Seer can only show the signature. Everything else keeps working.";

struct File { std::wstring name; std::string bytes; };

// The reader's files as this DLL carries them. Empty when it carries none.
std::vector<File> built_in()
{
    std::vector<File> out;
    const auto names = detail::resource("HELPER_NAMES");
    if (!names) return out;
    size_t at = 0;
    for (int i = 0; at < names->size() && i < 32; i++) {
        size_t end = names->find('\n', at);
        if (end == std::string::npos) end = names->size();
        const std::string name = util::trim(names->substr(at, end - at));
        at = end + 1;
        if (name.empty()) continue;
        const auto packed = detail::resource("HELPER" + std::to_string(i));
        File f{ util::widen(name), {} };
        if (!packed || name.find_first_of("\\/:") != std::string::npos || !gunzip(*packed, f.bytes, kMaxFile)) return {};
        out.push_back(std::move(f));
    }
    return out;
}

std::string sha256(std::string_view data)
{
    std::string out(32, '\0');
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), (PUCHAR)out.data(), 32) != 0)
        return {};
    return out;
}

struct Handle
{
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x == INVALID_HANDLE_VALUE ? nullptr : x) {}
    Handle(Handle&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    Handle& operator=(Handle&& o) noexcept { std::swap(h, o.h); return *this; }
    ~Handle() { if (h) CloseHandle(h); }
    explicit operator bool() const { return h != nullptr; }
};

struct Process
{
    Handle process, job, in, out;  // in: we write, out: we read
    std::vector<Handle> locks;     // the checked files, held so nobody can change them while it runs

    bool running() const { return process && WaitForSingleObject(process.h, 0) == WAIT_TIMEOUT; }
    ~Process() { if (running()) TerminateProcess(process.h, 1), WaitForSingleObject(process.h, 2000); }
};

std::wstring read_locked(Handle& h, const fs::path& path, std::string& bytes)
{
    h = Handle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    LARGE_INTEGER size{};
    DWORD got = 0;
    if (!h || !GetFileSizeEx(h.h, &size) || size.QuadPart > (LONGLONG)kMaxFile) return L"unreadable";
    bytes.resize((size_t)size.QuadPart);
    if (!ReadFile(h.h, bytes.data(), (DWORD)bytes.size(), &got, nullptr) || got != bytes.size()) return L"unreadable";
    return {};
}

// Writes what is missing, then checks every file against what this DLL carries. A changed
// file is deleted and not run; the next try writes a fresh one.
bool prepare(Process& p, fs::path& exe, std::string& why)
{
    const auto files = built_in();
    if (files.empty()) {
        why = "This build of Seer has no C# reader in it.";
        return false;
    }
    std::string all;
    for (const auto& f : files) all += util::narrow(f.name) + '\n' + sha256(f.bytes);
    const std::string hash = sha256(all);
    const fs::path base = paths::data_dir() / L"seer_helper";
    static const char* digits = "0123456789abcdef";
    std::string folder;
    for (int i = 0; i < 8 && i < (int)hash.size(); i++)
        folder += digits[(uint8_t)hash[i] >> 4], folder += digits[(uint8_t)hash[i] & 15];
    const fs::path dir = base / folder;
    why = kBlocked;
    std::error_code ec;
    fs::create_directories(dir, ec);
    // Readers of earlier versions of Seer. Anything that is not named like one is not ours to delete.
    for (const auto& old : fs::directory_iterator(base, ec))
        if (const auto name = old.path().filename().wstring();
            old.path() != dir && name.size() == 16 && name.find_first_not_of(L"0123456789abcdef") == std::wstring::npos) {
            std::error_code gone;
            fs::remove_all(old.path(), gone);
        }
    std::set<std::wstring> expected;
    for (const auto& f : files) {
        expected.insert(f.name);
        const fs::path path = dir / f.name;
        if (!fs::exists(path, ec) && !files::write_atomic(path, f.bytes)) return false;
        Handle h;
        std::string found;
        if (!read_locked(h, path, found).empty()) return false;
        if (sha256(found) != sha256(f.bytes)) {
            h = Handle();
            fs::remove(path, ec);
            why = "A file of the C# reader had been changed, so Seer did not start it. Try again to write a fresh copy.";
            log::warn("Code", "{} was not what Seer wrote, so it was not run", util::narrow(path.wstring()));
            return false;
        }
        p.locks.push_back(std::move(h));
    }
    // A stray DLL next to the exe would be loaded into it.
    for (const auto& entry : fs::directory_iterator(dir, ec))
        if (!expected.contains(entry.path().filename().wstring()) && !fs::remove(entry.path(), ec)) return false;
    exe = dir / files.front().name;
    return true;
}

std::unique_ptr<Process> start(std::string& why)
{
    auto p = std::make_unique<Process>();
    fs::path exe;
    if (!prepare(*p, exe, why)) return nullptr;
    why = kBlocked;

    SECURITY_ATTRIBUTES inherit{ sizeof inherit, nullptr, TRUE };
    HANDLE child_in = nullptr, ours_in = nullptr, ours_out = nullptr, child_out = nullptr;
    if (!CreatePipe(&child_in, &ours_in, &inherit, 1 << 16)) return nullptr;
    Handle in_read(child_in);
    p->in = Handle(ours_in);
    if (!CreatePipe(&ours_out, &child_out, &inherit, 1 << 16)) return nullptr;
    Handle out_write(child_out);
    p->out = Handle(ours_out);
    SetHandleInformation(ours_in, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(ours_out, HANDLE_FLAG_INHERIT, 0);

    p->job = Handle(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!p->job || !SetInformationJobObject(p->job.h, JobObjectExtendedLimitInformation, &limits, sizeof limits)) return nullptr;

    // Only the two pipe ends go to the child, not every handle the game has open.
    SIZE_T room = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &room);
    std::vector<uint8_t> memory(room);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &room)) return nullptr;
    HANDLE given[] = { child_in, child_out };
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = child_in;
    si.StartupInfo.hStdOutput = child_out;
    si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    std::wstring line = L"\"" + exe.wstring() + L"\"";
    const bool made = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, given, sizeof given, nullptr, nullptr) &&
                      CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE,
                                     CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                     exe.parent_path().c_str(), &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(list);
    if (!made) {
        log::warn("Code", "The C# reader could not start (error {})", GetLastError());
        return nullptr;
    }
    p->process = Handle(pi.hProcess);
    Handle thread(pi.hThread);
    if (!AssignProcessToJobObject(p->job.h, pi.hProcess)) return nullptr;
    ResumeThread(thread.h);
    return p;
}

struct State
{
    std::mutex mutex;
    std::map<std::string, std::optional<json>> done;  // by spec; empty while being read
    std::deque<std::pair<std::string, json>> queue;
    std::thread worker;
    std::atomic<bool> stopping{ false };
    bool working = false;
    std::unique_ptr<Process> process;  // the worker's
    long long next = 0;
    DWORD pid = 0;
};

State& state()
{
    static State* s = new State;  // never destroyed: the worker may outlive static destructors at exit
    return *s;
}

// One request to the reader: its raw reply line, or why there is none.
std::string ask(State& s, const std::string& line, std::string& why)
{
    if (!s.process || !s.process->running()) {
        s.process.reset();
        s.process = start(why);
        if (!s.process) return {};
        std::lock_guard lock(s.mutex);
        s.pid = GetProcessId(s.process->process.h);
    }
    Process& p = *s.process;
    DWORD n = 0;
    std::string reply;
    const auto until = std::chrono::steady_clock::now() + kTimeLimit;
    why = "The C# reader stopped while reading this. Try again.";
    if (WriteFile(p.in.h, line.data(), (DWORD)line.size(), &n, nullptr) && n == line.size()) {
        char buf[1 << 14];
        while (!s.stopping && reply.size() <= kMaxReply) {
            DWORD there = 0;
            const bool alive = p.running();  // before the peek, so a last reply is not missed
            if (!PeekNamedPipe(p.out.h, nullptr, 0, nullptr, &there, nullptr)) break;
            if (there) {
                if (!ReadFile(p.out.h, buf, (std::min)((DWORD)sizeof buf, there), &n, nullptr) || !n) break;
                reply.append(buf, n);
                if (const size_t end = reply.find('\n'); end != std::string::npos) return reply.substr(0, end);
                continue;
            }
            if (!alive) break;
            if (std::chrono::steady_clock::now() > until) {
                why = "Reading this took more than 20 seconds, so Seer stopped the C# reader.";
                break;
            }
            Sleep(10);
        }
    }
    s.process.reset();  // the next request starts a fresh one
    return {};
}

// The reader's words are checked like anyone else's before they go to the dashboard.
json checked(const std::string& line, long long id, const json& spec, const std::string& signature)
{
    const std::string title = spec.value("title", "");
    const json views = { "csharp", "il" };
    const json r = json::parse(line, nullptr, false);
    auto failed = [&](const std::string& why) {
        Listing l;
        l.add(signature);
        return reply("signature", title, std::move(l), why);
    };
    if (!r.is_object() || r.value("id", json()) != id) return failed("The C# reader answered with something Seer cannot read.");
    if (!r.value("ok", json()).is_boolean() || !r["ok"].get<bool>())
        return failed(r.value("note", json()).is_string() ? r["note"].get<std::string>().substr(0, 500) : "The C# reader failed.");
    if (!r.value("text", json()).is_string()) return failed("The C# reader answered with something Seer cannot read.");

    Listing l;
    std::string text = r["text"].get<std::string>();
    const bool cut = text.size() > kMaxText;
    if (cut) text.resize(kMaxText);
    l.add(text);
    if (const auto& links = r.value("links", json()); links.is_array())
        for (const auto& k : links) {
            if (l.links.size() >= 5000 || !k.is_object() || !k.value("start", json()).is_number_unsigned() ||
                !k.value("end", json()).is_number_unsigned() || !k.value("to", json()).is_object()) continue;
            const size_t a = k["start"].get<size_t>(), b = k["end"].get<size_t>();
            if (a < b && b <= l.units) l.links.push_back({ { "start", a }, { "end", b }, { "to", k["to"] } });
        }
    l.truncated = cut || (r.value("truncated", json()).is_boolean() && r["truncated"].get<bool>());
    const std::string said = r.value("note", json()).is_string() ? r["note"].get<std::string>().substr(0, 500) : "";
    return reply(spec.value("view", "") == "il" ? "asm" : "csharp", title, std::move(l), said, views);
}

void work()
{
    State& s = state();
    while (!s.stopping) {
        std::pair<std::string, json> job;
        {
            std::lock_guard lock(s.mutex);
            if (!s.queue.empty()) {
                job = std::move(s.queue.front());
                s.queue.pop_front();
            }
        }
        if (job.first.empty()) {
            Sleep(20);
            continue;
        }
        const std::string signature = job.second.value("signature", "");
        const long long id = ++s.next;
        json request = job.second;
        request.erase("signature");
        request["id"] = id;
        const std::string line = request.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
        json result;
        try {
            std::string why = "That request is too long.";
            const std::string answer = line.size() <= kMaxRequest ? ask(s, line, why) : std::string();
            if (answer.empty()) {
                Listing l;
                l.add(signature);
                result = reply("signature", request.value("title", ""), std::move(l), why);
                result["failed"] = true;
            } else
                result = checked(answer, id, request, signature);
        } catch (const std::exception& e) {
            result = note("", e.what());
            result["failed"] = true;
        }
        std::lock_guard lock(s.mutex);
        s.done[job.first] = std::move(result);
    }
}

}

json csharp(const json& spec, const std::string& signature)
{
    State& s = state();
    json request = spec;
    request["root"] = util::narrow(paths::exe_path().parent_path().wstring());
    request["signature"] = signature;
    const std::string key = request.dump(-1, ' ', false, json::error_handler_t::replace);
    std::lock_guard lock(s.mutex);
    if (auto it = s.done.find(key); it != s.done.end()) {
        if (!it->second) return { { "ready", false }, { "note", "Reading the code..." } };
        json r = *it->second;
        if (r.erase("failed")) s.done.erase(it);  // a failure is tried again next time
        return r;
    }
    if (s.done.size() >= 64) std::erase_if(s.done, [](const auto& e) { return e.second.has_value(); });
    if (s.queue.size() >= 8) return { { "ready", false }, { "note", "Waiting for other code to be read..." } };
    s.done[key] = std::nullopt;
    s.queue.emplace_back(key, std::move(request));
    if (!s.worker.joinable()) s.stopping = false, s.worker = std::thread(work);
    return { { "ready", false }, { "note", "Reading the code..." } };
}

json from_bridge(const json& found)
{
    if (found.is_object() && found.contains("spec") && found["spec"].is_object())
        return csharp(found["spec"], found.value("signature", ""));
    return note(found.value("title", ""), found.value("note", "Seer could not find that code."));
}

void stop()
{
    State& s = state();
    s.stopping = true;
    if (s.worker.joinable()) {
        if (detail::shutting_down()) return s.worker.detach();  // under the loader lock: the job ends the reader
        s.worker.join();
    }
    std::lock_guard lock(s.mutex);
    s.process.reset();
    s.done.clear();
    s.queue.clear();
}

unsigned long reader_pid()
{
    std::lock_guard lock(state().mutex);
    return state().pid;
}

void strip_helper(std::string& bytes)
{
    auto u16 = [&](size_t at) { uint16_t v = 0; if (at + 2 <= bytes.size()) std::memcpy(&v, bytes.data() + at, 2); return v; };
    auto u32 = [&](size_t at) { uint32_t v = 0; if (at + 4 <= bytes.size()) std::memcpy(&v, bytes.data() + at, 4); return v; };
    const size_t pe = u32(0x3C);
    const size_t sections = u16(pe + 6), table = pe + 24 + u16(pe + 20);
    const HMODULE self = static_cast<HMODULE>(paths::self());
    for (int i = -1; i < 32; i++) {
        const std::wstring name = i < 0 ? L"HELPER_NAMES" : L"HELPER" + std::to_wstring(i);
        HRSRC r = FindResourceW(self, name.c_str(), MAKEINTRESOURCEW(10));
        HGLOBAL g = r ? LoadResource(self, r) : nullptr;
        const auto* data = g ? static_cast<const uint8_t*>(LockResource(g)) : nullptr;
        if (!data) continue;
        const size_t rva = data - reinterpret_cast<const uint8_t*>(self), size = SizeofResource(self, r);
        for (size_t k = 0; k < sections; k++) {
            const size_t h = table + k * 40;
            const size_t va = u32(h + 12), raw_size = u32(h + 16), raw = u32(h + 20);
            if (rva >= va && rva - va + size <= raw_size && raw + (rva - va) + size <= bytes.size()) {
                std::memset(bytes.data() + raw + (rva - va), 0, size);
                break;
            }
        }
    }
}

}
