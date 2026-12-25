// The shared dump formats (dump.cs, methods.csv) and the comparison with the last game version,
// fed with hand-made types.
#include "self/il2cpp_writers.hpp"
#include "self/self.hpp"
#include "self/writers.hpp"
#include "loathe/files.hpp"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <format>

using namespace loathe;
namespace fs = std::filesystem;

static int failed = 0;
static void check(bool ok, const char* what)
{
    if (!ok) std::printf("FAIL %s\n", what), ++failed;
}
static bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

struct Fake : Engine
{
    std::string folder = "il2cpp";
    std::vector<types::Type> list;
    std::string id() const override { return "unity"; }
    std::string label() const override { return "Fake"; }
    std::string dump_folder() const override { return folder; }
    json tree(const json&) override { return {}; }
    json inspect(const json&) override { return {}; }
    json set(const json&) override { return {}; }
    json invoke(const json&) override { return {}; }
    json classes(const json&) override { return {}; }
    json class_info(const json&) override { return {}; }
    bool types(const types::Sink& sink) override
    {
        for (auto& t : list) sink(t);
        return true;
    }
};

static types::Type player()
{
    types::Type t;
    t.module = "Assembly-CSharp";
    t.ns = "Game";
    t.name = "Player";
    t.native = "GameAssembly.dll";
    t.base = "Game.Actor";
    t.interfaces = { "Game.IHurt" };
    t.extra = { { "access", "public" }, { "modifiers", "sealed" }, { "static_events", { "Spawned" } } };
    t.notes = { "one method could not be read" };
    t.fields = { { "int", "health", "private", 0x10 }, { "float", "speed", "public", 0x14 } };
    types::Field max{ "int", "Max", "public" };
    max.is_const = true;
    max.value = "100";
    t.fields.push_back(max);
    types::Field id{ "string", "id", "public", 0x18 };
    id.extra = { { "readonly", true } };
    t.fields.push_back(id);
    t.properties = { { "int", "Health", "public", true, true } };
    t.events = { { "System.Action", "Died" }, { "System.Action", "Spawned" } };
    types::Method ctor;
    ctor.ret = "void";
    ctor.name = ".ctor";
    ctor.access = "public";
    ctor.constructor = true;
    ctor.rva = 0x1000;
    types::Method hurt;
    hurt.ret = "void";
    hurt.name = "Hurt";
    hurt.access = "public";
    hurt.is_virtual = true;
    hurt.params = { { "int", "amount" }, { "out bool", "dead" } };
    t.methods = { ctor, hurt };
    return t;
}

static types::Type color()
{
    types::Type t;
    t.kind = "enum";
    t.module = "Assembly-CSharp";
    t.name = "Color";
    t.underlying = "byte";
    t.extra = { { "access", "internal" } };
    t.values = { { "Red", 1 }, { "Blue", 2 } };
    return t;
}

int main()
{
    const fs::path root = fs::temp_directory_path() / std::format("seer_writers_{}", GetCurrentProcessId());
    fs::remove_all(root);
    const fs::path dump = root / "dump", games = root / "games";
    fs::create_directories(games);
    SetEnvironmentVariableW(L"SEER_GAMES_DIR", games.wstring().c_str());
    auto read = [&](const fs::path& p) { return files::read(p).value_or(""); };

    // A compiler-made method can have an input with no name, which C# sends as null.
    const types::Type unnamed = types::from_json(json::parse(R"({"name":"A","namespace":null,"methods":[{"name":".ctor","params":[{"name":null,"type":"int"}]}]})"));
    check(unnamed.methods.size() == 1 && unnamed.methods[0].params.at(0).type == "int" && unnamed.methods[0].params[0].name.empty(), "a null name reads as empty");

    check(self::c_name("_leave") == "_leave_" && self::c_name("__int32") == "__int32_" && self::c_name("leave") == "leave" && self::c_name("int") == "_int" && self::c_name("a.b<c>") == "a_b_c_", "C names avoid the compiler's own words");

    // dump.cs and methods.csv
    Fake engine;
    engine.list = { player(), color() };
    self::Written out;
    check(self::write_types(engine, dump, { "code" }, out), "types written");
    const std::string cs = read(dump / "il2cpp/dump.cs");
    for (const char* part : { "// Assembly: Assembly-CSharp\n", "// Namespace: Game\n", "public sealed class Player : Game.Actor, Game.IHurt\n",
                              "    // one method could not be read\n", "    private int health; // 0x10\n", "    public const int Max = 100;\n",
                              "    public readonly string id; // 0x18\n", "    public int Health { get; set; }\n", "    event System.Action Died;\n",
                              "    static event System.Action Spawned;\n", "    // RVA: 0x1000\n    public void .ctor() { }\n",
                              "    // RVA: none\n    public virtual void Hurt(int amount, out bool dead) { }\n", "internal enum Color : byte\n",
                              "    Blue = 2,\n" })
        check(has(cs, part), part);
    const std::string csv = read(dump / "il2cpp/methods.csv");
    check(csv.starts_with("assembly,namespace,class,method,rva,return,params,static\n"), "csv columns");
    check(has(csv, "\"Assembly-CSharp\",\"Game\",\"Player\",\"Hurt\",\"\",\"void\",\"int amount, out bool dead\",0\n"), "csv row");
    check(has(csv, "\".ctor\",\"0x1000\""), "csv rva");

    engine.folder = "unreal";
    out = {};
    self::write_types(engine, dump, { "code" }, out);
    check(!fs::exists(dump / "unreal/dump.cs") && !fs::exists(dump / "unreal/methods.csv"), "no dump.cs for Unreal");
    engine.folder = "mono";
    out = {};
    self::write_types(engine, dump, { "code" }, out);
    check(fs::exists(dump / "mono/dump.cs") && !fs::exists(dump / "mono/methods.csv"), "methods.csv is for il2cpp only");
    out = {};
    fs::remove(dump / "mono/dump.cs");
    self::write_types(engine, dump, { "ida" }, out);
    check(!fs::exists(dump / "mono/dump.cs"), "only what was asked");

    // What changed since the last version
    const fs::path base = games / "t_game";
    const json saved = { { "features", json::array({ { { "name", "Infinite health" },
                                                       { "target", { { "engine", "unity" }, { "ns", "Game" }, { "class", "Player" }, { "field", "health" } } } } }) },
                         { "bindings", { { "unity", { { "Wallet.Gold", { { "class", "Wallet" }, { "property", "Gold" } } } } } } } };
    auto compare = [&](const std::vector<types::Type>& list, const std::string& build, const std::string& label) {
        self::Written w;
        auto writer = self::make_changes_writer(dump, "il2cpp", "Fake", base, { build, label }, saved);
        for (auto& t : list) writer->add(t);
        writer->finish(w);
        check(w.changes.size() == 1, "one change result");
        return w.changes.empty() ? json::object() : w.changes[0];
    };

    types::Type wallet;
    wallet.name = "Wallet";
    wallet.properties = { { "int", "Gold", "public", true, false } };
    const std::vector<types::Type> v1 = { player(), color(), wallet };
    json r = compare(v1, "b1", "1.0");
    check(r.value("state", "") == "first", "first dump");
    check(fs::exists(dump / "il2cpp/changes.txt"), "first dump changes.txt");
    r = compare(v1, "b1", "1.0");
    check(r.value("state", "") == "first", "the same build again has nothing older");

    types::Type p2 = player();
    p2.fields[0].offset = 0x20;         // health moved
    p2.fields[1].type = "double";       // speed changed type
    p2.methods[1].params.pop_back();    // Hurt changed signature
    p2.fields.push_back({ "int", "armor", "public", 0x30 });
    p2.methods[0].rva = 0x9999;         // code moves every build and is not a change
    types::Type added;
    added.name = "Shop";
    const std::vector<types::Type> v2 = { p2, color(), added };  // Wallet removed
    r = compare(v2, "b2", "1.1");
    check(r.value("state", "") == "changed" && r.value("since", "") == "1.0", "changed since 1.0");
    check(r["counts"] == json({ { "added", 2 }, { "removed", 1 }, { "moved", 1 }, { "changed", 2 } }), "counts");
    const json items = r.value("items", json::array());
    check(items.size() == 6, "six items");
    check(items.size() > 1 && items[0].contains("yours") && items[1].contains("yours"), "yours come first");
    bool health = false, gold = false;
    for (auto& i : items) {
        health |= i.value("yours", "") == "Infinite health" && i.value("what", "") == "moved" && i.value("from", "") == "0x10" && i.value("to", "") == "0x20";
        gold |= i.value("yours", "") == "Wallet.Gold" && i.value("what", "") == "removed" && i.value("type", "") == "Wallet";
    }
    check(health, "a moved field a feature uses");
    check(gold, "a removed class a binding uses");
    const std::string text = read(dump / "il2cpp/changes.txt");
    check(has(text, "since version 1.0") && has(text, "Infinite health") && has(text, "Game.Player.health moved from 0x10 to 0x20"), "changes.txt");

    r = compare(v2, "b2", "1.1");
    check(r.value("state", "") == "changed" && r.value("since", "") == "1.0" && r["counts"]["moved"] == 1, "a second dump keeps the older build");
    r = compare(v2, "b3", "1.2");
    check(r.value("state", "") == "same" && r.value("since", "") == "1.1", "nothing changed");

    for (auto& e : fs::directory_iterator(games)) std::ofstream(e.path(), std::ios::binary | std::ios::trunc) << "SEERTYPES 1\ngarbage";
    r = compare(v2, "b4", "1.3");
    check(r.value("state", "") == "damaged" && has(r.value("note", ""), "damaged"), "damaged snapshot");
    r = compare(v2, "b5", "1.4");
    check(r.value("state", "") == "same" && r.value("since", "") == "1.3", "works again after a damaged one");

    // An engine that reports nothing must not replace what was saved.
    r = compare({}, "b6", "1.5");
    r = compare(v2, "b7", "1.6");
    check(r.value("since", "") == "1.4", "an empty type list is not saved");

    std::ofstream(games / "t_game2.il2cpp.types") << "another game";
    const fs::path mine = self::snapshot_base();
    std::ofstream(fs::path(mine) += L".il2cpp.types") << "x";
    std::ofstream(fs::path(mine) += L".json") << "{}";
    check(self::forget_game(), "forget");
    check(!fs::exists(fs::path(mine) += L".il2cpp.types") && !fs::exists(fs::path(mine) += L".json"), "forget deletes the snapshots");
    check(fs::exists(games / "t_game2.il2cpp.types"), "forget leaves other games alone");

    fs::remove_all(root);
    if (!failed) std::printf("writers: all checks passed\n");
    return failed ? 1 : 0;
}
