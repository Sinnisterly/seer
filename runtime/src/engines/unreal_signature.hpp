#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace loathe::engines::unreal_sdk {

struct FrameMember {
    std::string type, name;
    int32_t dimension;
    uint64_t flags;
};

// A readable reflection signature, not a native calling convention.
// Missing or contradictory metadata must not turn locals into arguments.
inline std::string signature(const std::string& name, const std::vector<FrameMember>& fields)
{
    constexpr uint64_t constant = 0x2, param = 0x80, out = 0x100, result = 0x400, reference = 0x8000000;
    std::string returns, args;
    for (const auto& field : fields) {
        auto flags = field.flags;
        if (!(flags & param)) {
            if (flags & (out | result | reference)) return {};
            continue;
        }
        if (field.type.empty() || field.name.empty() || field.dimension < 1) return {};
        if (flags & result) {
            if (!returns.empty() || field.dimension != 1) return {};
            returns = field.type;
            continue;
        }
        if (!args.empty()) args += ", ";
        if (flags & constant) args += "const ";
        if (flags & reference) args += "ref ";
        else if (flags & out) args += "out ";
        args += field.type + " " + field.name;
        if (field.dimension > 1) args += "[" + std::to_string(field.dimension) + "]";
    }
    if (returns.empty() && args.empty()) return {};
    return (returns.empty() ? "void" : returns) + " " + name + "(" + args + ")";
}

}
