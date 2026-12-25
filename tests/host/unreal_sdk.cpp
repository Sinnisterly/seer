#include "engines/unreal_sparse.hpp"
#include "engines/collection_path.hpp"
#include "engines/common.hpp"
#include "self/unreal_writers.hpp"
#include "unreal_types.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;
using loathe::json;

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static std::string slurp(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

static loathe::self::Written write(const fs::path& dir, const std::vector<loathe::types::Type>& types, const json& facts,
                                   const loathe::self::Formats& formats = { "sdk", "offsets", "ida", "usmap" })
{
    loathe::self::Written out;
    auto writer = loathe::self::unreal_writer(dir, facts, formats);
    for (const auto& t : types) writer->add(t);
    writer->finish(out);
    return out;
}

// Enough of a .usmap reader to check that what was written reads back.
static int check_usmap(const std::string& data)
{
    size_t at = 0;
    auto take = [&](auto v) { if (at + sizeof(v) > data.size()) throw std::runtime_error("short usmap"); std::memcpy(&v, data.data() + at, sizeof(v)); at += sizeof(v); return v; };
    CHECK(take(uint16_t()) == 0x30C4 && take(uint8_t()) == 4 && take(int32_t()) == 0 && take(uint8_t()) == 0);
    const auto packed = take(uint32_t()), size = take(uint32_t());
    CHECK(packed == size && size == data.size() - at);
    std::vector<std::string> names(take(uint32_t()));
    for (auto& n : names) {
        const auto length = take(uint16_t());
        n = data.substr(at, length);
        at += length;
    }
    auto name = [&]() -> std::string { const auto i = take(int32_t()); return i < 0 ? std::string() : names.at(i); };
    std::map<std::string, std::map<uint64_t, std::string>> enums;
    for (uint32_t i = take(uint32_t()); i; --i) {
        auto& values = enums[name()];
        for (auto n = take(uint16_t()); n; --n) {
            const auto v = take(uint64_t());
            values[v] = name();
        }
    }
    std::function<std::string()> type = [&]() -> std::string {
        const int id = take(uint8_t());
        if (id == 26) { auto inner = type(); return "enum " + name() + " " + inner; }
        if (id == 9) return "struct " + name();
        if (id == 8 || id == 25) return "of " + type();
        if (id == 24) { auto key = type(); return "map " + key + " " + type(); }
        return std::to_string(id);
    };
    std::map<std::string, std::map<std::string, std::string>> structs;
    std::map<std::string, std::string> supers;
    std::map<std::string, int> counts;
    for (uint32_t i = take(uint32_t()); i; --i) {
        const auto self = name();
        supers[self] = name();
        counts[self] = take(uint16_t());
        for (auto n = take(uint16_t()); n; --n) {
            const auto index = take(uint16_t());
            const auto dim = take(uint8_t());
            const auto property = name();
            structs[self][property] = std::to_string(index) + ":" + std::to_string(dim) + " " + type();
        }
    }
    CHECK(at == data.size());
    CHECK(enums.at("EBig").at(uint64_t(-1)) == "Low" && enums.at("EState").at(1) == "Running");
    CHECK(supers.at("Pawn") == "Actor" && supers.at("Actor") == "Object" && supers.at("Object").empty());
    // Schema order is declaration order, and a fixed array takes one slot per element.
    const auto& actor = structs.at("Actor");
    CHECK(actor.at("Position") == "0:1 struct Vector");
    CHECK(actor.at("Children") == "12:1 of 4");
    CHECK(actor.at("Slots").find(":4 2") != std::string::npos);
    CHECK(actor.at("Scores").find("map 5 2") != std::string::npos);
    CHECK(actor.at("State").find("enum EState 0") != std::string::npos);
    CHECK(!actor.contains("Mystery") && counts.at("Actor") > static_cast<int>(actor.size()));
    return 0;
}

static int check_writers(const fs::path& root)
{
    std::error_code ec;
    fs::remove_all(root, ec);
    for (int bits : { 64, 32 }) {
        const auto game = fake::make(bits / 8);
        const fs::path dir = root / std::to_string(bits), unreal = dir / "unreal";
        const auto out = write(dir, game.types, game.facts);
        for (const auto& note : out.notes) CHECK(!note.get<std::string>().starts_with("Problem"));
        for (const char* f : { "sdk/SDK.hpp", "sdk/Basic.hpp", "sdk/Facts.hpp", "sdk/Types.hpp", "sdk/Pkg_Engine.hpp", "sdk/Pkg_Engine_functions.hpp",
                               "example.cpp", "offsets.json", "offsets.hpp", "functions.csv", "script.json", "names.idc", "names.py", "mappings.usmap" })
            CHECK(fs::exists(unreal / f));
        // Packages that need each other share a header.
        CHECK(fs::exists(unreal / "sdk/Pkg_PackA.hpp") != fs::exists(unreal / "sdk/Pkg_PackB.hpp"));
        const auto engine = slurp(unreal / "sdk/Pkg_Engine.hpp");
        for (const char* text : { "not generated, the type of What (Unresolved) is not verified", "Unverified: not generated, its parameters could not be verified",
                                  "Outside: reaches past the end of the type", "Alias: overlaps another field", "this would make the type contain itself", "Mystery: type not verified" })
            if (engine.find(text) == std::string::npos) return std::printf("missing: %s\n", text), 1;

        const auto offsets = json::parse(slurp(unreal / "offsets.json"));
        CHECK(offsets.at("GObjects") == 0x100 && offsets.at("ProcessEvent").at("index") == 3);
        CHECK(offsets.at("classes").at("AActor").at("fields").at("Health") == game.at.at("Health"));
        CHECK(offsets.at("classes").at("AActor").at("fields").at("bSecondByte").at("offset") == game.at.at("bits") + 1);
        const auto header = slurp(unreal / "offsets.hpp");
        CHECK(header.find("namespace AActor {") != std::string::npos && header.find("constexpr std::uintptr_t GWorld = 0x800;") != std::string::npos);
        CHECK(slurp(unreal / "functions.csv").find("\"AActor\",\"Reset\",\"Native Public\",\"Fake-Game.exe+0x2000\"") != std::string::npos);
        const auto script = json::parse(slurp(unreal / "script.json"));
        CHECK(script.at("Addresses").empty() && script.at("ScriptMethod").at(0).at("Address") == 0x999);
        CHECK(script.at("ScriptMethod").size() == 4 && script.at("ScriptMethod").at(1).at("Name") == "AActor$$K2_GetActorLocation");
        CHECK(slurp(unreal / "names.idc").find("seer(base + 0x3000, \"UMath$$Add\");") != std::string::npos);
        CHECK(check_usmap(slurp(unreal / "mappings.usmap")) == 0);

        std::ofstream expected(dir / "expected.hpp");
        expected << "#pragma once\n#include <cstddef>\nnamespace at {\n";
        for (const auto& [name, v] : game.at)
            if (name.find_first_of("(.") == std::string::npos)
                expected << "constexpr std::size_t " << (name == "class" || name == "FVector" ? name + "_" : name) << " = " << v << ";\n";
        expected << "}\n";
    }

    // The example only uses members the SDK declares.
    auto odd = fake::make(8);
    for (auto& t : odd.types)
        if (t.name == "AController") t.fields[0].offset = odd.at.at("Position");
    write(root / "odd", odd.types, odd.facts, { "sdk" });
    CHECK(slurp(root / "odd/unreal/example.cpp").find("->Pawn") == std::string::npos);

    // Missing facts turn things off instead of being guessed.
    auto game = fake::make(8);
    game.facts.erase("GWorld");
    game.facts["layout"].erase("FNamePool.Blocks");
    game.facts["layout"]["layout"] = "ue3";
    write(root / "missing", game.types, game.facts);
    const auto facts = slurp(root / "missing/unreal/sdk/Facts.hpp");
    CHECK(facts.find("GNames = -1;") != std::string::npos && facts.find("GWorld = -1;") != std::string::npos);
    CHECK(facts.find("Not found: FNamePool.Blocks") != std::string::npos);
    CHECK(slurp(root / "missing/unreal/sdk/Types.hpp").find("GetWorld") == std::string::npos);
    CHECK(!fs::exists(root / "missing/unreal/mappings.usmap"));
    write(root / "one", game.types, game.facts, { "offsets" });
    CHECK(fs::exists(root / "one/unreal/offsets.json") && !fs::exists(root / "one/unreal/sdk") && !fs::exists(root / "one/unreal/script.json"));

    // A large game: 50,000 types in one long chain of packages and bases.
    std::vector<loathe::types::Type> many{ game.types[0] };
    const int64_t object = many[0].size;
    for (int i = 0; i < 50000; ++i) {
        const auto n = std::to_string(i);
        auto t = fake::type("class", "Pack" + std::to_string(i / 100), "UThing" + n, "Thing" + n,
                            i % 20 ? "UThing" + std::to_string(i - 1) : "UObject", object + (i % 20 + 1) * 8, 8);
        for (int k = 0; k < 1; ++k) t.fields.push_back(fake::field("Value", "float", object + (i % 20) * 8, 4, fake::prop("FloatProperty", 4)));
        t.methods.push_back(fake::method("Get", "float", 4, { fake::param("ReturnValue", "float", 0, 4, fake::prop("FloatProperty", 4), false, true) }));
        many.push_back(std::move(t));
    }
    const auto begin = std::chrono::steady_clock::now();
    write(root / "big", many, game.facts);
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    std::printf("50,000 types: %.1f s\n", seconds);
    CHECK(seconds < 90);
    fs::remove_all(root / "big", ec);
    return 0;
}

int main(int argc, char** argv)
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
    return check_writers(argc > 1 ? argv[1] : "unreal_sdk_out");
}
