#include "loathe/image.hpp"
#include "loathe/memory.hpp"

#include <windows.h>
#include <Zydis/Zydis.h>

#include <algorithm>
#include <cstring>
#include <set>

namespace loathe {

namespace {

constexpr size_t kPtr = sizeof(void*);

const ZydisDecoder& decoder()
{
    static ZydisDecoder d = [] {
        ZydisDecoder x;
#if defined(_WIN64)
        ZydisDecoderInit(&x, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
#else
        ZydisDecoderInit(&x, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32);
#endif
        return x;
    }();
    return d;
}

const ZydisFormatter& formatter()
{
    static ZydisFormatter f = [] {
        ZydisFormatter x;
        ZydisFormatterInit(&x, ZYDIS_FORMATTER_STYLE_INTEL);
        return x;
    }();
    return f;
}

std::string demangle_msvc(std::string s)
{
    // ".?AVPlayer@Game@@" -> "Game::Player"
    if (s.rfind(".?A", 0) == 0 && s.size() > 4) s = s.substr(4);
    if (s.size() >= 2 && s.ends_with("@@")) s.resize(s.size() - 2);
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        auto p = s.find('@', start);
        parts.push_back(s.substr(start, p - start));
        if (p == std::string::npos) break;
        start = p + 1;
    }
    std::string out;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (it->empty()) continue;
        if (!out.empty()) out += "::";
        out += *it;
    }
    return out;
}

std::string demangle_itanium(const std::string& s)
{
    // "9SceneTree" or "N5godot9SceneTreeE" -> "SceneTree" / "godot::SceneTree"
    std::string out;
    size_t i = (!s.empty() && s[0] == 'N') ? 1 : 0;
    while (i < s.size() && isdigit((unsigned char)s[i])) {
        size_t n = 0;
        while (i < s.size() && isdigit((unsigned char)s[i])) n = n * 10 + (s[i++] - '0');
        if (i + n > s.size()) break;
        if (!out.empty()) out += "::";
        out += s.substr(i, n);
        i += n;
    }
    return out.empty() ? s : out;
}

}

std::shared_ptr<Image> Image::open(const scan::Module& m)
{
    if (!m.base) return nullptr;
    auto img = std::shared_ptr<Image>(new Image());
    img->m_mod = m;
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(m.base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(m.base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        Section s;
        char name[9] = {};
        memcpy(name, sec[i].Name, 8);
        s.name = name;
        s.a = m.base + sec[i].VirtualAddress;
        s.b = s.a + std::max(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData);
        s.flags = sec[i].Characteristics;
        img->m_sections.push_back(s);
        if (s.flags & IMAGE_SCN_MEM_EXECUTE) img->m_code.push_back({ s.a, s.b });
        else if ((s.flags & IMAGE_SCN_MEM_READ) && !(s.flags & IMAGE_SCN_MEM_DISCARDABLE)) img->m_data.push_back({ s.a, s.b });
    }
#if defined(_WIN64)
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (dir.VirtualAddress && dir.Size) {
        img->m_pdata = reinterpret_cast<const void*>(m.base + dir.VirtualAddress);
        img->m_pdata_count = dir.Size / sizeof(RUNTIME_FUNCTION);
    }
#endif
    return img;
}

bool Image::in_code(uintptr_t a) const
{
    for (auto& r : m_code)
        if (a >= r.begin && a < r.end) return true;
    return false;
}

std::string Image::section_of(uintptr_t a) const
{
    for (auto& s : m_sections)
        if (a >= s.a && a < s.b) return s.name;
    return {};
}

std::optional<Insn> Image::decode(uintptr_t a) const
{
    uint8_t buf[ZYDIS_MAX_INSTRUCTION_LENGTH];
    if (!mem::read(a, buf, sizeof buf)) {
        // Near the end of a mapping: read what we can.
        size_t n = 1;
        while (n < sizeof buf && mem::read(a, buf, n + 1)) n++;
        if (!mem::read(a, buf, n)) return std::nullopt;
    }
    ZydisDecodedInstruction ins;
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder(), buf, sizeof buf, &ins, ops))) return std::nullopt;
    Insn out;
    out.addr = a;
    out.len = ins.length;
    char text[128];
    if (ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&formatter(), &ins, ops, ins.operand_count_visible, text, sizeof text, a, ZYAN_NULL)))
        out.text = text;
    out.is_call = ins.meta.category == ZYDIS_CATEGORY_CALL;
    out.is_jmp = ins.meta.category == ZYDIS_CATEGORY_UNCOND_BR || ins.meta.category == ZYDIS_CATEGORY_COND_BR;
    out.is_ret = ins.meta.category == ZYDIS_CATEGORY_RET;
    if (ins.raw.disp.size == 32) out.disp_at = ins.raw.disp.offset;
    if (ins.raw.imm[0].size) {
        out.imm_at = ins.raw.imm[0].offset;
        out.imm_size = ins.raw.imm[0].size / 8;
    }
    for (unsigned i = 0; i < ins.operand_count_visible; i++) {
        const auto& op = ops[i];
        ZyanU64 abs = 0;
        if (op.type == ZYDIS_OPERAND_TYPE_MEMORY && op.mem.index == ZYDIS_REGISTER_NONE &&
            (op.mem.base == ZYDIS_REGISTER_RIP || op.mem.base == ZYDIS_REGISTER_EIP || op.mem.base == ZYDIS_REGISTER_NONE)) {
            if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&ins, &op, a, &abs))) out.mem_target = (uintptr_t)abs;
        } else if (op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op.imm.is_relative && (out.is_call || out.is_jmp)) {
            if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&ins, &op, a, &abs))) out.branch = (uintptr_t)abs;
        } else if (op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && !op.imm.is_relative && sizeof(void*) == 4 && contains((uintptr_t)op.imm.value.u)) {
            // 32-bit code pushes and moves absolute addresses as immediates.
            out.mem_target = (uintptr_t)op.imm.value.u;
        }
    }
    return out;
}

std::vector<Insn> Image::decode_range(uintptr_t a, uintptr_t b, size_t max) const
{
    std::vector<Insn> out;
    while (a < b && out.size() < max) {
        auto i = decode(a);
        if (!i) break;
        out.push_back(*i);
        a += i->len;
    }
    return out;
}

std::vector<Image::Branch> Image::branches(uintptr_t a, uintptr_t b) const
{
    std::vector<Branch> out;
    std::vector<uint8_t> code(std::min<size_t>(b > a ? b - a : 0, 1 << 16));
    if (code.empty() || !mem::read(a, code.data(), code.size())) return out;
    ZydisDecodedInstruction ins;
    for (size_t i = 0; i < code.size() && ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder(), nullptr, code.data() + i, code.size() - i, &ins)); i += ins.length) {
        const bool call = ins.meta.category == ZYDIS_CATEGORY_CALL;
        if ((call || ins.meta.category == ZYDIS_CATEGORY_UNCOND_BR || ins.meta.category == ZYDIS_CATEGORY_COND_BR) && ins.raw.imm[0].is_relative)
            out.push_back({ static_cast<uintptr_t>(a + i + ins.length + ins.raw.imm[0].value.s), call });
    }
    return out;
}

std::optional<uintptr_t> Image::func_of(uintptr_t a) const
{
    if (!contains(a)) return std::nullopt;
#if defined(_WIN64)
    if (m_pdata) {
        auto rf = static_cast<const RUNTIME_FUNCTION*>(m_pdata);
        uint32_t r = rva(a);
        size_t lo = 0, hi = m_pdata_count;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (rf[mid].EndAddress <= r) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= m_pdata_count || rf[lo].BeginAddress > r) return std::nullopt;
        const RUNTIME_FUNCTION* cur = &rf[lo];
        // Follow chained unwind info back to the primary function.
        for (int guard = 0; guard < 32; guard++) {
            auto ui = reinterpret_cast<const uint8_t*>(m_mod.base + (cur->UnwindData & ~1u));
            if (!mem::readable(reinterpret_cast<uintptr_t>(ui), 4)) break;
            if (!((ui[0] >> 3) & UNW_FLAG_CHAININFO)) break;
            size_t codes = (ui[2] + 1) & ~1u;
            cur = reinterpret_cast<const RUNTIME_FUNCTION*>(ui + 4 + codes * 2);
        }
        return m_mod.base + cur->BeginAddress;
    }
#endif
    // No unwind table (32-bit): walk back to padding before a 16-byte boundary.
    for (uintptr_t p = a & ~uintptr_t(0xF); p > a - 0x10000 && contains(p); p -= 0x10) {
        uint8_t prev = 0;
        if (!mem::read(p - 1, &prev, 1)) break;
        if (prev == 0xCC || prev == 0x90 || prev == 0xC3) return p;
    }
    return std::nullopt;
}

std::optional<uintptr_t> Image::func_end(uintptr_t start) const
{
    uintptr_t next_func = UINTPTR_MAX;
#if defined(_WIN64)
    if (m_pdata) {
        auto rf = static_cast<const RUNTIME_FUNCTION*>(m_pdata);
        uint32_t r = rva(start);
        auto it = std::lower_bound(rf, rf + m_pdata_count, r, [](const RUNTIME_FUNCTION& f, uint32_t v) { return f.BeginAddress < v; });
        if (it != rf + m_pdata_count && it->BeginAddress == r) return m_mod.base + it->EndAddress;
        // A small function without an entry of its own still ends before the next one that has one.
        if (it != rf + m_pdata_count) next_func = m_mod.base + it->BeginAddress;
    }
#endif
    // Decode until a ret followed by padding, or a jump followed by int3, which is how a tail call ends one.
    std::vector<uint8_t> code(1 << 15);
    while (!mem::read(start, code.data(), code.size())) {  // near the end of a mapping: read what we can
        if (code.size() == 1) return std::nullopt;
        code.resize(code.size() / 2);
    }
    ZydisDecodedInstruction ins;
    size_t i = 0;
    for (int n = 0; n < 8192 && i < code.size(); n++) {
        if (start + i >= next_func) return next_func;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder(), nullptr, code.data() + i, code.size() - i, &ins))) return std::nullopt;
        i += ins.length;
        const bool ret = ins.meta.category == ZYDIS_CATEGORY_RET, jump = ins.meta.category == ZYDIS_CATEGORY_UNCOND_BR;
        if (!ret && !jump) continue;
        uint8_t next = 0xCC;
        mem::read(start + i, &next, 1);
        if (next == 0xCC || (ret && next == 0x90)) return start + i;
    }
    return start + i;
}

std::vector<uintptr_t> Image::find_string(const std::string& s, bool wide_too) const
{
    std::vector<uintptr_t> out;
    scan::Pattern p;
    for (unsigned char c : s) p.bytes.push_back(c);
    p.bytes.push_back(0);
    for (auto h : scan::find(p, m_data, 32)) {
        uint8_t before = 0;
        if (mem::read(h - 1, &before, 1) && before != 0) continue;  // must be a whole string
        out.push_back(h);
    }
    if (wide_too) {
        scan::Pattern w;
        for (unsigned char c : s) { w.bytes.push_back(c); w.bytes.push_back(0); }
        w.bytes.push_back(0);
        w.bytes.push_back(0);
        for (auto h : scan::find(w, m_data, 32)) out.push_back(h);
    }
    return out;
}

std::vector<uintptr_t> Image::code_refs(uintptr_t target, size_t limit) const
{
    auto found = code_refs(std::vector{ target }, limit);
    return found.empty() ? std::vector<uintptr_t>{} : std::move(found.begin()->second);
}

std::map<uintptr_t, std::vector<uintptr_t>> Image::code_refs(std::vector<uintptr_t> targets, size_t limit) const
{
    std::map<uintptr_t, std::vector<uintptr_t>> out;
    std::sort(targets.begin(), targets.end());
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    size_t open = limit ? targets.size() : 0;  // targets that still want more
    for (auto& r : m_code) {
        if (!mem::readable(r.begin, r.end - r.begin)) continue;
        auto p = reinterpret_cast<const uint8_t*>(r.begin);
        size_t n = r.end - r.begin;
        for (size_t i = 0; i + 4 <= n && open; i++) {
            int32_t v;
            memcpy(&v, p + i, 4);
            uintptr_t at = r.begin + i;
#if defined(_WIN64)
            // RIP relative: target = end of instruction + disp. The instruction may
            // have up to 4 immediate bytes after the displacement.
            const uintptr_t low = at + 4 + v, high = low + 4;
#else
            const uintptr_t low = (uint32_t)v, high = low;
#endif
            if (high < targets.front() || low > targets.back()) continue;
            for (auto t = std::lower_bound(targets.begin(), targets.end(), low); t != targets.end() && *t <= high; ++t) {
                auto& refs = out[*t];
                if (refs.size() >= limit) continue;
                // Confirm by decoding from a few bytes earlier.
                for (int back = 1; back <= 10; back++) {
                    auto ins = decode(at - back);
                    if (!ins || ins->addr + ins->len <= at) continue;
                    if (ins->mem_target && *ins->mem_target == *t && std::find(refs.begin(), refs.end(), ins->addr) == refs.end()) {
                        refs.push_back(ins->addr);
                        open -= refs.size() == limit;
                        break;
                    }
                }
            }
        }
    }
    return out;
}

std::vector<uintptr_t> Image::callers(uintptr_t func, size_t limit) const
{
    std::set<uintptr_t> funcs;
    for (auto& r : m_code) {
        if (!mem::readable(r.begin, r.end - r.begin)) continue;
        auto p = reinterpret_cast<const uint8_t*>(r.begin);
        size_t n = r.end - r.begin;
        for (size_t i = 0; i + 5 <= n && funcs.size() < limit; i++) {
            if (p[i] != 0xE8 && p[i] != 0xE9) continue;
            int32_t rel;
            memcpy(&rel, p + i + 1, 4);
            if (r.begin + i + 5 + rel != func) continue;
            if (auto f = func_of(r.begin + i)) funcs.insert(*f);
        }
    }
    return { funcs.begin(), funcs.end() };
}

std::vector<uintptr_t> Image::callees(uintptr_t func, int depth) const
{
    std::set<uintptr_t> out, frontier{ func };
    for (int d = 0; d < std::max(depth, 1); d++) {
        std::set<uintptr_t> next;
        for (uintptr_t f : frontier) {
            auto end = func_end(f);
            if (!end) continue;
            for (auto& i : decode_range(f, *end)) {
                if (i.is_call && i.branch && in_code(*i.branch) && out.insert(*i.branch).second) next.insert(*i.branch);
            }
        }
        frontier = std::move(next);
    }
    return { out.begin(), out.end() };
}

std::vector<uintptr_t> Image::vtables(const std::string& cls) const
{
    std::vector<uintptr_t> out;
    auto ptr_slots = [&](uintptr_t value) {
        std::vector<uintptr_t> slots;
        for (auto& r : m_data) {
            if (!mem::readable(r.begin, r.end - r.begin)) continue;
            for (uintptr_t a = (r.begin + kPtr - 1) & ~(kPtr - 1); a + kPtr <= r.end; a += kPtr)
                if (*reinterpret_cast<const uintptr_t*>(a) == value) slots.push_back(a);
        }
        return slots;
    };
    auto u32_slots = [&](uint32_t value) {
        std::vector<uintptr_t> slots;
        for (auto& r : m_data) {
            if (!mem::readable(r.begin, r.end - r.begin)) continue;
            for (uintptr_t a = (r.begin + 3) & ~uintptr_t(3); a + 4 <= r.end; a += 4)
                if (*reinterpret_cast<const uint32_t*>(a) == value) slots.push_back(a);
        }
        return slots;
    };

    // MSVC: TypeDescriptor name ".?AV<cls>@@" (or .?AU for structs).
    for (const char* prefix : { ".?AV", ".?AU" }) {
        std::string mangled = prefix;
        auto parts = std::vector<std::string>{};
        // "Game::Player" -> ".?AVPlayer@Game@@"
        std::string rest = cls;
        size_t pos;
        while ((pos = rest.find("::")) != std::string::npos) { parts.push_back(rest.substr(0, pos)); rest = rest.substr(pos + 2); }
        parts.push_back(rest);
        for (auto it = parts.rbegin(); it != parts.rend(); ++it) mangled += *it + "@";
        mangled += "@";
        for (uintptr_t name : find_string(mangled, false)) {
            uintptr_t td = name - 2 * kPtr;
#if defined(_WIN64)
            for (uintptr_t ref : u32_slots(rva(td))) {
                uintptr_t col = ref - 12;
                if (*reinterpret_cast<const uint32_t*>(col) != 1) continue;
                if (*reinterpret_cast<const uint32_t*>(col + 20) != rva(col)) continue;
                for (uintptr_t slot : ptr_slots(col)) out.push_back(slot + kPtr);
            }
#else
            for (uintptr_t ref : u32_slots((uint32_t)td)) {
                uintptr_t col = ref - 12;
                if (*reinterpret_cast<const uint32_t*>(col) != 0) continue;
                for (uintptr_t slot : ptr_slots(col)) out.push_back(slot + kPtr);
            }
#endif
        }
        if (!out.empty()) return out;
    }

    // GCC/Clang (MinGW builds such as Godot): typeinfo name "<len><cls>".
    std::string itanium = std::to_string(cls.size()) + cls;
    for (uintptr_t name : find_string(itanium, false)) {
        for (uintptr_t ti_name_slot : ptr_slots(name)) {
            uintptr_t ti = ti_name_slot - kPtr;
            for (uintptr_t slot : ptr_slots(ti)) out.push_back(slot + kPtr);
        }
    }
    return out;
}

std::string Image::rtti_name(uintptr_t object) const
{
    auto vptr = mem::read_ptr(object);
    if (!vptr || !*vptr) return {};
    auto meta = mem::read_ptr(*vptr - kPtr);
    if (!meta || !*meta) return {};
    // MSVC CompleteObjectLocator.
    if (auto sig = mem::read<uint32_t>(*meta)) {
#if defined(_WIN64)
        if (*sig == 1) {
            auto td_rva = mem::read<uint32_t>(*meta + 12);
            auto self_rva = mem::read<uint32_t>(*meta + 20);
            if (td_rva && self_rva) {
                uintptr_t base = *meta - *self_rva;
                std::string n = mem::read_cstr(base + *td_rva + 2 * kPtr, 256);
                if (n.rfind(".?A", 0) == 0) return demangle_msvc(n);
            }
        }
#else
        if (*sig == 0) {
            if (auto td = mem::read_ptr(*meta + 12)) {
                std::string n = mem::read_cstr(*td + 2 * kPtr, 256);
                if (n.rfind(".?A", 0) == 0) return demangle_msvc(n);
            }
        }
#endif
    }
    // Itanium type_info: { vptr, const char* name }.
    if (auto name = mem::read_ptr(*meta + kPtr)) {
        std::string n = mem::read_cstr(*name, 256);
        if (!n.empty() && (isdigit((unsigned char)n[0]) || n[0] == 'N')) return demangle_itanium(n);
    }
    return {};
}

}
