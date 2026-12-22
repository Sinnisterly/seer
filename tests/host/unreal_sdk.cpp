#include "engines/unreal_sparse.hpp"
#include "engines/collection_path.hpp"
#include "engines/unreal_sdk.hpp"
#include "engines/common.hpp"

#include <map>
#include <utility>

// The two runtime calls write_typed needs, against this test's own memory.
namespace loathe {
bool mem::write(uintptr_t addr, const void* data, size_t n) { std::memcpy(reinterpret_cast<void*>(addr), data, n); return true; }
std::string util::lower(std::string_view s) { std::string out(s); for (auto& c : out) c = (char)std::tolower((unsigned char)c); return out; }
}

int main()
{
    int64_t whole = 0;
    uint64_t wide = 0;
    if (!loathe::engines::write_typed((uintptr_t)&whole, "int64", loathe::json(int64_t{ 76561198000000001 })) || whole != 76561198000000001) return 40;
    if (!loathe::engines::write_typed((uintptr_t)&wide, "uint64", loathe::json(UINT64_MAX)) || wide != UINT64_MAX) return 41;
    if (!loathe::engines::write_typed((uintptr_t)&wide, "uint64", loathe::json("18446744073709551615")) || wide != UINT64_MAX) return 42;
    loathe::engines::CollectionStep step;
    if (!step.parse("Players[12]") || step.member != "Players" || step.index != 12) return 30;
    if (!step.parse("Stats") || step.index != -1) return 31;
    for (const auto* bad : {"", "[2]", "a[-1]", "a[]", "a[2]x", "a[2][3]", "a[99999999999]", "a]"})
        if (step.parse(bad)) return 32;
    if (!step.parse("Party[id:25]") || step.selector != "id:25" || step.index != -1) return 33;
    if (!step.parse("Players[key:s2e]") || step.selector != "key:s2e") return 34;
    if (!step.parse("Players[2]") || !step.selector.empty()) return 35;
    if (step.parse("Map[key:]") || step.parse("Set[id:2].Hp") || step.parse("Set[id:2][3]")) return 36;
    // Every node once, parents first, however deep the tree is or wherever it loops.
    std::vector<uintptr_t> order;
    auto kids = [](uintptr_t n) -> std::vector<uintptr_t> {
        if (n == 1) return {2, 3, 1};
        if (n == 2) return {4, 0, 3};
        if (n >= 100 && n < 200000) return {n + 1, 1};
        if (n == 3) return {100};
        return {};
    };
    loathe::engines::walk_tree(uintptr_t(1), kids, [&](uintptr_t n) { order.push_back(n); });
    if (order.size() != 4 + 199901 || order[1] != 2 || order[2] != 4 || order[3] != 3 || order.back() != 200000) return 46;
    using loathe::engines::SparseHeader;
    using loathe::engines::sparse_integer;
    SparseHeader header{4096, 3, 4, {5, 0, 0, 0}, 0, 3, 128, 1, 1};
    int32_t data[] = {7, 91, -1, 0, 42, 100, -1, 0, -12, 0, -1, 1};
    int reads = 0;
    bool mutate = false;
    auto read = [&](uintptr_t at, void* dest, size_t size) {
        if (at == 64 && size == sizeof(header)) std::memcpy(dest, &header, size);
        else if (at == 4096 && size <= sizeof(data)) {
            std::memcpy(dest, data, size);
            if (mutate && ++reads == 1) ++data[1];
        } else return false;
        return true;
    };
    if (sparse_integer(64, true, 7, read) != 91 || sparse_integer(64, true, -12, read) != 0 ||
        sparse_integer(64, true, 42, read)) return 37;
    mutate = true;
    if (sparse_integer(64, true, 7, read)) return 38;
    mutate = false;
    header.mask[0] = 7;
    if (sparse_integer(64, true, 7, read)) return 39;
    header.mask[0] = 5;
    data[1] = -1; data[6] = 11; data[7] = -1;
    if (sparse_integer(64, false, 11, read) != 1 || sparse_integer(64, false, 9, read) != 0) return 40;
    header.external = 1;
    if (sparse_integer(64, false, 11, read)) return 41;
    // A table is only as long as its readable blocks, however large it claims to be.
    using loathe::engines::readable_items;
    auto block = [](int64_t i) -> uintptr_t { return i < 3 ? uintptr_t(0x10000 * (i + 1)) : 0; };
    auto two = [](uintptr_t at, size_t) { return at <= 0x20000; };
    auto all = [](uintptr_t, size_t) { return true; };
    if (readable_items(10, 4, 8, block, all) != 10) return 42;
    if (readable_items(INT32_MAX, 4, 8, block, all) != 12) return 43;
    if (readable_items(10, 4, 8, block, two) != 8) return 44;
    if (readable_items(0, 4, 8, block, all) != 0 || readable_items(10, 0, 8, block, all) != 0) return 45;
    using namespace loathe::engines::unreal_sdk;
    using Node = std::pair<uintptr_t, std::string>;
    std::map<std::pair<uintptr_t, unsigned>, Node> edges{
        {{1, 0}, {2, "NameProperty"}}, {{1, 1}, {3, "ArrayProperty"}},
        {{3, 0}, {4, "SetProperty"}}, {{4, 0}, {5, "IntProperty"}}
    };
    auto child = [&](uintptr_t p, unsigned i) { return edges[{p, i}]; };
    auto leaf = [](uintptr_t, const std::string& s) -> std::string { return s == "NameProperty" ? "FName" : "int"; };
    auto resolve_map = [&] { return resolve(1, "MapProperty", child, leaf); };
    if (resolve_map() != "TMap<FName, TArray<TSet<int>>>") return 1;
    edges[{4, 0}] = {1, "MapProperty"};
    if (resolve_map() != "TMap<FName, TArray<TSet<Unresolved>>>") return 2;
    edges.erase({1, 1});
    if (resolve_map() != "TMap<FName, Unresolved>") return 3;
    edges[{1, 1}] = edges.at({1, 0});
    if (resolve_map() != "TMap<FName, FName>") return 4;
    auto chain = [](uintptr_t p, unsigned) -> Node { return {p + 1, "ArrayProperty"}; };
    auto deep = resolve(1, "ArrayProperty", chain, leaf);
    if (deep.find("Unresolved") == std::string::npos || deep.size() > 200) return 5;
    std::unordered_set<std::string> names;
    if (unique(names, identifier("A/B")) != "A_B" || unique(names, identifier("A-B")) != "A_B_2") return 6;
    return 0;
}
