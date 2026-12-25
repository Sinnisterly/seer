#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string>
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

// The file as plain metadata: as it is, with the magic number put back, or with a repeating
// 4-byte XOR undone. "" when none of these gives a header that checks out. how says what was done.
inline std::string restore(std::string data, std::string& how)
{
    constexpr uint32_t magic = 0xFAB11BAFu;
    if (word(data, 0) == magic) {
        const auto layout = validate(data);
        how = std::format("Validated metadata v{} from disk. {} sections, {} bytes per record ({}). Copied {} bytes unchanged.",
                          layout.version, layout.sections, layout.stride, layout.stride == 12 ? "offset, size, count" : "offset, size", data.size());
        return data;
    }
    auto good = [](const std::string& d) {
        try {
            validate(d);
            return true;
        } catch (const std::runtime_error&) {
            return false;
        }
    };
    std::string out = data;
    std::memcpy(out.data(), &magic, 4);
    if (good(out)) {
        how = "Only the first 4 bytes (the magic number) were changed. They were put back, nothing else was touched.";
        return out;
    }
    uint8_t key[4];
    for (int i = 0; i < 4; i++) key[i] = static_cast<uint8_t>(data[i] ^ reinterpret_cast<const char*>(&magic)[i]);
    out = data;
    for (size_t i = 0; i < out.size(); i++) out[i] ^= key[i % 4];
    // The header checks out either way when only it was XORed. Plain metadata is full of zero bytes, XORed data is not.
    const size_t whole = data.size() >= 12 ? word(out, 8) : 0;
    auto zeros = [&](const std::string& d) {
        return whole < d.size() ? std::count(d.begin() + whole, d.begin() + (std::min)(d.size(), whole + 0x100000), '\0') : 0;
    };
    if (good(out) && zeros(out) >= zeros(data)) {
        how = std::format("The whole file was XORed with the 4-byte key {:02X} {:02X} {:02X} {:02X}. It was undone and the header checks out.", key[0], key[1], key[2], key[3]);
        return out;
    }
    const size_t header = data.size() >= 12 ? word(out, 8) : 0;
    if (header < 64 || header > 1024 || header > data.size()) return "";
    out = data;
    for (size_t i = 0; i < header; i++) out[i] ^= key[i % 4];
    if (!good(out)) return "";
    how = std::format("Only the header was XORed with the key {:02X} {:02X} {:02X} {:02X}. It was undone.", key[0], key[1], key[2], key[3]);
    return out;
}

// Calls f with every string literal of plain metadata, versions 24 to 39. The first section
// holds the records, the second the bytes. A record is {length, start}, or in newer files
// only a start, with one extra record that marks the end.
template <class F> void string_literals(std::string_view bytes, F&& f)
{
    const auto layout = validate(bytes);
    if (layout.version < 24 || layout.version > 39)
        throw std::runtime_error(std::format("Metadata version {} is not supported. Versions 24 to 39 are.", layout.version));
    const size_t at = word(bytes, 8), size = word(bytes, 12);
    const size_t data_at = word(bytes, 8 + layout.stride), data_size = word(bytes, 12 + layout.stride);
    if (!size) return;
    size_t record = 8, count = size / 8;
    if (layout.stride == 12) {
        count = word(bytes, 16);
        record = count && size % count == 0 ? size / count : 0;
    } else if (layout.version > 31 || size % 8)
        record = 0;
    if (record != 4 && record != 8) throw std::runtime_error("The string literal records have a shape Seer does not know.");
    if (record == 4) count--;
    // validate() keeps both sections inside the file.
    for (size_t i = 0; i < count; i++) {
        const size_t p = at + i * record;
        const size_t start = word(bytes, record == 8 ? p + 4 : p);
        const size_t end = record == 8 ? start + word(bytes, p) : word(bytes, p + 4);
        if (end < start || end > data_size) throw std::runtime_error(std::format("String literal {} points outside its data.", i));
        f(bytes.substr(data_at + start, end - start));
    }
}
}
