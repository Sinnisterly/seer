#pragma once
#include <charconv>
#include <string>

namespace loathe::engines {
struct CollectionStep {
    std::string member;
    int index = -1;
    std::string selector;

    bool parse(const std::string& part) {
        index = -1;
        selector.clear();
        auto open = part.find_first_of("[]");
        member = part.substr(0, open);
        if (member.empty()) return false;
        if (open == std::string::npos) return true;
        if (part[open] != '[' || part.back() != ']' || open + 2 >= part.size()) return false;
        auto end = part.data() + part.size() - 1;
        auto begin = part.data() + open + 1;
        auto token = part.substr(open + 1, part.size() - open - 2);
        if (token.starts_with("key:") || token.starts_with("id:")) {
            auto value = token.substr(token.find(':') + 1);
            if (value.empty() || value.size() > 512 || value.find_first_not_of("-0123456789abcdefs") != std::string::npos) return false;
            selector = token;
            return true;
        }
        if (*begin < '0' || *begin > '9') return false;
        auto result = std::from_chars(begin, end, index);
        return result.ec == std::errc{} && result.ptr == end && index >= 0;
    }
};
}
