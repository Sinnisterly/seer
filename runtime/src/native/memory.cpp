#include "loathe/memory.hpp"
#include "loathe/util.hpp"

#include <windows.h>

namespace loathe::mem {

bool readable(uintptr_t addr, size_t n)
{
    if (addr < 0x10000) return false;
    uintptr_t a = addr, end = addr + n;
    while (a < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof mbi)) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || mbi.Protect == 0) return false;
        a = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

bool read(uintptr_t addr, void* out, size_t n)
{
    if (addr < 0x10000) return false;
    SIZE_T got = 0;
    // ReadProcessMemory on our own process fails cleanly on bad memory instead of crashing.
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(addr), out, n, &got) && got == n;
}

bool write(uintptr_t addr, const void* data, size_t n)
{
    if (addr < 0x10000 || !readable(addr, n)) return false;
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), n, PAGE_EXECUTE_READWRITE, &old)) return false;
    SIZE_T wrote = 0;
    bool ok = WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(addr), data, n, &wrote) && wrote == n;
    DWORD tmp;
    VirtualProtect(reinterpret_cast<void*>(addr), n, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(addr), n);
    return ok;
}

std::optional<uintptr_t> read_ptr(uintptr_t addr) { return read<uintptr_t>(addr); }

std::string read_cstr(uintptr_t addr, size_t max)
{
    std::string out;
    char c;
    while (out.size() < max && read(addr + out.size(), &c, 1) && c) out += c;
    return out;
}

std::string read_wstr(uintptr_t addr, size_t max)
{
    std::wstring out;
    wchar_t c;
    while (out.size() < max && read(addr + out.size() * 2, &c, 2) && c) out += c;
    return util::narrow(out);
}

std::optional<uintptr_t> chain(uintptr_t base, std::span<const int64_t> offsets, std::vector<uintptr_t>* steps)
{
    if (steps) steps->push_back(base);
    if (offsets.empty()) return base;
    auto p = read_ptr(base);
    if (!p || !*p) return std::nullopt;
    uintptr_t cur = *p;
    for (size_t i = 0; i + 1 < offsets.size(); i++) {
        uintptr_t at = cur + offsets[i];
        if (steps) steps->push_back(at);
        auto next = read_ptr(at);
        if (!next || !*next) return std::nullopt;
        cur = *next;
    }
    uintptr_t final_addr = cur + offsets.back();
    if (steps) steps->push_back(final_addr);
    return final_addr;
}

bool Patch::apply()
{
    if (m_applied) return true;
    m_old.resize(m_new.size());
    if (!read(m_addr, m_old.data(), m_old.size())) return false;
    if (!write(m_addr, m_new.data(), m_new.size())) return false;
    m_applied = true;
    return true;
}

bool Patch::restore()
{
    if (!m_applied) return true;
    if (!write(m_addr, m_old.data(), m_old.size())) return false;
    m_applied = false;
    return true;
}

}
