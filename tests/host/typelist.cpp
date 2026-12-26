// The saved type lists: five versions, comparing any two, the search list and what the list
// says uses a class. Run with "time" to measure a search in a 60 MB list.
#include "self/self.hpp"
#include "self/writers.hpp"
#include "core/internal.hpp"
#include "server/api.hpp"
#include "loathe/features.hpp"
#include "loathe/paths.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <thread>

using namespace loathe;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

static int failed = 0;
static void check(bool ok, const char* what)
{
    if (!ok) std::printf("FAIL %s\n", what), ++failed;
}
static bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
static void rejects(const std::function<json()>& call, const char* message, const char* what)
{
    try {
        call();
        check(false, what);
    } catch (const std::exception& e) {
        check(has(e.what(), message), what);
    }
}

struct Fake : Engine
{
    std::vector<types::Type> list;
    json used;                       // what used_by answers
    std::atomic<bool> pause{ false };  // types() waits while this is set
    std::string id() const override { return "unity"; }
    std::string label() const override { return "Fake"; }
    std::string dump_folder() const override { return "il2cpp"; }
    json tree(const json&) override { return {}; }
    json inspect(const json&) override { return {}; }
    json set(const json&) override { return {}; }
    json invoke(const json&) override { return {}; }
    json classes(const json&) override { return { { "classes", json::array() } }; }
    json class_info(const json&) override { return { { "name", "Game.Item" } }; }
    json used_by(const json&) override { return used; }
    json search(const json&) override
    {
        return { { "results", { { { "group", "class" }, { "title", "live class" } }, { { "group", "object" }, { "title", "Bag (1)" } } } } };
    }
    json live;          // what live_types answers, null: it cannot tell
    int asked = 0;      // how often it was asked
    json live_types(const json&) override { return ++asked, live; }
    bool types(const types::Sink& sink) override
    {
        for (auto& t : list) {
            while (pause) std::this_thread::sleep_for(5ms);
            sink(t);
        }
        return true;
    }
};

static types::Type type(const std::string& ns, const std::string& name, const std::string& module = "Assembly-CSharp")
{
    types::Type t;
    t.module = module;
    t.ns = ns;
    t.name = name;
    return t;
}

static types::Type player(const std::string& health_type, int offset)
{
    auto t = type("Game", "Player");
    t.fields = { { health_type, "health", "private", offset }, { "List<Item>", "bag", "public", 0x40 },
                 { "ItemSlot", "slot", "public", 0x48 } };
    t.methods = { { "void", "Add", "public", { { "Item", "item" } } }, { "void", "Add", "public", { { "int", "count" } } },
                  { "Game.Item", "Best", "public" } };
    return t;
}

static std::vector<types::Type> sample_types()
{
    auto item = type("Game", "Item");
    item.fields = { { "int", "count", "public", 0x10 } };
    auto sword = type("Game", "Sword");
    sword.base = "Game.Item";
    auto slot = type("Game", "ItemSlot");
    slot.properties = { { "Item[]", "Held", "public", true } };
    auto engine = type("UnityEngine", "Health", "UnityEngine.CoreModule");
    engine.fields = { { "float", "health", "public", 0x10 } };
    auto kind = type("Game", "Kind");
    kind.kind = "enum";
    kind.values = { { "Health", 0 } };
    item.fields.push_back({ "string", "labels", "public", 0x50 });
    slot.fields.push_back({ "string", "m_label", "public", 0x50 });
    return { player("float", 0x10), item, sword, slot, engine, kind };
}

// Scrambled names: only what is inside tells these apart.
static std::vector<types::Type> shape_types()
{
    auto behaviour = type("UnityEngine", "MonoBehaviour", "UnityEngine.CoreModule");
    behaviour.fields = { { "float", "m_cache", "private", 0x10 } };
    auto actor = type("Game", "Qx");
    actor.base = "UnityEngine.MonoBehaviour";
    actor.fields = { { "System.Int32", "a", "private", 0x18 }, { "float", "b", "private", 0x1C }, { "System.Boolean", "c", "private", 0x20 },
                     { "float", "shared", "public", -1, 0, 1, 0, true } };
    actor.methods = { { "bool", "d", "public", { { "float", "x" } } }, { "void", "e", "public", { { "Dictionary<int, string>", "m" }, { "float&", "y" } } } };
    auto child = type("Game", "Zz");
    child.base = "Game.Qx";
    child.fields = { { "Single", "f", "private", 0x28 } };
    auto empty = type("Game", "Nothing");
    return { behaviour, actor, child, empty };
}

static std::vector<std::string> titles(const json& reply, const char* group = nullptr)
{
    std::vector<std::string> out;
    for (auto& r : reply["results"])
        if (!group || r.value("group", "") == group) out.push_back(r.value("title", ""));
    return out;
}
static bool listed(const std::vector<std::string>& list, const char* title) { return std::ranges::find(list, title) != list.end(); }

static json wait_built(Engine& e)
{
    for (int i = 0; i < 2000; i++) {
        json status = self::types_status(e);
        if (status["state"] != "building") return status;
        std::this_thread::sleep_for(5ms);
    }
    return { { "state", "still building" } };
}

// A list the size of a big game's: 50,000 types and 600,000 members.
static void time_search(Fake& fake)
{
    const fs::path file = self::current_list("il2cpp");
    fs::create_directories(file.parent_path());
    {
        std::ofstream out(file, std::ios::binary);
        out << "SEERTYPES 1\n" << json{ { "build", self::current_build().key }, { "label", "1.0" } }.dump() << '\n';
        for (int t = 0; t < 50000; t++) {
            const std::string name = std::format("InventoryController{}", t);
            out << std::format("@Assembly-CSharp|Game.Systems.{0}\tGame.Systems.{0}\t{0}\tGame.Systems\t\tclass\tUnityEngine.MonoBehaviour\n", name);
            for (int m = 0; m < 14; m += 2) {
                out << std::format("f\tcurrentAmountOfThing{}\tSystem.Collections.Generic.List<Game.Items.Item>\t0x{:X}\n", m, m * 8);
                if (t * 7 + m / 2 < 600000)
                    out << std::format("m\tRefreshTheDisplayedValue{}\tvoid (System.Int32, Game.Items.Item, System.Boolean)\t\n", m);
            }
        }
        out << "END 50000\n";
    }
    auto took = [](auto&& call) {
        const auto from = std::chrono::steady_clock::now();
        call();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    std::printf("list: %.1f MB, first check %.0f ms\n", fs::file_size(file) / 1e6, took([&] { self::types_status(fake); }));
    for (const char* query : { "health", "thing4", "in", "type:item", "InventoryController49999" }) {
        double worst = 0;
        for (int i = 0; i < 5; i++) worst = std::max(worst, took([&] { self::explorer_search(fake, { { "query", query } }); }));
        std::printf("search %-26s %.0f ms\n", query, worst);
    }
    fake.live = { { "types", { { { "module", "Assembly-CSharp" }, { "ns", "Game.Systems" }, { "name", "InventoryController7" }, { "count", 1 } } } } };
    const std::pair<const char*, const char*> shapes[] = {
        { "class list, both switches", R"({"classes": true, "live": true, "hide_empty": true, "game_only": false, "limit": 500})" },
        { "class list, empty hidden", R"({"classes": true, "hide_empty": true, "game_only": false, "limit": 500})" },
        { "base", R"({"base": "MonoBehaviour"})" }, { "name", R"({"name": "controller4999"})" },
        { "fields", R"({"fields": [{"type": "List<Game.Items.Item>", "min": 7}], "ordered": ["List<Game.Items.Item>", "List<Game.Items.Item>"]})" },
        { "function", R"({"returns": "void", "params": ["int", "*", "bool"]})" },
        { "all", R"({"base": "MonoBehaviour", "fields": [{"type": "float"}], "field_count": {"min": 1}, "returns": "bool"})" } };
    for (auto& [name, args] : shapes) {
        double worst = 0;
        for (int i = 0; i < 5; i++) worst = std::max(worst, took([&] { self::explorer_shape(fake, json::parse(args)); }));
        std::printf("shape %-27s %.0f ms\n", name, worst);
    }
    std::printf("used by: %.0f ms\n", took([&] { self::explorer_used_by(fake, { { "type", { { "full", "InventoryController1" } } } }); }));
}

int main(int argc, char**)
{
    const fs::path root = fs::temp_directory_path() / std::format("seer_typelist_{}", GetCurrentProcessId());
    const fs::path games = root / "games", dump = root / "dump";
    fs::remove_all(root);
    SetEnvironmentVariableW(L"SEER_GAMES_DIR", games.c_str());
    paths::init(GetModuleHandleW(nullptr), "");
    Fake fake;
    if (argc > 1) {
        time_search(fake);
        fs::remove_all(root);
        return 0;
    }
    const fs::path base = self::snapshot_base();
    const auto same_time = fs::file_time_type::clock::now();
    auto save = [&](const std::vector<types::Type>& list, const std::string& build) {
        self::Written out;
        auto writer = self::make_changes_writer({}, "il2cpp", "Fake", base, { build, "v" + build }, json::object());
        for (auto& t : list) writer->add(t);
        writer->finish(out);
        check(out.changes.empty() && out.files.empty(), "a list alone reports nothing");
        // As if every save landed in the same clock tick, which a fast machine can do.
        fs::last_write_time(fs::path(base) += L".il2cpp.types", same_time);
    };
    auto versions = [&] { return self::versions_list(fake)["versions"]; };
    auto labels = [&] {
        std::string out;
        for (auto& v : versions()) out += v.value("damaged", false) ? "? " : v.value("label", "") + " ";
        return out;
    };

    // ---- five versions ----
    check(versions().empty(), "nothing saved yet");
    for (int i = 1; i <= 6; i++) save({ player("float", 0x10 + i), type("Game", std::format("Added{}", i)) }, std::to_string(i));
    check(labels() == "v6 v5 v4 v3 v2 ", "the last five are kept, newest first");
    check(versions()[0]["id"] == "current" && versions()[4]["id"] == "old4" && versions()[0]["types"] == 2, "ids and counts");
    save({ player("float", 0x16), type("Game", "Added6") }, "6");
    check(labels() == "v6 v5 v4 v3 v2 ", "the same build again moves nothing");

    // ---- comparing any two ----
    self::Written report;
    {
        auto writer = self::make_changes_writer(dump, "il2cpp", "Fake", base, { "6", "v6" }, json::object());
        for (auto& t : { player("float", 0x16), type("Game", "Added6") }) writer->add(t);
        writer->finish(report);
    }
    check(report.changes.size() == 1 && report.changes[0].value("since", "") == "v5", "a dump still compares with the version before");

    const json health = json::parse(R"({"name": "Infinite health", "kind": "toggle",
        "target": {"engine": "unity", "ns": "Game", "class": "Player", "field": "health"}})");
    const std::string feature = detail::add_features({ health })[0];
    json compared = self::versions_compare(fake, { { "from", "old4" }, { "to", "current" } });
    check(compared["since"] == "v2" && compared["until"] == "v6" && compared["total"] == 3, "compare the oldest with the newest");
    check(compared["counts"] == json({ { "added", 1 }, { "removed", 1 }, { "moved", 1 }, { "changed", 0 } }), "counts");
    const std::string key = compared["key"];
    json page = self::versions_changes({ { "key", key } });
    check(page["total"] == 3 && page["items"][0]["what"] == "moved" && page["items"][0]["yours"] == "Infinite health", "yours first");
    page = self::versions_changes({ { "key", key }, { "offset", 1 }, { "limit", 1 } });
    check(page["total"] == 3 && page["items"].size() == 1 && !page["items"][0].contains("yours"), "paging");
    check(self::versions_changes({ { "key", key }, { "what", "added" } })["items"][0]["type"] == "Game.Added6", "filter by what");
    check(self::versions_changes({ { "key", key }, { "what", "yours" } })["total"] == 1, "only yours");
    check(self::versions_changes({ { "key", key }, { "query", "added2" } })["total"] == 1, "filter by name");
    check(self::versions_compare(fake, { { "from", "old" }, { "to", "old" } })["total"] == 0, "a version with itself");
    rejects([&] { return self::versions_changes({ { "key", key } }); }, "Compare", "an old comparison");

    rejects([&] { return self::versions_compare(fake, { { "from", "old9" }, { "to", "current" } }); }, "Pick two", "unknown version");
    rejects([&] { return self::versions_compare(fake, { { "from", 1 } }); }, "Pick two", "not a version");
    const std::string now = self::versions_compare(fake, { { "from", "old" }, { "to", "current" } })["key"];
    rejects([&] { return self::versions_changes({ { "key", now }, { "what", "gone" } }); }, "what must be", "bad what");
    rejects([&] { return self::versions_changes({ { "key", now }, { "offset", -1 } }); }, "whole number", "bad offset");
    rejects([&] { return self::versions_changes({ { "key", now }, { "query", 5 } }); }, "must be text", "bad query");

    // ---- a damaged list, a move that was cut short, forgetting ----
    std::ofstream(fs::path(base) += L".il2cpp.old2", std::ios::binary | std::ios::trunc) << "SEERTYPES 1\ngarbage";
    check(labels() == "v6 v5 ? v3 v2 " && versions()[2]["damaged"] == true, "a damaged list is listed");
    rejects([&] { return self::versions_compare(fake, { { "from", "old2" }, { "to", "current" } }); }, "damaged", "compare damaged");
    check(self::versions_compare(fake, { { "from", "old3" }, { "to", "current" } })["since"] == "v3", "the others still compare");
    save({ player("float", 0x17) }, "7");
    check(labels() == "v7 v6 v5 ? v3 ", "a damaged list moves down with the rest");
    fs::remove(fs::path(base) += L".il2cpp.old");  // as if a move had stopped half way
    save({ player("float", 0x18) }, "8");
    check(labels() == "v8 v7 v5 ? v3 ", "a free place is filled before any list is dropped");
    check(self::forget_game() && versions().empty(), "forget removes every version");

    // ---- making the list and searching it ----
    fake.list = sample_types();
    fake.pause = true;
    check(self::types_status(fake)["state"] == "none", "no list yet");
    check(self::types_build(fake, json::object())["state"] == "building", "building starts");
    check(self::types_build(fake, json::object())["state"] == "building", "a second call changes nothing");
    json found = self::explorer_search(fake, { { "query", "health" } });
    check(found["list"]["state"] == "building" && listed(titles(found), "live class"), "today's answer while building");
    {
        // The game hands over its next type only after the DLL has been told to stop.
        std::jthread game([&] {
            std::this_thread::sleep_for(100ms);
            fake.pause = false;
        });
        self::types_stop();
    }
    check(self::types_status(fake)["state"] == "none" && !fs::exists(fs::path(base) += L".il2cpp.part"), "a stopped build leaves nothing");
    {
        std::unique_lock dumping(self::type_mutex());
        self::types_build(fake, json::object());
        std::this_thread::sleep_for(150ms);
        const json status = self::types_status(fake);
        check(status["state"] == "building" && has(status.value("note", ""), "dump"), "waits for a dump");
    }
    json status = wait_built(fake);
    check(status["state"] == "ready" && status["count"] == 6, "the list is ready");

    found = self::explorer_search(fake, { { "query", "health" } });
    check(titles(found, "class") == std::vector<std::string>{ "Health" }, "types by name");
    check(titles(found, "member") == std::vector<std::string>{ "Kind.Health", "Player.health", "Health.health" }, "game code first, then shorter");
    check(titles(found, "object") == std::vector<std::string>{ "Bag (1)" } && !listed(titles(found), "live class"), "objects from the engine");
    check(found["list"]["state"] == "ready" && found["more"]["member"] == 0 && !found["partial"], "reply fields");
    const json row = found["results"][0];
    check(row["type"] == json({ { "module", "UnityEngine.CoreModule" }, { "ns", "UnityEngine" }, { "name", "Health" },
                                { "full", "UnityEngine.Health" } }) && !row.contains("id") && row["kind"] == "class", "a type row");
    found = self::explorer_search(fake, { { "query", "it" }, { "kinds", { "type" } } });
    check(titles(found) == std::vector<std::string>{ "Item", "ItemSlot" }, "starts with, shorter first");
    found = self::explorer_search(fake, { { "query", "lot" }, { "kinds", { "type", "value" } } });
    check(titles(found) == std::vector<std::string>{ "ItemSlot", "Player.slot" }, "ends with");
    found = self::explorer_search(fake, { { "query", "add" }, { "kinds", { "function" } } });
    check(titles(found) == std::vector<std::string>{ "Player.Add" }, "overloads once, functions only");
    found = self::explorer_search(fake, { { "query", "type: float" } });
    check(titles(found) == std::vector<std::string>{ "Player.health", "Health.health" }, "by value type");
    check(titles(self::explorer_search(fake, { { "query", "float" }, { "by", "type" } })).size() == 2, "by: type");
    check(titles(self::explorer_search(fake, { { "query", "type: Single" } })).size() == 2, "C#'s other name for float");
    check(titles(self::explorer_search(fake, { { "query", "label" }, { "kinds", { "value" } } })) == std::vector<std::string>{ "ItemSlot.m_label", "Item.labels" }, "m_ is not part of a name");

    rejects([&] { return self::explorer_search(fake, { { "query", "a" } }); }, "at least 2", "short query");
    rejects([&] { return self::explorer_search(fake, { { "query", 5 } }); }, "must be text", "query of a wrong kind");
    rejects([&] { return self::explorer_search(fake, { { "query", "ab" }, { "kinds", "type" } }); }, "kinds", "kinds not a list");
    rejects([&] { return self::explorer_search(fake, { { "query", "ab" }, { "kinds", { "all" } } }); }, "kinds", "unknown kind");
    rejects([&] { return self::types_build(fake, { { "refresh", "yes" } }); }, "refresh", "bad refresh");

    // ---- find by shape ----
    {
    fake.list = shape_types();
    self::types_build(fake, { { "refresh", true } });
    wait_built(fake);
    auto shape = [&](const char* args) { return self::explorer_shape(fake, json::parse(args)); };
    auto found = [&](const char* args) {
        std::string out;
        for (auto& title : titles(shape(args))) out += title + " ";
        return out;
    };
    json reply = shape(R"({"ordered": ["int", "float", "bool"]})");
    check(reply["total"] == 1 && reply["results"][0]["title"] == "Qx" && reply["list"]["state"] == "ready", "types next to each other");
    const json& row = reply["results"][0];
    check(row["base"] == "UnityEngine.MonoBehaviour" && row["fields"] == 3 && row["methods"] == 2 && row["type"]["full"] == "Game.Qx" &&
              row["sample"] == json({ "System.Int32 a", "float b", "System.Boolean c" }),
          "a shape row");
    check(found(R"({"ordered": ["int", "bool"]})").empty(), "not next to each other");
    check(shape(R"({"name": "Qx", "fields": [{"type": "float"}]})")["results"][0]["sample"] == json({ "float b" }), "a row shows the fields that were asked for");
    check(found(R"({"base": "MonoBehaviour"})") == "Qx Zz ", "built on, through the whole chain");
    check(found(R"({"base": "UnityEngine.MonoBehaviour", "name": "z"})") == "Zz ", "built on a full name, and a name");
    check(found(R"({"base": "Behaviour"})").empty(), "part of a base name is not a base");
    check(found(R"({"fields": [{"type": "Single"}]})") == "Qx Zz ", "float is Single, and engine types are left out");
    check(found(R"({"fields": [{"type": "float"}], "game_only": false})") == "Qx Zz MonoBehaviour ", "engine types come last");
    check(found(R"({"fields": [{"type": "float", "min": 2}]})").empty(), "a static field does not count");
    check(found(R"({"fields": [{"type": "int", "max": 0}, {"type": "float"}]})") == "Zz ", "none of one type");
    check(found(R"({"field_count": {"min": 3, "max": 3}})") == "Qx ", "how many fields");
    check(found(R"({"method_count": {"max": 0}, "module": "csharp"})") == "Zz Nothing ", "how many functions, in a file");
    check(found(R"({"returns": "Boolean", "params": ["float"]})") == "Qx ", "one function gives back and takes");
    check(found(R"({"returns": "void", "params": ["*", "float"]})") == "Qx ", "any type, and a by-reference one");
    check(found(R"({"returns": "bool", "params": ["*", "float"]})").empty(), "both from the same function");
    check(shape(R"({"name": "z", "limit": 1})")["total"] == 1 && shape(R"({"module": "Assembly", "limit": 1})")["partial"] == true, "a limit");
    rejects([&] { return shape("{}"); }, "at least one", "no condition");
    rejects([&] { return shape(R"({"game_only": false, "field_count": {}})"); }, "at least one", "an empty count is no condition");
    rejects([&] { return shape(R"({"fields": [{"min": 1}]})"); }, "needs a type", "a field with no type");
    rejects([&] { return shape(R"({"ordered": "int"})"); }, "list", "not a list");
    rejects([&] { return shape(R"({"field_count": {"min": -1}})"); }, "whole number", "a negative count");
    rejects([&] { return shape(R"({"name": 4})"); }, "must be text", "a name that is not text");

    // ---- hiding empty classes, and only those in use ----
    check(found(R"({"name": "noth"})") == "Nothing " && found(R"({"name": "noth", "hide_empty": true})").empty(), "an empty class is hidden");
    check(found(R"({"classes": true, "hide_empty": true, "game_only": false})") == "Qx Zz MonoBehaviour ", "the class list needs no condition");
    rejects([&] { return shape(R"({"hide_empty": true})"); }, "at least one", "hiding is no condition");
    rejects([&] { return shape(R"({"live": "yes"})"); }, "true or false", "live that is not a switch");
    Fake unsure;  // of the same game, but it cannot tell
    reply = self::explorer_shape(unsure, { { "live", true } });
    check(reply["total"] == 3 && has(reply.value("live_note", ""), "cannot tell") && !reply["results"][0].contains("live"),
          "a game that cannot tell keeps every class");
    fake.live = { { "types", { { { "module", "Assembly-CSharp.dll" }, { "ns", "Game" }, { "name", "Qx" }, { "count", 3 } },
                               { { "ns", "Game" }, { "name", "Nothing" }, { "count", 1 } } } },
                  { "partial", false }, { "note", "" } };
    reply = shape(R"({"live": true})");
    check(reply["total"] == 2 && reply["live_note"] == "" && reply["results"][0]["title"] == "Qx" && reply["results"][0]["live"] == 3,
          "only classes with an object, each for its own class");
    check(found(R"({"live": true, "hide_empty": true})") == "Qx " && fake.asked == 1, "both switches, asking the game once in 2 seconds");
    fake.list = sample_types();
    self::types_build(fake, { { "refresh", true } });
    wait_built(fake);
    }

    // ---- used by ----
    fake.used = nullptr;
    json uses = self::explorer_used_by(fake, { { "id", "t:Item" } });
    auto named = [&](const char* how) {
        std::vector<std::string> out;
        for (auto& r : uses["rows"])
            if (r["how"] == how) out.push_back(r["title"]);
        return out;
    };
    check(uses["ready"] == true && uses["code"] == false && !uses.value("note", "").empty(), "no code to read");
    check(named("child") == std::vector<std::string>{ "Sword" }, "classes built on it");
    check(named("typeof") == std::vector<std::string>{ "Player.bag", "Player.Add", "Player.Best", "ItemSlot.Held" },
          "whole words only, so ItemSlot is not Item");
    uses = self::explorer_used_by(fake, { { "type", { { "full", "Game.Player" } } }, { "member", "health" } });
    check(uses["yours"] == json({ "Infinite health" }) && uses["rows"].empty() && !uses.value("note", "").empty(), "yours, for a member");
    fake.used = { { "ready", true }, { "rows", { { { "how", "writes" }, { "title", "Shop.Buy" } } } }, { "more", 0 } };
    uses = self::explorer_used_by(fake, { { "id", "t:Item" }, { "type", { { "name", "Item" } } } });
    check(uses["code"] == true && uses["rows"].size() == 6 && uses["rows"][0]["how"] == "writes", "code and list together");
    fake.used = { { "ready", false }, { "done", 1 }, { "total", 9 } };
    check(self::explorer_used_by(fake, { { "id", "t:Item" } }) == fake.used, "still reading");
    // A type named by its full name alone, as the Inspector sends it: the game's own comes first.
    auto twin = type("Game", "Item", "UnityEngine.CoreModule");
    twin.kind = "interface";
    fake.list.insert(fake.list.begin(), twin);
    self::types_build(fake, { { "refresh", true } });
    check(wait_built(fake)["count"] == 7, "made again");
    fake.used = nullptr;
    uses = self::explorer_used_by(fake, { { "type", { { "full", "Game.Item" } } } });
    check(named("child") == std::vector<std::string>{ "Sword" } && named("typeof").size() == 4, "child and typeof by full name");
    check(!has(uses.value("note", ""), "interface"), "game code over the engine's type of the same name");
    check(self::explorer_used_by(fake, { { "type", { { "full", "Game.Player" } } } })["yours"] == json({ "Infinite health" }),
          "yours by full name");
    fake.used = { { "ready", false }, { "done", 1 }, { "total", 9 } };

    rejects([&] { return self::explorer_used_by(fake, json::object()); }, "Pick a class", "nothing picked");
    rejects([&] { return self::explorer_used_by(fake, { { "id", "x" }, { "member", 3 } }); }, "must be text", "bad member");

    // ---- an exported menu keeps no list ----
    features::remove(feature);
    detail::mod().pack = json::object();
    check(self::types_build(fake, { { "refresh", true } })["state"] == "none" && self::versions_list(fake)["versions"].empty(),
          "nothing in an exported menu");
    detail::mod().pack = nullptr;

    // ---- a row from the list names its type ----
    engines::start();
    auto ask = [](json type) {
        return api::handle({ { "op", "explorer.class" }, { "args", { { "engine", "native" }, { "type", std::move(type) } } } })
            .value("error", "");
    };
    check(ask({ { "full", "Game.Wallet" } }) == "The game has not loaded Game.Wallet right now.", "a type the game does not have");
    check(ask({ { "full", 5 } }) == "type needs a name" && ask("Wallet") == "type must be an object", "a bad type");
    engines::stop();

    fs::remove_all(root);
    if (!failed) std::printf("typelist: all checks passed\n");
    return failed ? 1 : 0;
}
