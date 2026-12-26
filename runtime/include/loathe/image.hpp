#pragma once
// Read-only analysis of a loaded PE image: sections, functions, string references,
// callers, callees and RTTI. Used by the target resolver and the repair engine.
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "scan.hpp"

namespace loathe {

struct Insn
{
    uintptr_t addr = 0;
    uint8_t len = 0;
    std::string text;                      // "mov rax, [rip+0x1234]"
    std::optional<uintptr_t> mem_target;   // RIP relative or absolute memory operand
    std::optional<uintptr_t> branch;       // call or jmp target
    bool is_call = false, is_jmp = false, is_ret = false;
    int disp_at = -1;                      // byte offset of a 32 bit displacement
    int imm_at = -1;                       // byte offset of an immediate
    int imm_size = 0;
};

class Image
{
public:
    static std::shared_ptr<Image> open(const scan::Module& m);

    const scan::Module& module() const { return m_mod; }
    uintptr_t base() const { return m_mod.base; }
    uint32_t rva(uintptr_t addr) const { return static_cast<uint32_t>(addr - m_mod.base); }
    uintptr_t at(uint32_t rva) const { return m_mod.base + rva; }
    bool contains(uintptr_t a) const { return a >= m_mod.base && a < m_mod.base + m_mod.size; }

    const std::vector<scan::Range>& code() const { return m_code; }
    const std::vector<scan::Range>& data() const { return m_data; }
    bool in_code(uintptr_t a) const;
    std::string section_of(uintptr_t a) const;

    std::optional<Insn> decode(uintptr_t a) const;
    std::vector<Insn> decode_range(uintptr_t a, uintptr_t b, size_t max = 4096) const;
    // Where the direct calls and jumps in a range go. Much faster than decode_range, for reading a whole game.
    struct Branch { uintptr_t target; bool is_call; };
    std::vector<Branch> branches(uintptr_t a, uintptr_t b) const;

    std::optional<uintptr_t> func_of(uintptr_t a) const;     // start of the function holding a
    std::optional<uintptr_t> func_end(uintptr_t start) const;

    std::vector<uintptr_t> find_string(const std::string& s, bool wide_too = true) const;
    std::vector<uintptr_t> code_refs(uintptr_t target, size_t limit = 64) const;  // instructions that point at target
    // The same for many targets in one pass over the code.
    std::map<uintptr_t, std::vector<uintptr_t>> code_refs(std::vector<uintptr_t> targets, size_t limit) const;
    std::vector<uintptr_t> callers(uintptr_t func, size_t limit = 64) const;     // functions that call func
    std::vector<uintptr_t> callees(uintptr_t func, int depth = 1) const;
    std::vector<uintptr_t> vtables(const std::string& cls) const;  // MSVC and GCC/Clang RTTI
    std::string rtti_name(uintptr_t object) const;                 // class name of a live object, or ""

private:
    struct Section { std::string name; uintptr_t a, b; uint32_t flags; };
    scan::Module m_mod;
    std::vector<Section> m_sections;
    std::vector<scan::Range> m_code, m_data;
    const void* m_pdata = nullptr;  // RUNTIME_FUNCTION table on x64
    size_t m_pdata_count = 0;
};

}
