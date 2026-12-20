#pragma once
#include <cstdint>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string_view>

namespace loathe::metadata {

struct Layout {
    uint32_t version;
    size_t stride;
    size_t sections;
};

inline uint32_t word(std::string_view bytes, size_t at)
{
    if (at > bytes.size() || bytes.size() - at < sizeof(uint32_t))
        throw std::runtime_error(std::format("Truncated metadata word at byte {}.", at));
    uint32_t n;
    std::memcpy(&n, bytes.data() + at, sizeof n);
    return n;
}

// Plain metadata only. The first section starts immediately after the table.
// Never reinterpret a malformed section as evidence of encryption.
inline Layout validate(std::string_view bytes)
{
    if (bytes.size() < 12) throw std::runtime_error("Metadata header is truncated (fewer than 12 bytes).");
    if (word(bytes, 0) != 0xFAB11BAFu) throw std::runtime_error("Unrecognized metadata signature.");
    const auto version = word(bytes, 4);
    if (version < 16 || version > 40)
        throw std::runtime_error(std::format("Unsupported metadata version {}. Expected versions 16 through 40.", version));
    const size_t header = word(bytes, 8);
    if (header < 64 || header > 1024 || header > bytes.size() || header % 4)
        throw std::runtime_error(std::format("Version {} declares a {}-byte header in a {}-byte file. Check the header size.", version, header, bytes.size()));

    auto check = [&](size_t stride) -> Layout {
        if ((header - 8) % stride)
            throw std::runtime_error(std::format("{} bytes do not form whole {}-byte section records.", header - 8, stride));
        size_t populated = 0;
        uint64_t previousEnd = header;
        for (size_t pos = 8; pos < header; pos += stride) {
            const uint64_t start = word(bytes, pos), size = word(bytes, pos + 4);
            const size_t index = (pos - 8) / stride;
            if (!size) {
                if (stride == 12 && word(bytes, pos + 8))
                    throw std::runtime_error(std::format("Section {} has entries but no data.", index));
                continue;
            }
            if (start < header || start + size > bytes.size())
                throw std::runtime_error(std::format("Section {} spans bytes [{}, {}) outside the data range [{}, {}).",
                                                     index, start, start + size, header, bytes.size()));
            if (stride == 12 && start < previousEnd)
                throw std::runtime_error(std::format("Section {} overlaps a preceding section.", index));
            previousEnd = start + size;
            ++populated;
        }
        if (!populated) throw std::runtime_error("Metadata contains no populated sections.");
        return {version, stride, (header - 8) / stride};
    };
    // Prefer the observed layout, but accept a structurally valid alternate
    // when the file version and table shape disagree.
    const size_t preferred = version >= 39 ? 12 : 8;
    try { return check(preferred); }
    catch (const std::runtime_error& first) {
        const size_t alternate = 20 - preferred;
        try { return check(alternate); }
        catch (const std::runtime_error& second) {
            throw std::runtime_error(std::format("Metadata v{}. {}-byte layout failed. {} {}-byte layout failed. {}",
                                                  version, preferred, first.what(), alternate, second.what()));
        }
    }
}
}
