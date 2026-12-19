#pragma once
// Safe reads and writes of game memory. Bad addresses return nothing instead of
// crashing the game.
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace loathe::mem {

bool readable(uintptr_t addr, size_t n);
bool read(uintptr_t addr, void* out, size_t n);
bool write(uintptr_t addr, const void* data, size_t n);  // handles page protection

template <class T> std::optional<T> read(uintptr_t addr)
{
    T v;
    if (!read(addr, &v, sizeof v)) return std::nullopt;
    return v;
}
template <class T> bool write(uintptr_t addr, const T& v) { return write(addr, &v, sizeof v); }

std::optional<uintptr_t> read_ptr(uintptr_t addr);
std::string read_cstr(uintptr_t addr, size_t max = 256);
std::string read_wstr(uintptr_t addr, size_t max = 256);  // UTF-16 to UTF-8

// Cheat Engine style pointer chain: [[base]+o1]+o2. The last offset is added, not followed.
// With no offsets the result is base. steps gets every address visited.
std::optional<uintptr_t> chain(uintptr_t base, std::span<const int64_t> offsets, std::vector<uintptr_t>* steps = nullptr);

// A byte patch that remembers the original bytes so it can be undone.
class Patch
{
public:
    Patch() = default;
    Patch(uintptr_t addr, std::vector<uint8_t> bytes) : m_addr(addr), m_new(std::move(bytes)) {}
    bool apply();
    bool restore();
    bool applied() const { return m_applied; }
    uintptr_t address() const { return m_addr; }

private:
    uintptr_t m_addr = 0;
    std::vector<uint8_t> m_new, m_old;
    bool m_applied = false;
};

}
