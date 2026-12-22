#include "loathe/memory.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <map>
#include <mutex>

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

namespace {

// What is under each patched byte: the original, then one layer per patch still on.
struct Patched
{
    uint8_t original = 0;
    std::vector<std::pair<uint64_t, uint8_t>> layers;
};
std::mutex g_patch_mutex;
// Never destroyed: patches can be restored while the process is shutting down.
auto& g_patched = *new std::map<uintptr_t, Patched>;
uint64_t g_patch_id = 0;

}

bool Patch::apply()
{
    std::lock_guard lock(g_patch_mutex);
    if (m_id) return true;
    std::vector<uint8_t> now(m_new.size());
    if (!read(m_addr, now.data(), now.size())) return false;
    if (!write(m_addr, m_new.data(), m_new.size())) return false;
    m_id = ++g_patch_id;
    for (size_t i = 0; i < m_new.size(); i++) {
        auto& b = g_patched[m_addr + i];
        // Something else rewrote this byte (a reloaded module, say): what is there now is the original.
        if (b.layers.empty() || b.layers.back().second != now[i]) b = { now[i], {} };
        b.layers.emplace_back(m_id, m_new[i]);
    }
    return true;
}

bool Patch::restore()
{
    std::lock_guard lock(g_patch_mutex);
    if (!m_id) return true;
    std::vector<uint8_t> under(m_new.size());
    if (!read(m_addr, under.data(), under.size())) return false;
    for (size_t i = 0; i < under.size(); i++) {
        auto it = g_patched.find(m_addr + i);
        if (it == g_patched.end()) continue;
        under[i] = it->second.original;
        for (auto& [id, value] : it->second.layers)
            if (id != m_id) under[i] = value;
    }
    if (!write(m_addr, under.data(), under.size())) return false;
    for (size_t i = 0; i < under.size(); i++) {
        auto it = g_patched.find(m_addr + i);
        if (it == g_patched.end()) continue;
        std::erase_if(it->second.layers, [&](auto& l) { return l.first == m_id; });
        if (it->second.layers.empty()) g_patched.erase(it);
    }
    m_id = 0;
    return true;
}

}
