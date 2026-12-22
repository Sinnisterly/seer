// "Find a value": the classic memory scan for games with no names to go on.
// First scan looks for a number everywhere the game can write. Next scans keep only
// the addresses whose value matches, changed, stayed, went up or went down.
#include "self/self.hpp"
#include "core/internal.hpp"
#include "loathe/log.hpp"
#include "loathe/scan.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <cmath>
#include <cstring>
#include <format>
#include <mutex>
#include <thread>
#include <vector>

namespace loathe::self {

namespace {
enum class Type { I8, I16, I32, I64, F32, F64 };

struct Hit
{
    uintptr_t addr;
    uint64_t last;  // the bytes as read, so 64-bit integers stay exact
};
void register_block(void* p);
void unregister_block(void* p);

constexpr size_t kMaxHits = 2'000'000;

std::mutex g_mutex;
// Results and the read buffer live in their own VirtualAlloc blocks, which the scan skips.
// Otherwise a scan for a double would find the copies it just made.
template <class T> struct PageAlloc
{
    using value_type = T;
    PageAlloc() = default;
    template <class U> PageAlloc(const PageAlloc<U>&) {}
    T* allocate(size_t n)
    {
        void* p = VirtualAlloc(nullptr, n * sizeof(T), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) throw std::bad_alloc();
        register_block(p);
        return static_cast<T*>(p);
    }
    void deallocate(T* p, size_t) { unregister_block(p); VirtualFree(p, 0, MEM_RELEASE); }
    template <class U> bool operator==(const PageAlloc<U>&) const { return true; }
};
std::mutex g_blocks_mutex;
std::vector<void*> g_blocks;
void register_block(void* p) { std::lock_guard l(g_blocks_mutex); g_blocks.push_back(p); }
void unregister_block(void* p) { std::lock_guard l(g_blocks_mutex); std::erase(g_blocks, p); }
bool own_block(void* base)
{
    std::lock_guard l(g_blocks_mutex);
    return std::find(g_blocks.begin(), g_blocks.end(), base) != g_blocks.end();
}
template <class T> using PageVec = std::vector<T, PageAlloc<T>>;
PageVec<Hit> g_hits;
Type g_type = Type::I32;
std::atomic<bool> g_busy{ false };
std::atomic<int> g_progress{ 0 };   // 0..100
std::string g_message;
bool g_too_many = false;
int g_round = 0;

size_t size_of(Type t)
{
    switch (t) {
    case Type::I8: return 1;
    case Type::I16: return 2;
    case Type::I32: case Type::F32: return 4;
    default: return 8;
    }
}

bool parse_type(const std::string& s, Type& t)
{
    static const std::pair<const char*, Type> names[] = { { "int8", Type::I8 }, { "int16", Type::I16 }, { "int32", Type::I32 },
                                                          { "int64", Type::I64 }, { "float", Type::F32 }, { "double", Type::F64 } };
    for (auto& [n, v] : names)
        if (s == n) { t = v; return true; }
    return false;
}

const char* type_name(Type t)
{
    switch (t) {
    case Type::I8: return "int8";
    case Type::I16: return "int16";
    case Type::I32: return "int32";
    case Type::I64: return "int64";
    case Type::F32: return "float";
    default: return "double";
    }
}

double decode(const uint8_t* p, Type t)
{
    switch (t) {
    case Type::I8: return (double)*reinterpret_cast<const int8_t*>(p);
    case Type::I16: { int16_t v; memcpy(&v, p, 2); return v; }
    case Type::I32: { int32_t v; memcpy(&v, p, 4); return v; }
    case Type::I64: { int64_t v; memcpy(&v, p, 8); return (double)v; }
    case Type::F32: { float v; memcpy(&v, p, 4); return v; }
    default: { double v; memcpy(&v, p, 8); return v; }
    }
}

// ReadProcessMemory on our own process fails cleanly on a freed page, with no VirtualQuery per address.
bool peek(uintptr_t a, void* out, size_t n)
{
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (void*)a, out, n, &got) && got == n;
}

bool is_float(Type t) { return t == Type::F32 || t == Type::F64; }

// Whole numbers typed for a float field match anything that rounds to them (100 finds 99.7).
bool equal(double have, double want, Type t)
{
    if (!is_float(t)) return have == want;
    if (!std::isfinite(have)) return false;
    double tol = want == std::floor(want) ? 0.5 : std::max(1e-4, std::abs(want) * 1e-5);
    return std::abs(have - want) <= tol;
}

int64_t whole_of(uint64_t bits) { return static_cast<int64_t>(bits); }
double decode(uint64_t bits, Type t) { return decode(reinterpret_cast<const uint8_t*>(&bits), t); }
json shown(uint64_t bits, Type t) { return t == Type::I64 ? json(whole_of(bits)) : json(decode(bits, t)); }

// The searched value: as a double, and exact for int64 where a double cannot be.
struct Want
{
    double number = 0;
    int64_t whole = 0;
};

Want want_of(const json& v)
{
    Want w;
    if (v.is_number_integer()) return { v.get<double>(), v.get<int64_t>() };
    std::string s = v.is_number() ? "" : v.get<std::string>();
    w.number = v.is_number() ? v.get<double>() : std::stod(s);
    if (!s.empty() && s.find_first_of(".eE") == std::string::npos) w.whole = std::stoll(s);
    else if (std::abs(w.number) < 9.2e18) w.whole = static_cast<int64_t>(w.number);
    return w;
}

bool matches(uint64_t bits, const Want& want, Type t)
{
    if (t == Type::I64) return want.number == std::floor(want.number) && whole_of(bits) == want.whole;
    return equal(decode(bits, t), want.number, t);
}

// Memory the game can write to, minus this DLL and guard pages.
struct Region
{
    uintptr_t base;
    size_t size;
};
std::vector<Region> regions()
{
    std::vector<Region> out;
    HMODULE self_mod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&regions), &self_mod);
    // Windows' own DLLs never hold game values.
    std::vector<std::pair<uintptr_t, uintptr_t>> system;
    for (auto& m : scan::modules()) {
        std::string p = util::lower(util::narrow(m.path));
        if (p.find("\\windows\\") != std::string::npos) system.push_back({ m.base, m.base + m.size });
    }
    auto in_system = [&](uintptr_t a) {
        for (auto& [b, e] : system)
            if (a >= b && a < e) return true;
        return false;
    };
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t a = (uintptr_t)si.lpMinimumApplicationAddress, end = (uintptr_t)si.lpMaximumApplicationAddress;
    MEMORY_BASIC_INFORMATION mbi;
    while (a < end && VirtualQuery((void*)a, &mbi, sizeof mbi)) {
        uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        bool writable = mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY);
        bool bad = mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS);
        if (mbi.State == MEM_COMMIT && writable && !bad && mbi.AllocationBase != self_mod && !own_block(mbi.AllocationBase) &&
            !(mbi.Type == MEM_IMAGE && in_system((uintptr_t)mbi.BaseAddress))) out.push_back({ (uintptr_t)mbi.BaseAddress, mbi.RegionSize });
        if (next <= a) break;
        a = next;
    }
    return out;
}

// Copies a region in 1 MB chunks. A page that vanished mid-scan is skipped, not fatal.
template <class F> void each_chunk(const Region& r, F&& fn)
{
    constexpr size_t kChunk = 1 << 20, kTail = 7;  // a value can start in a chunk and end past it
    static thread_local PageVec<uint8_t> buf(kChunk + kTail);
    for (size_t off = 0; off < r.size; off += kChunk) {
        size_t n = std::min(kChunk, r.size - off);
        SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), (void*)(r.base + off), buf.data(), n, &got) || got == 0) continue;
        // Read apart: the bytes after a region may not be readable.
        const size_t tail = peek(r.base + off + n, buf.data() + n, kTail) ? kTail : 0;
        fn(r.base + off, buf.data(), n, n + tail);
    }
}

void finish(const std::string& msg)
{
    {
        std::lock_guard lock(g_mutex);
        g_message = msg;
    }
    g_progress = 100;
    g_busy = false;
    detail::emit("scan", scan_status());
}

void run_first(Type t, Want want, bool unknown)
{
    auto list = regions();
    size_t total = 0, done = 0;
    for (auto& r : list) total += r.size;
    PageVec<Hit> hits;
    bool too_many = false;
    size_t step = std::min<size_t>(size_of(t), 4);  // values are at least 4-byte aligned in practice, 1/2-byte ones on their size
    size_t sz = size_of(t);
    for (auto& r : list) {
        each_chunk(r, [&](uintptr_t base, const uint8_t* p, size_t starts, size_t n) {
            if (too_many) return;
            for (size_t i = 0; i < starts && i + sz <= n; i += step) {
                uint64_t bits = 0;
                memcpy(&bits, p + i, sz);
                if (unknown ? (is_float(t) ? std::isfinite(decode(bits, t)) : true) : matches(bits, want, t)) {
                    if (hits.size() >= kMaxHits) { too_many = true; return; }
                    hits.push_back({ base + i, bits });
                }
            }
        });
        done += r.size;
        int pct = total ? (int)(done * 100 / total) : 100;
        if (pct != g_progress) {
            g_progress = pct;
            if (pct % 5 == 0) detail::emit("scan", json{ { "busy", true }, { "progress", pct } });
        }
    }
    size_t count = hits.size();
    {
        std::lock_guard lock(g_mutex);
        g_hits = std::move(hits);
        g_type = t;
        g_too_many = too_many;
        g_round = 1;
    }
    finish(too_many ? std::format("Stopped at {} results. Change the value in game and scan again to narrow it down.", kMaxHits)
                    : std::format("Found {} place{}.", count, count == 1 ? "" : "s"));
}

void run_next(const std::string& mode, Want want)
{
    PageVec<Hit> hits;
    Type t;
    {
        std::lock_guard lock(g_mutex);
        hits.swap(g_hits);
        t = g_type;
    }
    PageVec<Hit> keep;
    keep.reserve(hits.size() / 4);
    size_t sz = size_of(t);
    auto moved = [&](auto now, auto was) {
        if (mode == "changed") return now != was;
        if (mode == "unchanged") return now == was;
        if (mode == "increased") return now > was;
        return now < was;
    };
    for (size_t i = 0; i < hits.size(); i++) {
        auto& h = hits[i];
        uint64_t bits = 0;
        if (!peek(h.addr, &bits, sz)) continue;
        bool ok = mode == "exact" ? matches(bits, want, t)
                : t == Type::I64  ? moved(whole_of(bits), whole_of(h.last))
                                  : moved(decode(bits, t), decode(h.last, t));
        if (ok) keep.push_back({ h.addr, bits });
        if (i % 100000 == 0) g_progress = (int)(i * 100 / std::max<size_t>(1, hits.size()));
    }
    size_t count = keep.size();
    {
        std::lock_guard lock(g_mutex);
        g_hits = std::move(keep);
        g_too_many = false;
        g_round++;
    }
    std::string msg = count == 0 ? "Nothing left. The value may be stored in a different type, or it moved. Start a new scan."
                     : count <= 10 ? std::format("{} left. Try changing each one to see which is the real one.", count)
                                   : std::format("{} left. Change the value in game and scan again.", count);
    finish(msg);
}

void start_job(std::function<void()> fn)
{
    if (g_busy.exchange(true)) throw std::runtime_error("a scan is already running");
    g_progress = 0;
    std::thread([fn] {
        try {
            fn();
        } catch (const std::exception& e) {
            finish(std::string("The scan failed: ") + e.what());
        } catch (...) {
            finish("The scan failed.");
        }
    }).detach();
}

// "Game.exe+0x2A1F30" when the address is inside a module, so it works next run too.
std::string where(uintptr_t a, bool* is_static)
{
    for (auto& m : scan::modules())
        if (a >= m.base && a < m.base + m.size) {
            *is_static = true;
            return std::format("{}+0x{:X}", m.name, a - m.base);
        }
    *is_static = false;
    return "";
}
}

json scan_first(const json& a)
{
    Type t;
    if (!parse_type(a.value("type", "int32"), t)) throw std::runtime_error("type must be int8, int16, int32, int64, float or double");
    bool unknown = a.value("unknown", false);
    Want want;
    if (!unknown) {
        if (!a.contains("value")) throw std::runtime_error("type the value you see in game");
        want = want_of(a["value"]);
    }
    start_job([t, want, unknown] { run_first(t, want, unknown); });
    return scan_status();
}

json scan_next(const json& a)
{
    std::string mode = a.value("mode", "exact");
    if (mode != "exact" && mode != "changed" && mode != "unchanged" && mode != "increased" && mode != "decreased")
        throw std::runtime_error("mode must be exact, changed, unchanged, increased or decreased");
    {
        std::lock_guard lock(g_mutex);
        if (g_round == 0) throw std::runtime_error("start with a first scan");
    }
    Want want;
    if (mode == "exact") {
        if (!a.contains("value")) throw std::runtime_error("type the value you see in game now");
        want = want_of(a["value"]);
    }
    start_job([mode, want] { run_next(mode, want); });
    return scan_status();
}

json scan_status()
{
    std::lock_guard lock(g_mutex);
    return { { "busy", g_busy.load() }, { "progress", g_progress.load() }, { "count", g_hits.size() }, { "round", g_round },
             { "type", type_name(g_type) }, { "message", g_message }, { "tooMany", g_too_many } };
}

json scan_results(const json& a)
{
    size_t off = a.value("offset", 0), lim = std::min<size_t>(a.value("limit", 100), 500);
    std::vector<Hit> page;
    Type t;
    size_t total;
    {
        std::lock_guard lock(g_mutex);
        total = g_hits.size();
        for (size_t i = off; i < total && page.size() < lim; i++) page.push_back(g_hits[i]);
        t = g_type;
    }
    json rows = json::array();
    size_t sz = size_of(t);
    uint8_t buf[8];
    for (auto& h : page) {
        bool st = false;
        std::string w = where(h.addr, &st);
        bool live = peek(h.addr, buf, sz);
        uint64_t now = 0;
        if (live) memcpy(&now, buf, sz);
        rows.push_back({ { "address", util::hex(h.addr) }, { "value", shown(live ? now : h.last, t) }, { "previous", shown(h.last, t) },
                         { "live", live }, { "static", st }, { "module", w } });
    }
    return { { "total", total }, { "offset", off }, { "rows", rows }, { "type", type_name(t) } };
}

void scan_reset()
{
    if (g_busy) throw std::runtime_error("wait for the scan to finish");
    std::lock_guard lock(g_mutex);
    g_hits.clear();
    g_hits.shrink_to_fit();
    g_round = 0;
    g_message.clear();
    g_too_many = false;
    g_progress = 0;
}

}
