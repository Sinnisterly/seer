#include "loathe/scan.hpp"
#include "loathe/util.hpp"

#include <windows.h>
#include <psapi.h>

#include <cstring>
#include <format>

namespace loathe::scan {

std::optional<Pattern> Pattern::parse(std::string_view text)
{
    Pattern p;
    std::string t;
    for (char c : text) if (!isspace((unsigned char)c)) t += c;
    // Accept spaced ("48 8B ?") and packed ("488B??") forms. Tokenize by spaces first.
    auto tokens = util::split(util::trim(text), ' ');
    bool spaced = tokens.size() > 1;
    auto hexval = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    if (spaced) {
        for (auto& tok : tokens) {
            if (tok.empty()) continue;
            if (tok == "?" || tok == "??" || tok == "*" || tok == "**") { p.bytes.push_back(-1); continue; }
            if (tok.size() != 2) return std::nullopt;
            int a = hexval(tok[0]), b = hexval(tok[1]);
            if (a < 0 || b < 0) return std::nullopt;
            p.bytes.push_back((int16_t)(a * 16 + b));
        }
    } else {
        for (size_t i = 0; i < t.size();) {
            if (t[i] == '?' || t[i] == '*') {
                p.bytes.push_back(-1);
                i += (i + 1 < t.size() && (t[i + 1] == '?' || t[i + 1] == '*')) ? 2 : 1;
                continue;
            }
            if (i + 1 >= t.size()) return std::nullopt;
            int a = hexval(t[i]), b = hexval(t[i + 1]);
            if (a < 0 || b < 0) return std::nullopt;
            p.bytes.push_back((int16_t)(a * 16 + b));
            i += 2;
        }
    }
    if (p.bytes.empty() || p.fixed() == 0) return std::nullopt;
    return p;
}

std::string Pattern::str() const
{
    std::string out;
    for (size_t i = 0; i < bytes.size(); i++) {
        if (i) out += ' ';
        out += bytes[i] < 0 ? std::string("?") : std::format("{:02X}", bytes[i]);
    }
    return out;
}

size_t Pattern::fixed() const
{
    size_t n = 0;
    for (auto b : bytes) n += b >= 0;
    return n;
}

static std::wstring module_file(HMODULE h)
{
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(h, buf, MAX_PATH);
    return std::wstring(buf, n);
}

static Module make(HMODULE h)
{
    Module m;
    MODULEINFO mi{};
    GetModuleInformation(GetCurrentProcess(), h, &mi, sizeof mi);
    m.path = module_file(h);
    auto slash = m.path.find_last_of(L"\\/");
    m.name = util::narrow(slash == std::wstring::npos ? m.path : m.path.substr(slash + 1));
    m.base = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
    m.size = mi.SizeOfImage;
    return m;
}

std::optional<Module> module(std::string_view name)
{
    HMODULE h = name.empty() ? GetModuleHandleW(nullptr) : GetModuleHandleW(util::widen(name).c_str());
    if (!h) return std::nullopt;
    return make(h);
}

std::vector<Module> modules()
{
    std::vector<Module> out;
    HMODULE mods[1024];
    DWORD need = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return out;
    size_t n = std::min<size_t>(need / sizeof(HMODULE), 1024);
    for (size_t i = 0; i < n; i++) out.push_back(make(mods[i]));
    return out;
}

static void find_in(const Pattern& p, uintptr_t begin, uintptr_t end, size_t limit, std::vector<uintptr_t>& out)
{
    const size_t n = p.bytes.size();
    if (end - begin < n) return;
    // Anchor on the first fixed byte and memchr to it, then compare the rest.
    size_t first = 0;
    while (p.bytes[first] < 0) first++;
    const uint8_t key = (uint8_t)p.bytes[first];
    const uint8_t* s = reinterpret_cast<const uint8_t*>(begin);
    const uint8_t* e = reinterpret_cast<const uint8_t*>(end) - n + 1;
    const uint8_t* cur = s + first;
    while (cur < e + first) {
        cur = static_cast<const uint8_t*>(memchr(cur, key, (e + first) - cur));
        if (!cur) break;
        const uint8_t* start = cur - first;
        bool ok = true;
        for (size_t i = 0; i < n; i++) {
            if (p.bytes[i] >= 0 && start[i] != (uint8_t)p.bytes[i]) { ok = false; break; }
        }
        if (ok) {
            out.push_back(reinterpret_cast<uintptr_t>(start));
            if (out.size() >= limit) return;
        }
        cur++;
    }
}

std::vector<uintptr_t> find(const Pattern& p, const std::vector<Range>& ranges, size_t limit)
{
    std::vector<uintptr_t> out;
    for (auto& r : ranges) {
        // Walk committed, readable regions only.
        uintptr_t a = r.begin;
        while (a < r.end && out.size() < limit) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof mbi)) break;
            uintptr_t rb = reinterpret_cast<uintptr_t>(mbi.BaseAddress), re = rb + mbi.RegionSize;
            uintptr_t lo = std::max(a, rb), hi = std::min(r.end, re);
            bool ok = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && mbi.Protect != 0;
            if (ok && hi > lo) find_in(p, lo, hi, limit, out);
            a = re;
        }
    }
    return out;
}

std::vector<uintptr_t> find(const Pattern& p, const Module& m, size_t limit)
{
    return find(p, { Range{ m.base, m.base + m.size } }, limit);
}

uintptr_t rip(uintptr_t insn, int disp_at, int len)
{
    int32_t disp;
    memcpy(&disp, reinterpret_cast<const void*>(insn + disp_at), 4);
    return insn + len + disp;
}

}
