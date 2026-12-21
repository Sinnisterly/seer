#include "engines/collection_path.hpp"
#include "engines/unreal_sdk.hpp"

#include <map>
#include <utility>

int main()
{
    loathe::engines::CollectionStep step;
    if (!step.parse("Players[12]") || step.member != "Players" || step.index != 12) return 30;
    if (!step.parse("Stats") || step.index != -1) return 31;
    for (const auto* bad : {"", "[2]", "a[-1]", "a[]", "a[2]x", "a[2][3]", "a[99999999999]", "a]"})
        if (step.parse(bad)) return 32;
    if (!step.parse("Party[id:25]") || step.selector != "id:25" || step.index != -1) return 33;
    if (!step.parse("Players[key:s2e]") || step.selector != "key:s2e") return 34;
    if (!step.parse("Players[2]") || !step.selector.empty()) return 35;
    if (step.parse("Map[key:]") || step.parse("Set[id:2].Hp") || step.parse("Set[id:2][3]")) return 36;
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
