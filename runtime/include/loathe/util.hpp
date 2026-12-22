#pragma once
// Small string and number helpers used all over the runtime.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace loathe::util {

std::string narrow(std::wstring_view w);  // UTF-16 to UTF-8
std::wstring widen(std::string_view s);   // UTF-8 to UTF-16
std::string lower(std::string_view s);
bool iequals(std::string_view a, std::string_view b);
std::vector<std::string> split(std::string_view s, char sep);
std::string trim(std::string_view s);
// At most max bytes, cut between UTF-8 characters.
std::string cut(std::string_view s, size_t max);

// "0x1A2B", "1A2B" (hex) or "123" with a leading '#' for decimal. Returns nothing on bad input.
std::optional<uint64_t> parse_hex(std::string_view s);
std::string hex(uint64_t v, int min_digits = 0);  // "0x1A2B"
std::string hex_bytes(const void* data, size_t n);  // "48 8B 05"

std::string now_stamp();  // 2026-12-19_14-03-22, safe for file names
std::string now_iso();    // 2026-12-19T14:03:22

// Levenshtein distance, used to find renamed fields and classes.
size_t edit_distance(std::string_view a, std::string_view b);

}
