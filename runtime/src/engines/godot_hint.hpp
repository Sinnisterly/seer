#pragma once
#include <charconv>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace loathe {

// GDScript's enum hint, "Calm,Angry:7": a name without a number follows the one before.
// Empty when it can not be read or holds more than a dropdown's 64 names.
inline std::vector<std::pair<std::string, long long>> enum_hint(std::string_view hint)
{
    std::vector<std::pair<std::string, long long>> out;
    long long next = 0;
    while (!hint.empty()) {
        const auto comma = hint.find(',');
        auto part = hint.substr(0, comma);
        hint.remove_prefix(comma == hint.npos ? hint.size() : comma + 1);
        if (const auto colon = part.find(':'); colon != part.npos) {
            const auto number = part.substr(colon + 1);
            const auto read = std::from_chars(number.data(), number.data() + number.size(), next);
            if (read.ec != std::errc{} || read.ptr != number.data() + number.size()) return {};
            part = part.substr(0, colon);
        }
        if (part.empty() || out.size() == 64) return {};
        out.emplace_back(part, next++);
    }
    return out;
}

}
