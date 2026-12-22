#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace loathe::engines {
// UE4 x64 default sparse allocator, restricted to its inline allocation mask.
// Reject unknown shapes, external masks and inconsistent free lists.
struct SparseHeader {
    uint64_t data;
    int32_t count, capacity;
    std::array<uint32_t, 4> mask;
    uint64_t external;
    int32_t bits, max_bits, first_free, free_count;

    bool valid() const {
        if (count < 0 || count > 128 || capacity < count || capacity > 1000000 ||
            bits != count || max_bits != 128 || external || free_count < 0 || free_count > count ||
            (count && !data) || (!free_count && first_free != -1) ||
            (free_count && (first_free < 0 || first_free >= count || used(first_free)))) return false;
        int occupied = 0;
        for (int i = 0; i < count; ++i) occupied += used(i);
        return occupied == count - free_count;
    }

    bool used(int i) const {
        return i >= 0 && i < 128 && (mask[i / 32] & (uint32_t(1) << (i % 32)));
    }

    bool operator==(const SparseHeader&) const = default;
};
static_assert(sizeof(SparseHeader) == 56);

// How many of a table's count entries are really there: blocks are checked in
// order and counting stops at the first unreadable one, so a bad count is harmless.
template<class Block, class Readable>
int32_t readable_items(int32_t count, int32_t per_block, size_t item_size, Block block, Readable readable)
{
    if (per_block <= 0) return 0;
    for (int64_t done = 0; done < count; done += per_block) {
        const uintptr_t at = block(done / per_block);
        const int64_t n = count - done < per_block ? count - done : per_block;
        if (!at || !readable(at, size_t(n) * item_size)) return int32_t(done);
    }
    return count;
}

// Int32 keys and values only. A set entry ends with two hash indices.
// Copy the data twice and compare before returning any scalar.
template<class Read>
std::optional<int32_t> sparse_integer(uintptr_t at, bool map, int32_t key, Read read)
{
    SparseHeader before{}, after{};
    if (!read(at, &before, sizeof(before)) || !before.valid()) return {};
    const size_t stride = map ? 4 : 3;
    std::vector<int32_t> first(size_t(before.count) * stride), second(first.size());
    const size_t bytes = first.size() * sizeof(int32_t);
    if (before.data > UINTPTR_MAX - bytes ||
        (bytes && (!read(uintptr_t(before.data), first.data(), bytes) ||
                   !read(uintptr_t(before.data), second.data(), bytes) || first != second)) ||
        !read(at, &after, sizeof(after)) || before != after) return {};
    std::optional<int32_t> found;
    for (int i = 0; i < before.count; ++i) {
        if (!before.used(i)) continue;
        auto slot = first.data() + size_t(i) * stride;
        auto next = slot[stride - 2];
        if (next != -1 && (next < 0 || next >= before.count || next == i || !before.used(next))) return {};
        if (slot[0] != key) continue;
        if (found) return {};
        found = map ? slot[1] : 1;
    }
    if (!map && !found) return 0;
    return found;
}
}
