#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace loathe::engines::unreal_sdk {

inline std::string identifier(const std::string& raw)
{
    std::string s;
    for (unsigned char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            s += static_cast<char>(c);
        else if (!s.empty() && s.back() != '_') s += '_';
    }
    if (!s.empty() && s.back() == '_') s.pop_back();
    return s.empty() ? "Unknown" : s;
}

inline std::string unique(std::unordered_set<std::string>& names, std::string base)
{
    std::string s = base;
    for (int n = 2; !names.insert(s).second; ++n) s = base + "_" + std::to_string(n);
    return s;
}

// The graph is provided by the engine. Keep cycle detection local to this
// traversal so the same descriptor can occur in both arms of a map.
template<class Child, class Leaf>
std::string resolve(uintptr_t address, const std::string& kind, Child child, Leaf leaf)
{
    std::vector<uintptr_t> path;
    unsigned budget = 128;
    auto visit = [&](auto&& self, uintptr_t p, const std::string& type) -> std::string {
        if (!p || !budget || path.size() >= 16 || std::find(path.begin(), path.end(), p) != path.end())
            return "Unresolved";
        --budget;
        if (type != "ArrayProperty" && type != "MapProperty" && type != "SetProperty" && type != "OptionalProperty")
            return leaf(p, type);
        path.push_back(p);
        auto argument = [&](unsigned i) {
            auto [q, t] = child(p, i);
            return self(self, q, t);
        };
        auto result = "T" + type.substr(0, type.size() - 8) + "<" + argument(0);
        if (type == "MapProperty") result += ", " + argument(1);
        path.pop_back();
        return result + ">";
    };
    return visit(visit, address, kind);
}

inline const char* preamble = R"SDK(#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace seer_sdk {
struct Unresolved {};
template<class T> struct TArray { using element = T; };
template<class T> struct TSet { using element = T; };
template<class T> struct TOptional { using element = T; };
template<class K, class V> struct TMap { using key = K; using value = V; };
template<class T> struct ObjectRef { using target = T; };
template<class T> struct ClassRef { using target = T; };
template<class T> struct LazyRef { using target = T; };
template<class T> struct WeakRef { using target = T; };
template<class T> struct SoftRef { using target = T; };
template<class T> struct InterfaceRef { using target = T; };
struct FDelegate {}; struct FMulticastDelegate {};
struct FString {}; struct FName {}; struct FText {}; struct FBool {};
template<class T, std::size_t Offset, std::size_t Size, std::size_t Count, unsigned Mask, unsigned Byte = 0>
struct Field {
    using type = T;
    static constexpr std::size_t offset = Offset, element_size = Size, count = Count;
    static constexpr unsigned mask = Mask, byte_offset = Byte;
    template<class Record>
    static auto bytes(const Record& record, std::size_t index = 0) -> const std::byte* {
        static_assert(Offset + Size * Count <= sizeof(record.storage));
        return index < Count ? record.storage + Offset + index * Size : nullptr;
    }
    template<class Record>
    static bool read(const Record& record, T& value, std::size_t index = 0) {
        static_assert((std::is_arithmetic_v<T> || std::is_enum_v<T>) && sizeof(T) == Size, "Use bytes for non-scalar or packed fields");
        const auto* data = bytes(record, index);
        if (!data) return false;
        std::memcpy(&value, data, Size);
        return true;
    }
};
)SDK";
}
