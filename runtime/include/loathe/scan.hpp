#pragma once
// IDA style byte patterns ("48 8B 05 ? ? ? ?") and module lookups.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace loathe::scan {

struct Pattern
{
    std::vector<int16_t> bytes;  // -1 is a wildcard

    // Accepts "48 8B ?? ?", "48 8b 05 * *" and "488B05". Nothing on bad input.
    static std::optional<Pattern> parse(std::string_view text);
    std::string str() const;
    size_t size() const { return bytes.size(); }
    size_t fixed() const;  // how many bytes are not wildcards
};

struct Range
{
    uintptr_t begin = 0, end = 0;
};

struct Module
{
    std::string name;
    std::wstring path;
    uintptr_t base = 0;
    size_t size = 0;
};

std::optional<Module> module(std::string_view name = {});  // empty name is the game exe
std::vector<Module> modules();

// Finds pattern hits inside the ranges. Unreadable memory is skipped.
std::vector<uintptr_t> find(const Pattern& p, const std::vector<Range>& ranges, size_t limit = 64);
std::vector<uintptr_t> find(const Pattern& p, const Module& m, size_t limit = 64);

// Turns a RIP relative operand into an absolute address.
// insn is the instruction start, disp_at the byte offset of the 32 bit displacement,
// len the instruction length.
uintptr_t rip(uintptr_t insn, int disp_at, int len);

}
