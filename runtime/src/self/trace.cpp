#include "self/trace.hpp"

#include "core/internal.hpp"
#include "self/self.hpp"
#include "loathe/hook.hpp"
#include "loathe/log.hpp"
#include "loathe/memory.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <Zydis/Zydis.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <vector>

namespace loathe::trace {
namespace {

constexpr bool k64 = sizeof(void*) == 8;
constexpr uint64_t kSeconds = 60, kCountOnly = 5000, kTooMany = 200000;
constexpr int kRegs = k64 ? 4 : 2, kStack = 8;

// What the thunk leaves on the stack, lowest address first.
#pragma pack(push, 8)
struct Frame
{
#if defined(_M_X64) || defined(__x86_64__)
    uint64_t xmm[6][2], pad, r11, r10, r9, r8, rdx, rcx, flags, rax, ret, home[4], stack[1];
#else
    uint32_t xmm[8][4], edx, ecx, flags, eax, ret, stack[1];
#endif
};
#pragma pack(pop)

struct Sample
{
    uint64_t reg[4]{}, xmm[4]{};
    uintptr_t stack[kStack]{}, ret = 0;
    uint8_t parms[64]{};
    int parms_size = 0;
};

// One hooked place. Never freed: a thread may still be in its thunk long after the hook is out.
struct Slot
{
    uintptr_t target = 0;  // code, or the pointer that is swapped
    bool pointer = false;
    uint8_t* thunk = nullptr;
    void** original = nullptr;  // the thunk jumps through this
    uint8_t bytes[16]{};        // the code when first hooked

    // Set while nothing is hooked, read by the thunk.
    uintptr_t node = 0;  // Unreal: the function a script frame must name before its values are read
    int parms_size = 0;

    std::atomic<uint64_t> count{ 0 }, first{ 0 }, last{ 0 }, window{ 0 }, in_window{ 0 }, before{ 0 };
    std::atomic<bool> counting_only{ false }, too_many{ false };
    std::atomic<uint32_t> seq{ 0 };  // odd while the sample is being written
    Sample sample;
    bool in = false;
};

void record(Slot* s, const Frame* f) noexcept
{
    if (s->too_many.load(std::memory_order_relaxed)) return;
    const uint64_t now = GetTickCount64();
    s->count.fetch_add(1, std::memory_order_relaxed);
    uint64_t none = 0;
    s->first.compare_exchange_strong(none, now, std::memory_order_relaxed);
    s->last.store(now, std::memory_order_relaxed);
    uint64_t window = s->window.load(std::memory_order_relaxed);
    if (now - window >= 1000 && s->window.compare_exchange_strong(window, now)) s->in_window.store(0);
    const uint64_t n = s->in_window.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n > kTooMany) s->too_many.store(true, std::memory_order_relaxed);
    if (n > kCountOnly) s->counting_only.store(true, std::memory_order_relaxed);
    if (s->counting_only.load(std::memory_order_relaxed)) return;

    uint32_t seq = s->seq.load(std::memory_order_relaxed);
    if ((seq & 1) || !s->seq.compare_exchange_strong(seq, seq + 1, std::memory_order_acquire)) return;
    Sample& out = s->sample;
#if defined(_M_X64) || defined(__x86_64__)
    out.reg[0] = f->rcx, out.reg[1] = f->rdx, out.reg[2] = f->r8, out.reg[3] = f->r9;
#else
    out.reg[0] = f->ecx, out.reg[1] = f->edx;
#endif
    for (int i = 0; i < 4; i++) memcpy(&out.xmm[i], &f->xmm[i], 8);
    out.ret = static_cast<uintptr_t>(f->ret);
    // Never read past the top of this thread's stack.
    const auto top = reinterpret_cast<uintptr_t>(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase);
    auto at = reinterpret_cast<uintptr_t>(f->stack);
    for (int i = 0; i < kStack; i++, at += sizeof(void*))
        out.stack[i] = at + sizeof(void*) <= top ? *reinterpret_cast<const uintptr_t*>(at) : 0;
    out.parms_size = 0;
#if defined(_M_X64) || defined(__x86_64__)
    // Unreal 4 and 5 FFrame: Node 0x10, Code 0x20, Locals 0x28. No Code means ProcessEvent filled Locals.
    uintptr_t frame[4];
    if (s->node && s->parms_size && mem::read(static_cast<uintptr_t>(f->rdx) + 0x10, frame, sizeof frame) && frame[0] == s->node &&
        !frame[2] && mem::read(frame[3], out.parms, s->parms_size))
        out.parms_size = s->parms_size;
#endif
    s->seq.store(seq + 2, std::memory_order_release);
}

// ---------- thunks ----------

struct Code
{
    uint8_t* p;
    size_t n = 0;
    void add(std::initializer_list<uint8_t> b) { for (auto v : b) p[n++] = v; }
    template <class T> void value(T v) { memcpy(p + n, &v, sizeof v); n += sizeof v; }
};

// Writes one thunk and returns where its jump-through pointer sits. Entry only: every register
// and flag is as the caller left it when the original starts.
void** write_thunk(uint8_t* at, Slot* slot, size_t* length)
{
    Code c{ at };
    if constexpr (k64) {
        c.add({ 0x50, 0x9C, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53 });  // rax, flags, rcx, rdx, r8-r11
        c.add({ 0x48, 0x81, 0xEC, 0x88, 0, 0, 0 });                                          // sub rsp, 136
        for (int i = 0; i < 6; i++) c.add({ 0x0F, 0x11, uint8_t(0x44 + 8 * i), 0x24, uint8_t(32 + 16 * i) });
        c.add({ 0x48, 0xB9 }), c.value(slot);                 // mov rcx, slot
        c.add({ 0x48, 0x8D, 0x54, 0x24, 0x20 });              // lea rdx, [rsp+32]
        c.add({ 0x48, 0xB8 }), c.value(&record);              // mov rax, record
        c.add({ 0xFF, 0xD0 });                                // call rax
        for (int i = 0; i < 6; i++) c.add({ 0x0F, 0x10, uint8_t(0x44 + 8 * i), 0x24, uint8_t(32 + 16 * i) });
        c.add({ 0x48, 0x81, 0xC4, 0x88, 0, 0, 0 });
        c.add({ 0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x9D, 0x58 });
        c.add({ 0xFF, 0x25, 0, 0, 0, 0 });                    // jmp [rip]
    } else {
        c.add({ 0x50, 0x9C, 0x51, 0x52 });                    // eax, flags, ecx, edx
        c.add({ 0x81, 0xEC, 0x80, 0, 0, 0 });                 // sub esp, 128
        for (int i = 0; i < 8; i++) c.add({ 0x0F, 0x11, uint8_t(0x44 + 8 * i), 0x24, uint8_t(16 * i) });
        c.add({ 0x54 });                                      // push esp: the frame
        c.add({ 0x68 }), c.value(slot);                       // push slot
        c.add({ 0xB8 }), c.value(&record);
        c.add({ 0xFF, 0xD0, 0x83, 0xC4, 0x08 });              // call eax; add esp, 8
        for (int i = 0; i < 8; i++) c.add({ 0x0F, 0x10, uint8_t(0x44 + 8 * i), 0x24, uint8_t(16 * i) });
        c.add({ 0x81, 0xC4, 0x80, 0, 0, 0, 0x5A, 0x59, 0x9D, 0x58 });
        c.add({ 0xFF, 0x25 }), c.value(uint32_t(reinterpret_cast<uintptr_t>(at) + c.n + 4));
    }
    auto** original = reinterpret_cast<void**>(at + c.n);
    c.value(static_cast<void*>(nullptr));
    *length = c.n;
    return original;
}

constexpr size_t kThunk = 256, kChunk = 0x10000;

// 64 KB of thunks at a time. On x64 each chunk starts with the unwind data for all of its thunks.
uint8_t* new_thunk()
{
    static uint8_t* chunk = nullptr;
    static size_t used = kChunk;
    if (used + kThunk > kChunk) {
        auto* fresh = static_cast<uint8_t*>(VirtualAlloc(nullptr, kChunk, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!fresh) return nullptr;
        chunk = fresh;
        used = 0;
#if defined(_M_X64) || defined(__x86_64__)
        constexpr size_t count = (kChunk - 0x1000) / kThunk, first = 0x1000;
        // UNWIND_INFO for the pushes and the sub at the top of write_thunk, last one first.
        static const uint8_t unwind[] = { 0x01, 19, 10, 0, 19, 0x01, 17, 0, 12, 0xB0, 10, 0xA0, 8, 0x90, 6, 0x80,
                                          4, 0x20, 3, 0x10, 2, 0x02, 1, 0x00, 0, 0 };
        auto* table = reinterpret_cast<RUNTIME_FUNCTION*>(chunk);
        uint8_t* info = chunk + count * sizeof(RUNTIME_FUNCTION);
        memcpy(info, unwind, sizeof unwind);
        uint8_t scratch[kThunk];
        size_t length = 0;
        write_thunk(scratch, nullptr, &length);
        for (size_t i = 0; i < count; i++) {
            table[i].BeginAddress = DWORD(first + i * kThunk);
            table[i].EndAddress = DWORD(first + i * kThunk + length - sizeof(void*));
            table[i].UnwindData = DWORD(info - chunk);
        }
        RtlAddFunctionTable(table, DWORD(count), reinterpret_cast<DWORD64>(chunk));
        used = first;
#endif
    }
    uint8_t* out = chunk + used;
    used += kThunk;
    return out;
}

// ---------- the trace ----------

struct Row
{
    std::string key, title, member;
    json id, type, params, offsets;  // params: kinds such as "int" or "float", null when unknown
    bool self = false, stack = false;
    std::vector<Slot*> slots;  // more than one when the runtime moved the code
};

struct State
{
    std::mutex mutex;
    std::map<uintptr_t, Slot*> slots;
    std::vector<Row> rows;
    json refused = json::array();
    Engine* engine = nullptr;
    json request;
    std::map<uintptr_t, std::string> callers;
    bool running = false, watched_dashboard = false, moves = false;
    int phase = 1;
    uint64_t started = 0, ended = 0, generation = 0;
    json crashed;
    bool read_marker = false;
};

// Leaked: the game can exit while the watcher thread or a thunk is still using it.
State& state()
{
    static State* s = new State;
    return *s;
}

std::filesystem::path marker() { return paths::file("trace_running.json"); }

std::string hook_name(uintptr_t target) { return "trace:" + util::hex(target); }

// Where a jump stub such as .NET's leads. Other code is returned unchanged.
uintptr_t follow(uintptr_t at)
{
    for (int hop = 0; hop < 4; hop++) {
        uint8_t b[14]{};
        if (!mem::read(at, b, sizeof b)) break;
        const int skip = k64 && b[0] == 0x4C && b[1] == 0x8B && b[2] == 0x15 ? 7 : 0;  // mov r10, [stub data]
        int32_t rel;
        if (b[skip] == 0xFF && b[skip + 1] == 0x25) {
            memcpy(&rel, b + skip + 2, 4);
            const uintptr_t slot = k64 ? at + skip + 6 + rel : uintptr_t(uint32_t(rel));
            const auto to = mem::read_ptr(slot);
            if (!to || !*to) break;
            at = *to;
        } else if (b[0] == 0xE9) {
            memcpy(&rel, b + 1, 4);
            at += 5 + rel;
        } else {
            break;
        }
    }
    return at;
}

// Bytes from start to the function's last instruction, looking no further than 16.
size_t length_of(uintptr_t start)
{
#if defined(_M_X64) || defined(__x86_64__)
    DWORD64 base = 0;
    if (const auto* f = RtlLookupFunctionEntry(start, &base, nullptr); f && base + f->BeginAddress == start)
        return f->EndAddress - f->BeginAddress;
#endif
    ZydisDecoder decoder;
    ZydisDecoderInit(&decoder, k64 ? ZYDIS_MACHINE_MODE_LONG_64 : ZYDIS_MACHINE_MODE_LEGACY_32,
                     k64 ? ZYDIS_STACK_WIDTH_64 : ZYDIS_STACK_WIDTH_32);
    size_t at = 0, reach = 0;
    while (at < 16) {
        uint8_t bytes[15]{};
        size_t have = sizeof bytes;
        while (have && !mem::read(start + at, bytes, have)) have--;
        ZydisDecodedInstruction i;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, bytes, have, &i, ops))) break;
        at += i.length;
        const bool branch = i.meta.category == ZYDIS_CATEGORY_COND_BR || i.meta.category == ZYDIS_CATEGORY_UNCOND_BR;
        if (branch && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && ops[0].imm.is_relative)
            if (const auto to = static_cast<int64_t>(at) + ops[0].imm.value.s; to > static_cast<int64_t>(reach) && to < 4096)
                reach = static_cast<size_t>(to);
        const bool ends = i.meta.category == ZYDIS_CATEGORY_RET || i.meta.category == ZYDIS_CATEGORY_UNCOND_BR ||
                          i.mnemonic == ZYDIS_MNEMONIC_INT3;
        if (ends && at > reach) break;
    }
    return at;
}

// Why this code must not be hooked, or "".
std::string refusal(uintptr_t at)
{
    MEMORY_BASIC_INFORMATION m{};
    if (!at || !VirtualQuery(reinterpret_cast<void*>(at), &m, sizeof m) || m.State != MEM_COMMIT ||
        !(m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return "It has no code that can run.";
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(at), &module)) {
        if (module == paths::self() && paths::self()) return "It is part of Seer.";
        wchar_t file[MAX_PATH], windows[MAX_PATH];
        const auto n = GetWindowsDirectoryW(windows, MAX_PATH);
        if (n && GetModuleFileNameW(module, file, MAX_PATH) && _wcsnicmp(file, windows, n) == 0)
            return "It belongs to Windows, which Seer itself needs.";
    }
    for (const auto& h : hooks::list())
        if (h.target == at && h.enabled && !h.name.starts_with("trace:")) return "Seer is already using this function.";
    uint8_t b[2]{};
    mem::read(at, b, 2);
    if (b[0] == 0xE9 || b[0] == 0xEB || (b[0] == 0xFF && b[1] == 0x25)) return "It only jumps somewhere else, or something already changed it.";
    if (length_of(at) < 16) return "It is too short to hook safely.";
    return "";
}

// The slot for a place, hooked but still off. Null with a reason when it cannot be.
Slot* slot_for(State& s, uintptr_t target, bool pointer, std::string& why)
{
    if (const auto it = s.slots.find(target); it != s.slots.end()) {
        Slot* old = it->second;
        uint8_t now[16]{};
        if (pointer || (mem::read(target, now, 16) && memcmp(now, old->bytes, 16) == 0)) return old;
        hooks::remove(hook_name(target));  // other code lives here now
        s.slots.erase(it);
    }
    auto* slot = new Slot;
    slot->target = target;
    slot->pointer = pointer;
    slot->thunk = new_thunk();
    if (!slot->thunk) {
        delete slot;
        why = "Seer ran out of memory.";
        return nullptr;
    }
    size_t length = 0;
    slot->original = write_thunk(slot->thunk, slot, &length);
    FlushInstructionCache(GetCurrentProcess(), slot->thunk, length);
    if (!pointer) {
        mem::read(target, slot->bytes, 16);
        if (!hooks::create(hook_name(target), target, slot->thunk, slot->original)) {
            hooks::remove(hook_name(target));
            why = "Seer could not hook it.";
            return nullptr;  // the slot and its thunk stay unused
        }
    }
    return s.slots[target] = slot;
}

void reset(Slot& s)
{
    s.count = 0, s.first = 0, s.last = 0, s.window = 0, s.in_window = 0, s.before = 0;
    s.counting_only = false, s.too_many = false;
    s.sample = Sample{};
    s.seq = 0;
}

// Puts one slot in (queued for code hooks) or takes it out.
void set(Slot& s, bool on)
{
    if (s.in == on) return;
    if (!s.pointer) {
        if (hooks::queue(hook_name(s.target), on)) s.in = on;
        return;
    }
    auto** place = reinterpret_cast<void**>(s.target);
    const auto now = mem::read_ptr(s.target);
    if (!now || !mem::readable(s.target, sizeof(void*))) { s.in = false; return; }
    if (on) {
        *s.original = reinterpret_cast<void*>(*now);
        s.in = InterlockedCompareExchangePointer(place, s.thunk, *s.original) == *s.original;
    } else {
        InterlockedCompareExchangePointer(place, *s.original, s.thunk);
        s.in = false;
    }
}

void stop_locked(State& s)
{
    if (!s.running) return;
    for (auto& row : s.rows)
        for (Slot* slot : row.slots) set(*slot, false);
    hooks::apply();
    s.running = false;
    s.ended = GetTickCount64();
    std::error_code ec;
    std::filesystem::remove(marker(), ec);
}

// Turns one target from the engine into hooked slots on a row. Returns why not, or "".
std::string attach(State& s, Row& row, const json& t)
{
    const bool pointer = t.value("pointer", false);
    uintptr_t at = static_cast<uintptr_t>(util::parse_hex(t.value("address", "")).value_or(0));
    if (!pointer) at = follow(at);
    for (Slot* have : row.slots)
        if (have->target == at) return "";
    std::string why;
    if (pointer) why = mem::read_ptr(at).value_or(0) ? "" : "It has no code that can run.";
    else why = refusal(at);
    if (!why.empty()) return why;
    Slot* slot = slot_for(s, at, pointer, why);
    if (!slot) return why;
    if (slot->in) return "It runs the same code as another function, so Seer cannot tell them apart.";
    reset(*slot);
    slot->node = static_cast<uintptr_t>(util::parse_hex(t.value("node", "")).value_or(0));
    slot->parms_size = std::clamp(t.value("parms_size", 0), 0, 64);
    row.slots.push_back(slot);
    set(*slot, true);
    return "";
}

// Stops at the time limit, when the dashboard goes, and takes out what runs too often. .NET
// compiles a busy method again, so its new code is hooked too.
DWORD WINAPI watch(void* arg)
{
    State& s = state();
    const auto generation = reinterpret_cast<uintptr_t>(arg);
    for (int tick = 1;; tick++) {
        Sleep(100);
        Engine* engine = nullptr;
        json request;
        {
            std::lock_guard lock(s.mutex);
            if (!s.running || static_cast<uintptr_t>(s.generation) != generation) return 0;
            if (GetTickCount64() - s.started >= kSeconds * 1000 || (s.watched_dashboard && !detail::dashboard_connected())) {
                stop_locked(s);
                return 0;
            }
            bool changed = false;
            for (auto& row : s.rows)
                for (Slot* slot : row.slots)
                    if (slot->too_many && slot->in) set(*slot, false), changed = true;
            if (changed) hooks::apply();
            if (s.moves && tick % 10 == 0) engine = s.engine, request = s.request;
        }
        if (!engine) continue;
        try {
            const json targets = engine->trace_targets(request);  // may wait for the game, so no lock here
            std::lock_guard lock(s.mutex);
            if (!s.running || static_cast<uintptr_t>(s.generation) != generation) return 0;
            for (const auto& t : targets)
                for (auto& row : s.rows)
                    if (row.key == t.value("key", "") && !row.slots.empty() && !row.slots.back()->too_many) attach(s, row, t);
            hooks::apply();
        } catch (const std::exception& e) {
            log::debug("Trace", "could not look for moved code: {}", e.what());
        }
    }
}

std::string hex_or_null(uint64_t v) { return v ? util::hex(static_cast<uintptr_t>(v)) : "null"; }

std::string show(Engine& engine, const std::string& kind, uint64_t v)
{
    if (kind == "float") { float f; memcpy(&f, &v, 4); return std::format("{}", f); }
    if (kind == "double") { double d; memcpy(&d, &v, 8); return std::format("{}", d); }
    if (kind == "bool") return (v & 0xFF) ? "true" : "false";
    if (kind == "int") return std::to_string(static_cast<int32_t>(v));
    if (kind == "uint") return std::to_string(static_cast<uint32_t>(v));
    if (kind == "long") return std::to_string(static_cast<int64_t>(v));
    if (kind == "object" && v) {
        const std::string name = engine.object_name(static_cast<uintptr_t>(v));
        if (!name.empty()) return name;
    }
    return kind == "value" ? "?" : hex_or_null(v);
}

// The last values as text, or null when there is nothing Seer can read safely.
json arguments(Engine& engine, const Row& row, const Slot& slot, const Sample& s)
{
    json out = json::array();
    if (slot.pointer) {
        if (!s.parms_size || !row.params.is_array()) return nullptr;
        for (size_t i = 0; i < row.params.size() && i < row.offsets.size(); i++) {
            const std::string kind = row.params[i];
            const int at = row.offsets[i];
            const int size = kind == "double" || kind == "long" || kind == "object" ? 8 : kind == "bool" ? 1 : 4;
            uint64_t v = 0;
            if (at < 0 || at + size > s.parms_size) out.push_back("?");
            else memcpy(&v, s.parms + at, size), out.push_back(show(engine, kind, v));
        }
        return out;
    }
    if (!row.params.is_array()) {  // nothing is known about them, so show what was in the first places
        for (int i = 0; i < 4; i++) out.push_back(hex_or_null(k64 ? s.reg[i] : s.stack[i]));
        return out;
    }
    if (!k64 && !row.stack) return nullptr;
    int at = row.self ? 1 : 0;
    for (const std::string kind : row.params) {
        uint64_t v = 0;
        if (k64) {
            if (at >= 4 + kStack) break;
            v = at >= 4 ? s.stack[at - 4] : kind == "float" || kind == "double" ? s.xmm[at] : s.reg[at];
            at++;
        } else {
            const int words = kind == "double" || kind == "long" ? 2 : 1;
            if (at + words > kStack) break;
            v = s.stack[at];
            if (words == 2) v |= static_cast<uint64_t>(s.stack[at + 1]) << 32;
            at += words;
        }
        out.push_back(show(engine, kind, v));
    }
    return out;
}

}

json start(Engine& engine, const json& args)
{
    crashed();  // read the old marker before writing a new one
    const bool find = args.value("mode", "watch") == "find";
    const int limit = std::clamp(find ? args.value("limit", 200) : 20, 1, find ? 200 : 20);
    json request = { { "limit", limit } };
    if (args.contains("functions")) {
        request["functions"] = args["functions"];
    } else if (args.contains("search")) {
        json functions = json::array();
        const json found = self::explorer_search(engine, { { "query", args["search"] }, { "kinds", { "function" } } });
        for (const auto& r : found.value("results", json::array())) {
            const std::string kind = r.value("kind", "");
            if (functions.size() >= size_t(limit) || !r.contains("member") || kind == "field" || kind == "property") continue;
            // A row from the saved list names its type, not the id the game has for it now.
            std::string id = r.value("id", "");
            if (id.empty() && r.contains("type") && r["type"].is_object()) id = engine.class_id(r["type"]);
            if (!id.empty()) functions.push_back({ { "id", id }, { "member", r["member"] } });
        }
        if (functions.empty()) throw std::runtime_error("No function matches that word.");
        request["functions"] = std::move(functions);
    } else if (args.contains("id")) {
        request["id"] = args["id"];
    }
    if (request.contains("functions") && request["functions"].size() > size_t(limit)) throw std::runtime_error(std::format("Pick at most {} functions.", limit));

    State& s = state();
    {
        std::lock_guard lock(s.mutex);
        stop_locked(s);
    }
    const json targets = engine.trace_targets(request);
    if (targets.is_null()) throw std::runtime_error("Seer cannot watch calls in this kind of game yet.");

    std::lock_guard lock(s.mutex);
    stop_locked(s);
    s.rows.clear(), s.callers.clear();
    s.refused = json::array();
    s.moves = false;
    // Two names for one address means the compiler folded them: neither can be told apart.
    std::map<std::string, std::set<std::string>> at_address;
    for (const auto& t : targets)
        if (!t.value("pointer", false) && !t.value("address", "").empty()) at_address[t.value("address", "")].insert(t.value("key", ""));
    std::set<std::string> seen;
    std::vector<std::pair<Row, json>> wanted;
    for (const auto& t : targets) {
        Row row;
        row.key = t.value("key", ""), row.title = t.value("title", row.key), row.member = t.value("member", "");
        if (!seen.insert(row.key).second || int(seen.size()) > limit) continue;
        std::string why = t.value("why", "");
        if (why.empty() && (t.value("shares_code", false) || (!t.value("pointer", false) && at_address[t.value("address", "")].size() > 1)))
            why = "It runs the same code as another function, so Seer cannot tell them apart.";
        if (!why.empty()) {
            s.refused.push_back({ { "title", row.title }, { "why", why } });
            continue;
        }
        row.id = t.value("id", json()), row.type = t.value("type", json());
        row.params = t.value("params", json()), row.offsets = t.value("offsets", json::array());
        row.self = t.value("self", false), row.stack = t.value("stack", false);
        s.moves |= t.value("moves", false);
        wanted.emplace_back(std::move(row), t);
    }

    // Written before anything is hooked, so a crash leaves it behind.
    json titles = json::array();
    for (const auto& [row, t] : wanted) titles.push_back(row.title);
    if (!wanted.empty()) std::ofstream(marker(), std::ios::trunc) << titles.dump(-1, ' ', false, json::error_handler_t::replace);
    for (auto& [row, t] : wanted) {
        const std::string why = attach(s, row, t);
        if (why.empty()) s.rows.push_back(std::move(row));
        else s.refused.push_back({ { "title", row.title }, { "why", why } });
    }
    hooks::apply();
    std::erase_if(s.rows, [&](const Row& row) {
        Slot& slot = *row.slots.front();
        uint8_t now[16]{};
        if (slot.pointer || !mem::read(slot.target, now, 16) || memcmp(now, slot.bytes, 16) != 0) return false;
        set(slot, false);
        s.refused.push_back({ { "title", row.title }, { "why", "Seer could not hook it." } });
        return true;
    });
    if (s.rows.empty()) {
        std::error_code ec;
        std::filesystem::remove(marker(), ec);
        const std::string why = s.refused.empty() ? "" : " " + s.refused[0].value("why", "");
        throw std::runtime_error("Nothing there can be watched." + why);
    }
    s.engine = &engine;
    s.request = std::move(request);
    s.phase = 1;
    s.running = true;
    s.watched_dashboard = detail::dashboard_connected();
    s.started = GetTickCount64();
    // The watcher holds its own reference on the DLL, so unloading cannot pull its code away.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&watch), &self);
    struct Job { HMODULE self; uintptr_t generation; };
    auto* job = new Job{ self, static_cast<uintptr_t>(++s.generation) };
    HANDLE thread = CreateThread(nullptr, 0, [](void* p) -> DWORD {
        const Job j = *static_cast<Job*>(p);
        delete static_cast<Job*>(p);
        watch(reinterpret_cast<void*>(j.generation));
        FreeLibraryAndExitThread(j.self, 0);
    }, job, 0, nullptr);
    if (!thread) {
        delete job;
        stop_locked(s);
        throw std::runtime_error("Seer could not start watching.");
    }
    CloseHandle(thread);
    return json::object();
}

void phase(int number)
{
    State& s = state();
    std::lock_guard lock(s.mutex);
    if (!s.running || number != 2 || s.phase == 2) return;
    for (auto& [at, slot] : s.slots) slot->before = slot->count.load();
    s.phase = 2;
}

void stop()
{
    State& s = state();
    std::lock_guard lock(s.mutex);
    stop_locked(s);
}

json status()
{
    struct Seen { const Row* row; Slot* slot; Sample sample; uint64_t count = 0, first = 0, last = 0, before = 0; bool counting_only = false, too_many = false; };
    State& s = state();
    std::vector<Row> rows;
    std::vector<Seen> seen;
    json out;
    Engine* engine = nullptr;
    uint64_t started = 0, now = 0;
    int phase = 1;
    {
        std::lock_guard lock(s.mutex);
        rows = s.rows;
        engine = s.engine;
        started = s.started, phase = s.phase;
        now = s.running ? GetTickCount64() : s.ended;
        const uint64_t ran = (now - started) / 1000;
        out = { { "running", s.running }, { "seconds_left", s.running && ran < kSeconds ? kSeconds - ran : 0 }, { "refused", s.refused } };
        for (const auto& row : rows) {
            Seen v{ &row, row.slots.back() };
            for (Slot* slot : row.slots) {
                const uint64_t count = slot->count;
                v.count += count, v.before += slot->before;
                v.counting_only |= slot->counting_only, v.too_many |= slot->too_many;
                if (const uint64_t f = slot->first; f && (!v.first || f < v.first)) v.first = f;
                if (slot->last >= v.last) {
                    v.last = slot->last;
                    if (count) v.slot = slot;
                }
            }
            // A copy that a thread was writing is thrown away, and the next look gets it.
            const uint32_t seq = v.slot->seq.load(std::memory_order_acquire);
            v.sample = v.slot->sample;
            std::atomic_thread_fence(std::memory_order_acquire);
            if ((seq & 1) || seq != v.slot->seq.load(std::memory_order_relaxed) || !seq) v.sample.ret = 0;
            seen.push_back(v);
        }
    }
    // Names are looked up with no lock held: an engine may have to wait for the game.
    json list = json::array();
    const double seconds = std::max(1.0, (now - started) / 1000.0);
    for (const auto& v : seen) {
        const Row& row = *v.row;
        json r = { { "title", row.title }, { "member", row.member }, { "count", v.count }, { "per_second", v.count / seconds },
                   { "first", v.first ? json((v.first - started) / 1000.0) : json() },
                   { "last", v.last ? json((v.last - started) / 1000.0) : json() },
                   { "only_second", phase == 2 && !v.before && v.count > 0 } };
        if (!row.id.is_null()) r["id"] = row.id;
        if (!row.type.is_null()) r["type"] = row.type;
        if (v.sample.ret) {
            if (json args = arguments(*engine, row, *v.slot, v.sample); !args.is_null() && !args.empty()) r["args"] = std::move(args);
            if (!v.slot->pointer) {
                std::string name;
                bool known = false;
                {
                    std::lock_guard lock(s.mutex);
                    if (const auto it = s.callers.find(v.sample.ret); it != s.callers.end()) name = it->second, known = true;
                }
                if (!known) {
                    try { name = engine->method_at(v.sample.ret); } catch (const std::exception&) {}
                    std::lock_guard lock(s.mutex);
                    if (!name.empty()) s.callers[v.sample.ret] = name;
                }
                if (!name.empty()) r["caller"] = name;
            }
        }
        if (v.too_many) r["note"] = "It ran more than 200,000 times a second, so Seer stopped watching it.";
        else if (v.counting_only) r["note"] = "It runs very often, so Seer now only counts it. The values are from before.";
        list.push_back(std::move(r));
    }
    out["rows"] = std::move(list);
    return out;
}

json crashed()
{
    State& s = state();
    std::lock_guard lock(s.mutex);
    if (!s.read_marker && !s.running) {
        s.read_marker = true;
        if (std::ifstream in(marker()); in) {
            json titles = json::parse(in, nullptr, false);
            if (titles.is_array() && std::all_of(titles.begin(), titles.end(), [](const json& t) { return t.is_string(); }))
                s.crashed = std::move(titles);
            in.close();
            std::error_code ec;
            std::filesystem::remove(marker(), ec);
        }
    }
    return s.crashed;
}

void shutdown(bool process_exit)
{
    if (!process_exit) return stop();
    // The other threads are already gone, maybe holding the lock. A normal exit is not a crash.
    if (!state().running) return;
    std::error_code ec;
    std::filesystem::remove(marker(), ec);
}

}
