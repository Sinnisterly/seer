// Sharing menus without a game: share, check, open, undo, and packs that are wrong on purpose.
#include "core/internal.hpp"
#include "self/look.hpp"
#include "self/self.hpp"
#include "server/sha1.hpp"
#include <loathe/features.hpp>
#include <loathe/files.hpp>
#include <loathe/game.hpp>
#include <loathe/menu.hpp>
#include <loathe/paths.hpp>
#include <loathe/targets.hpp>
#include <loathe/util.hpp>

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <string>

using loathe::json;
namespace features = loathe::features;
namespace menu = loathe::menu;
namespace self = loathe::self;
namespace paths = loathe::paths;
namespace targets = loathe::targets;
namespace detail = loathe::detail;
namespace util = loathe::util;
namespace files = loathe::files;

namespace {
int g_failed = 0;
void check(bool ok, const std::string& what)
{
    if (!ok) printf("FAILED: %s\n", what.c_str()), fflush(stdout), g_failed = 1;
}

int32_t g_int[8];
unsigned char g_code[16] = { 1, 2, 3, 4 };

std::string rva(const void* p) { return util::hex((uintptr_t)p - (uintptr_t)GetModuleHandleW(nullptr)); }
json at(const void* p) { return { { "type", "module" }, { "module", paths::exe_name() }, { "rva", rva(p) } }; }
json raw(const void* p) { return { { "type", "address" }, { "address", util::hex((uintptr_t)p) } }; }
json named(const char* n) { return { { "type", "target" }, { "name", n } }; }
json feature(const char* name, const char* kind, json target, json more = json::object())
{
    json f = { { "name", name }, { "kind", kind }, { "target", target }, { "value_type", "int32" } };
    f.update(more);
    return f;
}

const char* kFiles[] = { "mod_features.json", "mod_menu.json", "mod_offsets.json" };
std::string read(const char* name) { return files::read(paths::file(name)).value_or("<missing>"); }
std::string disk() { return read(kFiles[0]) + "\n---\n" + read(kFiles[1]) + "\n---\n" + read(kFiles[2]); }

void start_over(const json& offsets = nullptr)
{
    std::error_code ec;
    for (const char* n : kFiles)
        for (const char* more : { "", ".bak", ".tmp" }) std::filesystem::remove_all(paths::file(std::string(n) + more), ec);
    std::filesystem::remove_all(paths::data_dir() / "mod_menu_files", ec);
    if (!offsets.is_null()) files::write_atomic(paths::file("mod_offsets.json"), offsets.dump(2));
    targets::load();
    targets::resolve_all();
    features::load();
    self::menu_set(json::object(), false);
}

json def_of(const std::string& name)
{
    for (auto& f : features::list_json())
        if (f["name"] == name) return f;
    return nullptr;
}
json tab(const char* name, json items) { return { { "name", name }, { "items", items } }; }
json row(const json& id) { return { { "type", "feature" }, { "id", id } }; }

std::string error_of(const std::function<void()>& run)
{
    try {
        run();
    } catch (const nlohmann::json::exception& e) {
        check(false, std::string("a raw JSON error reached the user: ") + e.what());
        return e.what();
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}
json open(const json& pack, const char* mode, json more = json::object())
{
    json a = { { "pack", pack }, { "mode", mode }, { "look", true }, { "files", json::object() }, { "added", json::array() } };
    a.update(more);
    return self::share_open(a);
}

// A menu with one of each interesting thing, and the offsets for it.
json make_pack()
{
    start_over({ { "rvas", { { "gold", { { "rva", rva(&g_int[1]) } } }, { "unused", { { "rva", rva(&g_int[2]) } } } } },
                 { "targets", json::array({ { { "name", "hp" }, { "anchors", json::array({ { { "kind", "target" }, { "name", "base" } } }) } },
                                            { { "name", "base" }, { "anchors", json::array({ { { "kind", "rva" }, { "rva", rva(&g_int[3]) } } }) } } }) } });
    features::add(feature("Gold", "freeze", named("gold"), { { "value", 5 }, { "hotkey", "F5" }, { "group", "Money" } }));
    features::add(feature("Health", "freeze", named("hp"), { { "value", 9 } }));
    features::add(feature("Skip", "patch", at(g_code), { { "bytes", "90 90" }, { "hotkey", "F6" } }));
    features::add(feature("Hidden", "freeze", at(&g_int[4]), { { "value", 1 } }));
    features::set_enabled("gold", true);
    json layout = menu::layout();
    layout["title"] = "Cool menu";
    layout["hotkey"] = "Home";
    layout["accent"] = "#112233";
    layout["tabs"] = json::array({ tab("Main", json::array({ row("gold"), row("health"), row("skip") })) });
    self::menu_set(layout, false);
    return self::share_get({ { "by", "Sam" }, { "note", "Have fun" } })["pack"];
}

void round_trip(const json& pack)
{
    check(pack["format"] == 1 && pack["kind"] == "menu" && pack["game"]["id"] == "share-test" && !pack.contains("files"), "pack shape: " + pack.dump().substr(0, 300));
    check(pack["features"].size() == 3, "only the features on pages: " + pack["features"].dump());
    for (auto& f : pack["features"]) check(!f.contains("enabled") && !f.contains("available") && !f.contains("reason"), "state was shared");
    check(pack["offsets"]["rvas"].size() == 1 && pack["offsets"]["rvas"].contains("gold"), "rvas: " + pack["offsets"].dump());
    check(pack["offsets"]["targets"].size() == 2, "a target and the one it refers to: " + pack["offsets"].dump());
    check(pack["menu"]["by"] == "Sam" && pack["menu"]["note"] == "Have fun" && !pack["menu"].contains("enabled") && !pack["menu"].contains("renderer"), "menu: " + pack["menu"].dump());
    check(menu::layout()["by"] == "Sam", "by was not stored");

    // A dashboard that does not know by, note and from keeps them.
    json l = menu::layout();
    l.erase("by");
    l.erase("note");
    self::menu_set(l, false);
    check(menu::layout().value("by", "") == "Sam" && menu::layout().value("note", "") == "Have fun", "menu.set dropped by or note");

    start_over();
    const std::string before = disk();
    const json seen = self::share_check({ { "pack", pack } });
    check(disk() == before && features::list_json().empty(), "checking changed something");
    check(seen["title"] == "Cool menu" && seen["by"] == "Sam" && seen["sameGame"] == true && seen["sameBuild"] == true, "check: " + seen.dump());
    check(seen["pages"] == json::array({ "Main" }) && seen["room"] == true && seen["hasLook"] == true && seen["features"].size() == 3, "check: " + seen.dump());
    check(seen["features"][2]["code"] == true && seen["features"][0]["code"] == false && seen["features"][0]["have"] == false, "check: " + seen.dump());

    const unsigned char code = g_code[0];
    const json res = open(pack, "replace");
    check(res["ids"].size() == 3 && res["reused"] == 0 && res["skipped"].empty() && res["clearedHotkeys"].empty() && res["renamedOffsets"] == 0, "open: " + res.dump());
    for (auto& f : features::list_json()) check(f["enabled"] == false && f["available"] == true, "not off or not working: " + f.dump());
    check(g_code[0] == code, "opening applied a patch");
    check(menu::layout()["title"] == "Cool menu" && menu::layout()["accent"] == "#112233" && menu::layout()["tabs"][0]["items"].size() == 3, "layout: " + menu::layout().dump());
    check(menu::layout()["from"] == json::array({ { { "title", "Cool menu" }, { "by", "Sam" } } }), "from: " + menu::layout().dump());
    check(targets::address("gold") == (uintptr_t)&g_int[1] && targets::address("hp") == (uintptr_t)&g_int[3], "offsets did not resolve");
    check(read("mod_offsets.json").find("\"gold\"") != std::string::npos, "offsets were not saved");

    const json again = open(pack, "add");
    check(again["ids"].empty() && again["reused"] == 3 && again["renamedOffsets"] == 0, "the same features were doubled: " + again.dump());
    check(menu::layout()["tabs"].size() == 2 && menu::layout()["tabs"][1]["name"] == "Main 2", "page name: " + menu::layout().dump());
}

void clashes(json pack)
{
    pack["menu"]["tabs"].push_back(tab("All", json::array({ { { "type", "all-features" } } })));
    start_over({ { "rvas", { { "gold", { { "rva", rva(&g_int[6]) } } } } } });
    features::add(feature("Mine", "freeze", named("gold"), { { "value", 1 }, { "hotkey", "F5" } }));
    json l = menu::layout();
    l["hotkey"] = "F6";
    l["tabs"] = json::array({ tab("Main", json::array({ row("mine") })) });
    l["from"] = json::array({ { { "title", "Old" }, { "by", "Kim" } } });
    self::menu_set(l, false);

    const json seen = self::share_check({ { "pack", pack } });
    check(seen["features"][0]["hotkeyTaken"] == true && seen["features"][2]["hotkeyTaken"] == true, "taken keys: " + seen.dump());

    const json res = open(pack, "add", { { "look", false } });
    check(res["clearedHotkeys"].size() == 2 && res["renamedOffsets"] == 1, "clashes: " + res.dump());
    check(def_of("Gold")["hotkey"] == "" && def_of("Gold")["target"]["name"] == "gold-2" && def_of("Mine")["hotkey"] == "F5", "defs: " + features::list_json().dump());
    check(targets::address("gold") == (uintptr_t)&g_int[6] && targets::address("gold-2") == (uintptr_t)&g_int[1], "my offset changed");
    const json now = menu::layout();
    check(now["accent"] == "" && now["hotkey"] == "F6" && now["from"].size() == 2, "layout: " + now.dump());
    check(now["tabs"].size() == 3 && now["tabs"][1]["name"] == "Main 2", "pages: " + now.dump());
    int listed = 0;
    for (auto& it : now["tabs"][2]["items"]) {
        check(it["type"] != "all-features" && it.value("id", "") != "mine", "all features pulled mine in: " + now.dump());
        listed += it["type"] == "feature";
    }
    check(listed == 3, "expanded list: " + now.dump());

    // The same pack again reuses the renamed offset instead of making gold-3.
    check(open(pack, "replace")["ids"].empty() && read("mod_offsets.json").find("gold-3") == std::string::npos, "a third copy of an offset");
}

void looks_and_other_games(json pack)
{
    start_over();
    pack["game"] = { { "id", "another" }, { "display", "Another" }, { "exes", json::array({ "another.exe" }) } };
    const json seen = self::share_check({ { "pack", pack } });
    check(seen["sameGame"] == false && seen["sameBuild"] == false && seen["game"]["display"] == "Another", "check: " + seen.dump());
    const std::string before = disk();
    check(!error_of([&] { open(pack, "add"); }).empty() && !error_of([&] { open(pack, "replace"); }).empty() && disk() == before, "another game's features opened");
    open(pack, "look");
    check(features::list_json().empty() && menu::layout()["accent"] == "#112233" && menu::layout()["title"] == "Mod menu" && menu::layout()["tabs"][0]["name"] == "Self-found",
          "look only: " + menu::layout().dump());
}

// The pack at the end of an exported DLL.
json pack_of(const std::string& dll)
{
    uint64_t len = 0;
    if (dll.size() > 16) memcpy(&len, dll.data() + dll.size() - 16, 8);
    return json::parse(dll.substr(dll.size() - 16 - (size_t)len, (size_t)len), nullptr, false);
}

// A raw address means something only in the run it was found in.
void raw_addresses(json pack)
{
    start_over();
    auto heap = std::make_unique<int32_t>(7);
    features::add(feature("Mine", "freeze", raw(&g_int[5]), { { "value", 1 } }));
    features::add(feature("Heap", "freeze", raw(heap.get()), { { "value", 1 } }));
    json l = menu::layout();
    l["tabs"] = json::array({ tab("Main", json::array({ row("mine"), row("heap") })) });
    self::menu_set(l, false);
    std::vector<std::string> left;
    detail::portable_features(&left);
    check(left == std::vector<std::string>{ "Heap" }, "left out");
    std::string why;
    for (const json& p : { self::share_get(json::object())["pack"], pack_of(detail::build_export(why)) }) {
        check(p.is_object() && p["features"].size() == 1 && p["features"][0]["target"]["type"] == "module" && p["features"][0]["target"]["rva"] == rva(&g_int[5]), "raw address shared: " + p.dump());
        check(p["menu"]["tabs"][0]["items"].size() == 1, "a row without its feature: " + p.dump());
    }

    pack["features"][0]["target"] = raw(&g_int[1]);
    check(self::share_check({ { "pack", pack } })["features"][0]["problem"].get<std::string>().find("address") != std::string::npos, "raw address accepted");
    start_over();
    check(open(pack, "replace")["skipped"].size() == 1 && features::list_json().size() == 2, "raw address opened");
}

// Unreal's and Godot's engine-wide entries only come along for the same version of the game.
void engine_entries(json pack)
{
    pack["features"].push_back(feature("Ammo", "freeze", { { "engine", "unreal" }, { "class", "Gun" }, { "field", "Ammo" } }));
    pack["offsets"]["unreal"] = { { "SeerTest", { { "rva", "0x10" } } } };
    for (const bool same : { true, false }) {
        start_over();
        if (!same) pack["game"]["build"] = "another";
        open(pack, "replace");
        check(targets::section("unreal").contains("SeerTest") == same, same ? "engine entry missing" : "engine entry of another version added");
    }
    self::share_undo();
}

void pictures(json pack)
{
    start_over();
    const std::string png = "iVBORw0KGgoAAAAAAAAAAA==";  // the magic bytes and padding
    self::file_add("a 2.png", png, 0, 1);
    pack["menu"]["look"]["logo"] = "a.png";
    pack["menu"]["look"]["background"] = { { "kind", "image" }, { "image", "gone.png" } };
    pack["menu"]["tabs"][0]["icon"] = "file:a.png";
    const json res = open(pack, "replace", { { "files", { { "a.png", "a 2.png" }, { "gone.png", "..\\..\\x.png" } } }, { "added", json::array({ "a 2.png", "..\\x.png" }) } });
    check(res["layout"]["look"]["logo"] == "a 2.png" && res["layout"]["look"]["background"]["image"] == "" && res["layout"]["tabs"][0]["icon"] == "file:a 2.png",
          "files: " + res["layout"].dump());
    self::share_undo();
    check(self::file_bytes("a 2.png").empty(), "undo kept the uploaded picture");
}

void page_limit(const json& pack)
{
    start_over();
    json l = menu::layout();
    l["tabs"] = json::array();
    for (int i = 0; i < 12; i++) l["tabs"].push_back(tab("p", json::array()));
    self::menu_set(l, false);
    check(self::share_check({ { "pack", pack } })["room"] == false, "room");
    const std::string before = disk();
    check(error_of([&] { open(pack, "add"); }).find("12 pages") != std::string::npos && disk() == before && features::list_json().empty(), "13 pages");
    open(pack, "replace");
    check(menu::layout()["tabs"].size() == 1, "replace with a full menu");
}

void undo(const json& pack)
{
    start_over({ { "rvas", { { "mine", { { "rva", rva(&g_int[5]) } } } } } });
    features::add(feature("Mine", "freeze", named("mine"), { { "value", 1 } }));
    const json was = menu::layout();
    const json res = open(pack, "add");
    check(self::share_undo_info() == json({ { "title", "Cool menu" }, { "edited", false } }), "undo info: " + self::share_undo_info().dump());

    features::set_enabled("gold", true);
    features::set_enabled("skip", true);
    check(g_code[0] == 0x90, "the patch test needs a working patch");
    check(self::share_undo_info()["edited"] == false, "turning on is not an edit");
    features::update("health", { { "value", 77 } });
    check(self::share_undo_info()["edited"] == true, "an edit was not noticed");
    // Deleted and made again under the same id: that one is the user's own.
    features::remove("health");
    features::add(feature("Health", "freeze", at(&g_int[7]), { { "value", 3 } }));

    self::share_undo();
    check(g_code[0] == 1 && g_code[1] == 2, "undo left a patch in the game");
    check(features::list_json().size() == 2 && !def_of("Mine").is_null() && def_of("Health")["value"] == 3, "undo removed the wrong features: " + features::list_json().dump());
    check(menu::layout()["tabs"] == was["tabs"] && menu::layout()["accent"] == was["accent"], "layout not put back");
    check(targets::address("mine") && !targets::address("gold") && !targets::address("hp") && !targets::address("base"), "offsets after undo");
    check(read("mod_offsets.json").find("\"gold\"") == std::string::npos, "offsets stayed in the file");
    check(self::share_undo_info().is_null() && !error_of([] { self::share_undo(); }).empty(), "undo twice");

    // An offset that another feature uses by now stays.
    start_over();
    open(pack, "replace");
    features::add(feature("Own", "freeze", named("gold"), { { "value", 2 } }));
    self::share_undo();
    check(targets::address("gold") && !targets::address("hp") && !def_of("Own").is_null(), "undo took an offset in use");
}

// A write that cannot happen: a folder sits where the temporary file goes.
void failures(const json& pack)
{
    for (const char* blocked : kFiles) {
        start_over({ { "rvas", { { "mine", { { "rva", rva(&g_int[5]) } } } } } });
        features::add(feature("Mine", "freeze", named("mine"), { { "value", 1 } }));
        const std::string before = disk();
        const json layout = menu::layout();
        const auto tmp = paths::file(std::string(blocked) + ".tmp");
        std::filesystem::create_directory(tmp);
        const std::string why = error_of([&] { open(pack, "replace"); });
        std::filesystem::remove(tmp);
        check(!why.empty(), std::string("no error when it cannot write ") + blocked);
        check(disk() == before, std::string("files changed after a failed write of ") + blocked + "\n" + disk() + "\nwas\n" + before);
        check(features::list_json().size() == 1 && menu::layout() == layout && !targets::address("gold"), std::string("memory changed after ") + blocked);
        check(self::share_undo_info().is_null() || self::share_undo_info()["title"] == "Cool menu", "undo info");
    }
}

// Every value in a good pack, one at a time, replaced with something it should not be.
void hostile(const json& good)
{
    start_over();
    for (const char* bad : { "[]", "null", "1", "\"x\"", "{}" })
        check(!error_of([&] { self::share_check({ { "pack", json::parse(bad) } }); }).empty(), std::string("accepted ") + bad);
    check(!error_of([] { self::share_check(json::object()); }).empty() && !error_of([] { open(json(), "add"); }).empty(), "no pack");
    json p = good;
    p["format"] = 2;
    check(error_of([&] { self::share_check({ { "pack", p } }); }).find("newer Seer") != std::string::npos, "newer format");
    p = good;
    p["features"] = json::array();
    for (int i = 0; i < 501; i++) p["features"].push_back(good["features"][0]);
    check(!error_of([&] { open(p, "add"); }).empty() && features::list_json().empty(), "501 features");

    // Duplicate ids, hotkeys that are not keys, and offsets that point at each other.
    p = good;
    p["features"][1]["id"] = p["features"][0]["id"];
    p["features"][0]["hotkey"] = "Banana";
    p["features"][2]["target"] = { { "type", "address" }, { "address", "0x1" }, { "offsets", json::array({ json::object() }) } };
    p["features"].push_back(7);
    p["offsets"]["targets"] = json::array({ { { "name", "hp" }, { "anchors", json::array({ { { "kind", "target" }, { "name", "base" } } }) } },
                                            { { "name", "base" }, { "anchors", json::array({ { { "kind", "target" }, { "name", "hp" } } }) } } });
    p["offsets"]["rvas"] = { { "gold", { { "from", "gold" }, { "rva", json::array() } } } };
    const json seen = self::share_check({ { "pack", p } });
    check(!seen["problems"].empty() && seen["features"][2]["problem"] != "" && seen["features"][3]["problem"] != "" && seen["features"][0]["hotkeyTaken"] == true, "check: " + seen.dump());
    const json res = open(p, "replace");
    check(res["skipped"].size() == 2 && res["ids"].size() == 2 && res["clearedHotkeys"][0]["hotkey"] == "Banana", "open: " + res.dump());
    check(def_of("Gold")["available"] == false && def_of("Health")["available"] == false, "a circle of offsets resolved");
    features::load();  // a restart reads what was written
    check(features::list_json().size() == 2, "what was saved does not load");

    std::vector<json::json_pointer> paths_in;
    std::function<void(const json&, const json::json_pointer&)> walk = [&](const json& v, const json::json_pointer& here) {
        paths_in.push_back(here);
        if (v.is_object()) for (auto& [k, c] : v.items()) walk(c, here / k);
        if (v.is_array()) for (size_t i = 0; i < v.size(); i++) walk(v[i], here / i);
    };
    walk(good, json::json_pointer());
    const json junk[] = { nullptr, true, -1, 1e300, "", "..\\..\\x", std::string(5000, 'a'), json::array(), json::array({ 1 }), json::object(), json{ { "name", 1 } } };
    start_over();
    for (auto& where : paths_in)
        for (auto& value : junk) {
            json broken = good;
            broken[where] = value;
            const std::string before = disk();
            const std::string told = error_of([&] { self::share_check({ { "pack", broken } }); });
            check(disk() == before, "check changed files at " + where.to_string());
            const std::string why = error_of([&] { open(broken, "replace"); });
            if (why.empty()) {
                error_of([] { self::menu_now(); });
                self::share_undo();
                if (!features::list_json().empty()) check(false, "undo left features at " + where.to_string() + " = " + value.dump().substr(0, 40)), start_over();
            } else {
                check(disk() == before, "a refused pack changed files at " + where.to_string() + ": " + why);
            }
        }
}

void exported_dll(const json&)
{
    make_pack();
    std::string why;
    const std::string bytes = detail::build_export(why);
    check(bytes.size() > 16, "export: " + why);
    if (bytes.size() <= 16) return;
    const json pack = pack_of(bytes);
    start_over();
    const json res = open(pack, "replace");
    check(res["ids"].size() == 4 && res["skipped"].empty() && def_of("Gold")["enabled"] == false, "an exported DLL's pack: " + res.dump());
}
}

// Every new piece survives sharing, opening and exporting.
void new_pieces()
{
    const json offsets = { { "rvas", { { "gold", { { "rva", rva(&g_int[1]) } } } } } };
    start_over(offsets);
    features::add(feature("Give", "call", named("gold"), { { "params", json::array({ { { "name", "item" }, { "kind", "number" }, { "ask", true } } }) } }));
    features::add(feature("Pulse", "set", named("gold"), { { "value", 1 }, { "repeat", 2 }, { "off_after", 30 }, { "ask", true } }));
    features::add(feature("Local", "call", at(&g_int[4])));
    const json groups = json::array({ { { "engine", "unity" }, { "ref", { { "engine", "unity" }, { "class", "Enemy" } } }, { "label", "Foe" }, { "color", "#00ff00" } } });
    json layout = menu::layout();
    layout["title"] = "Pieces";
    layout["tabs"] = json::array({ tab("Main", json::array({
        row("pulse"),
        { { "type", "grid" }, { "feature", "give" }, { "input", 0 }, { "columns", 2 }, { "source", { { "kind", "typed" }, { "rows", json::array({ { { "name", "Axe" }, { "value", 3 } } }) } } } },
        { { "type", "grid" }, { "feature", "local" }, { "source", { { "kind", "typed" }, { "rows", json::array() } } } },
        { { "type", "spots" }, { "title", "Places" } },
        { { "type", "esp" }, { "id", "e1" }, { "groups", groups }, { "range", 40 } },
        { { "type", "radar" }, { "id", "r1" }, { "esp", "e1" }, { "corner", "bl" } },
        { { "type", "aim" }, { "id", "a1" }, { "groups", groups }, { "key", "Mouse4" }, { "mode", "toggle" } } })) });
    self::menu_set(layout, false);
    features::set_choices({ { "favorites", json::array({ "pulse" }) }, { "spots", json::array({ { { "name", "mine" }, { "pos", json::array({ 1, 2, 3 }) }, { "map", "A" } } }) } });
    auto items = [](const json& menu) {
        std::map<std::string, json> out;
        for (auto& t : menu["tabs"])
            for (auto& it : t["items"]) out[it["type"].get<std::string>() + it.value("feature", "")] = it;
        return out;
    };
    const json pack = self::share_get(json::object())["pack"];
    check(pack["features"].size() == 3, "a grid's feature goes along: " + pack["features"].dump());
    check(pack.dump().find("mine") == std::string::npos && pack.dump().find("favorites") == std::string::npos, "the player's own choices were shared");

    start_over(offsets);
    open(pack, "add");
    auto got = items(menu::layout());
    check(got.count("gridgive") && got["gridgive"]["source"]["rows"][0]["name"] == "Axe" && got["gridgive"]["columns"] == 2, "the grid came back: " + menu::layout().dump());
    check(got.count("spots") && got["spots"]["title"] == "Places" && got["esp"]["groups"][0]["label"] == "Foe" && got["radar"]["corner"] == "bl" &&
          got["aim"]["key"] == "Mouse4" && got["aim"]["mode"] == "toggle", "the pieces came back: " + menu::layout().dump());
    check(def_of("Pulse").value("repeat", 0) == 2 && def_of("Pulse").value("off_after", 0) == 30 && def_of("Pulse").value("ask", false), "the feature extras came back: " + def_of("Pulse").dump());

    // An export keeps the pieces, and drops the grid whose feature only works on this PC.
    start_over(offsets);
    open(pack, "add");
    static int* heap = new int(0);
    features::add(feature("Heap", "call", { { "type", "address" }, { "address", util::hex((uintptr_t)heap) } }));
    json mine = menu::layout();
    mine["tabs"][0]["items"].push_back({ { "type", "grid" }, { "feature", "heap" }, { "source", { { "kind", "typed" }, { "rows", json::array() } } } });
    self::menu_set(mine, false);
    std::string why;
    const json out = pack_of(detail::build_export(why));
    auto shipped = items(out["menu"]);
    check(shipped.count("gridgive") && !shipped.count("gridheap") && shipped.count("spots") && shipped.count("esp") && shipped.count("radar") && shipped.count("aim"),
          "the export: " + why + out["menu"].dump());
}

int main()
{
    paths::init(nullptr, "share-test");
    detail::mod().games = { { "share-test", "Share Test", "native", {} } };
    detail::mod().game = 0;
    const json pack = make_pack();
    round_trip(pack);
    raw_addresses(pack);
    engine_entries(pack);
    clashes(pack);
    looks_and_other_games(pack);
    pictures(pack);
    page_limit(pack);
    undo(pack);
    failures(pack);
    hostile(pack);
    exported_dll(pack);
    new_pieces();
    start_over();
    return g_failed;
}
