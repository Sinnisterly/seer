// The menu model that every renderer draws: layout rules, controls, inputs, reset, saved
// values and typing. Run with "player" for the exported-menu half.
// menu_rows.json is the real resolve() output for the layout below.
#include "core/internal.hpp"
#include "features/hotkey.hpp"
#include "self/look.hpp"
#include "self/self.hpp"
#include "server/sha1.hpp"
#include <loathe/features.hpp>
#include <loathe/files.hpp>
#include <loathe/menu.hpp>
#include <loathe/paths.hpp>
#include <loathe/util.hpp>

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <format>
#include <functional>
#include <limits>
#include <set>
#include <string>

using loathe::json;
namespace features = loathe::features;
namespace menu = loathe::menu;
namespace self = loathe::self;
namespace hotkey = loathe::hotkey;
namespace paths = loathe::paths;
namespace detail = loathe::detail;
namespace util = loathe::util;

namespace {
int g_failed = 0;
void check(bool ok, const std::string& what)
{
    if (!ok) printf("FAILED: %s\n", what.c_str()), fflush(stdout), g_failed = 1;
}

float g_float[8];
int32_t g_int[8];
HANDLE g_entered, g_release;

// A call feature that stays busy until the test lets it go, to hold up the action queue.
uintptr_t blocker(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t)
{
    SetEvent(g_entered);
    WaitForSingleObject(g_release, 10000);
    return 0;
}
uintptr_t nothing(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t) { return 0; }

json at(const void* p) { return { { "type", "address" }, { "address", util::hex((uintptr_t)p) } }; }
const json kMissing = { { "type", "target" }, { "name", "nothing" } };

json def_of(const std::string& id)
{
    for (auto& f : features::list_json())
        if (f["id"] == id) return f;
    return json::object();
}
json args_of(const std::string& id) { return def_of(id).value("args", json::array()); }
json row_of(const std::string& id)
{
    const json now = self::menu_now();
    for (auto& tab : now["menu"]["tabs"])
        for (auto& it : tab["items"])
            if (it.value("id", "") == id) return it;
    return json::object();
}

// Actions run on their own thread: wait for the effect.
bool until(const std::function<bool()>& done)
{
    for (int i = 0; i < 200; i++, Sleep(10))
        if (done()) return true;
    return done();
}
void act(json a) { menu::act(a); }
// Waits for everything queued before it: the hotkey of a feature nothing else touches.
void settle()
{
    static int n = 0;
    const std::string key = n++ % 2 ? "F7" : "F8";
    act({ { "op", "hotkey" }, { "id", "marker" }, { "hotkey", key } });
    check(until([&] { return def_of("marker").value("hotkey", "") == key; }), "the action queue did not drain");
}
void input(const std::string& id, json index, json value)
{
    act({ { "op", "input" }, { "id", id }, { "index", index }, { "value", value } });
}
void value(const std::string& id, json v) { act({ { "op", "value" }, { "id", id }, { "value", v } }); }

json spawn_params()
{
    return json::array({
        { { "name", "slot" }, { "kind", "number" }, { "ask", false } },
        { { "name", "count" }, { "kind", "number" }, { "ask", true } },
        { { "name", "shiny" }, { "kind", "bool" }, { "ask", true } },
        { { "name", "item" }, { "kind", "string" }, { "ask", true } },
        { { "name", "rarity" }, { "kind", "enum" }, { "ask", true },
          { "choices", json::array({ { { "name", "Common" }, { "value", 1 } }, { { "name", "Rare" }, { "value", 2 } } }) } },
    });
}

json menu_features()
{
    auto f = [](const char* id, const char* name, const char* kind, json target, json more) {
        json d = { { "id", id }, { "name", name }, { "kind", kind }, { "target", target } };
        d.update(more);
        return d;
    };
    return json::array({
        f("god", "God mode", "toggle", at(&g_int[0]), { { "value_type", "int32" }, { "description", "Take no damage" }, { "hotkey", "F5" }, { "enabled", true } }),
        f("speed", "Speed", "freeze", at(&g_float[0]), { { "value", 2 }, { "min", 1 }, { "max", 10 }, { "step", 0.5 }, { "group", "Player" }, { "hotkey", "F6" } }),
        f("gold", "Gold", "set", at(&g_int[1]), { { "value_type", "int32" }, { "value", 500 }, { "group", "Player" } }),
        f("jumps", "Jumps", "freeze", at(&g_int[2]), { { "value_type", "int32" }, { "value", 3 }, { "enabled", true } }),
        f("diff", "Difficulty", "freeze", at(&g_int[3]), { { "value_type", "int32" }, { "value", 1 },
          { "choices", json::array({ { { "name", "Easy" }, { "value", 0 } }, { { "name", "Normal" }, { "value", 1 } }, { { "name", "Hard" }, { "value", 2 } } }) } }),
        f("plain", "Level", "freeze", at(&g_int[4]), { { "value_type", "int32" }, { "value", 4 } }),
        f("lock", "Health limit", "clamp", at(&g_float[1]), { { "clamp_min", 10 }, { "clamp_max", 90 } }),
        f("spawn", "Spawn item", "call", at((const void*)&nothing), { { "args", json::array({ 7, 1, true, "sword", 2 }) }, { "params", spawn_params() } }),
        f("away", "Fly", "freeze", kMissing, { { "value", 1 }, { "group", "World" }, { "enabled", true } }),
        f("closed", "Noclip", "toggle", kMissing, { { "group", "World" } }),
        f("wait", "Wait", "call", at((const void*)&blocker), { { "args", json::array() } }),
        f("marker", "Marker", "call", at((const void*)&nothing), { { "args", json::array() } }),
    });
}

json menu_layout()
{
    auto feature = [](const char* id, json more = json::object()) {
        json r = { { "type", "feature" }, { "id", id } };
        r.update(more);
        return r;
    };
    auto row = [](const char* type, const char* text) { return json{ { "type", type }, { "text", text } }; };
    json main = json::array({
        row("subtab", "Player"),
        json{ { "type", "section" }, { "text", "Movement" }, { "folded", false } },
        feature("speed", { { "help", "How fast you run." } }),
        feature("jumps", { { "style", "stepper" } }),
        json{ { "type", "section" }, { "text", "Advanced" }, { "folded", true } },
        feature("diff"),
        feature("plain", { { "style", "dropdown" } }),
        feature("lock", { { "style", "toggle-only" } }),
        feature("gold", { { "style", "number" }, { "help", "Set your gold." } }),
        feature("spawn", { { "style", "button" }, { "text", "Spawn" } }),
        row("header", "Extras"), row("text", "Single player only."), json{ { "type", "separator" } },
        row("reset", "Reset values"),
        row("subtab", "World"),
        feature("away"), feature("closed"), feature("deleted-one", { { "text", "Old cheat" } }),
    });
    return { { "title", "Test menu" }, { "hotkey", "Insert" }, { "accent", "#3FB950" }, { "width", 400 },
             { "tabs", json::array({ { { "name", "Main" }, { "items", main } },
                                     { { "name", "All" }, { "items", json::array({ { { "type", "all-features" } } }) } } }) } };
}

std::set<std::string> keys(const json& o)
{
    std::set<std::string> out;
    for (auto& [k, v] : o.items()) out.insert(k);
    return out;
}

// The contract's names, so that regenerating menu_rows.json cannot quietly change them.
void check_names(const json& drawn)
{
    const std::set<std::string> feature = { "type", "id", "text", "style", "tip", "help", "enabled", "available", "reason", "hasValue", "value",
                                            "min", "max", "step", "hotkey", "isAction", "group", "button", "control", "choices", "inputs" };
    const std::map<std::string, std::set<std::string>> rows = {
        { "feature", feature }, { "section", { "type", "key", "text", "folded" } }, { "subtab", { "type", "key", "text" } },
        { "reset", { "type", "text" } }, { "header", { "type", "text" } }, { "text", { "type", "text" } }, { "separator", { "type" } } };
    std::set<std::string> seen_rows, controls, kinds, section_keys;
    int sections = 0;
    for (auto& tab : drawn["tabs"])
        for (auto& it : tab["items"]) {
            const std::string type = it.value("type", "");
            seen_rows.insert(type);
            check(rows.count(type) && keys(it) == rows.at(type), "field names of " + it.dump());
            if (type == "section" || type == "subtab") sections++, section_keys.insert(it.value("key", ""));
            if (type != "feature") continue;
            controls.insert(it.value("control", ""));
            for (auto& c : it.value("choices", json::array())) check(keys(c) == std::set<std::string>{ "name", "value" }, "choice names");
            for (auto& i : it.value("inputs", json::array())) {
                const std::string kind = i.value("kind", "");
                kinds.insert(kind);
                check(keys(i) == (kind == "enum" ? std::set<std::string>{ "name", "kind", "value", "choices" } : std::set<std::string>{ "name", "kind", "value" }),
                      "input names of " + i.dump());
            }
        }
    check(seen_rows.size() == rows.size(), "menu_rows.json does not hold every row type");
    check(controls == std::set<std::string>{ "none", "slider", "stepper", "number", "dropdown" }, "menu_rows.json does not hold every control");
    check(kinds == std::set<std::string>{ "number", "bool", "string", "enum" }, "menu_rows.json does not hold every input kind");
    check(sections && (int)section_keys.size() == sections && !section_keys.count(""), "section and subtab keys are not unique");
}

void layout_rules()
{
    // A layout from before this step draws the same rows.
    const json old = { { "title", "Old" }, { "accent", "#3FB950" }, { "tabs", json::array({ { { "name", "T" }, { "items", json::array({
        { { "type", "header" }, { "text", "H" } }, { { "type", "feature" }, { "id", "speed" }, { "style", "" } },
        { { "type", "feature" }, { "id", "gold" }, { "style", "button" } }, { { "type", "text" }, { "text", "x" } }, { { "type", "separator" } } }) } } }) } };
    auto set = self::menu_set(old, false);
    check(set["problems"].empty(), "an old layout has problems: " + set["problems"].dump());
    auto items = self::menu_now()["menu"]["tabs"][0]["items"];
    check(items.size() == 5 && items[0] == json{ { "type", "header" }, { "text", "H" } } && items[1]["text"] == "Speed" && items[1]["control"] == "slider" &&
          !items[1]["button"].get<bool>() && items[2]["button"].get<bool>() && items[2]["control"] == "slider" && items[2]["style"] == "button" &&
          items[3]["text"] == "x" && items[4]["type"] == "separator", "old rows changed: " + items.dump());

    set = self::menu_set({ { "tabs", json::array({ { { "name", "T" }, { "items", json::array({
        { { "type", "feature" }, { "id", "speed" }, { "style", "wheel" }, { "help", std::string(300, 'h') } },
        { { "type", "section" }, { "text", "S" }, { "folded", "yes" } } }) } } }) } }, false);
    auto kept = set["layout"]["tabs"][0]["items"];
    check(set["problems"].size() == 2, "expected problems for the style and for folded: " + set["problems"].dump());
    check(kept.size() == 2 && !kept[0].contains("style") && kept[0].value("help", "").size() == 200, "unknown style kept or help not cut");
    check(self::menu_now()["menu"]["tabs"][0]["items"][1]["folded"] == false, "a bad folded is not false");

    // "All features": groups become sections, ungrouped rows come first with none.
    self::menu_set(menu_layout(), false);
    auto all = self::menu_now()["menu"]["tabs"][1]["items"];
    std::string order;
    for (auto& it : all) order += (it["type"] == "section" ? "[" + it["text"].get<std::string>() + "]" : it.value("id", "?")) + " ";
    check(order == "god jumps diff plain lock spawn wait marker [Player] speed gold [World] away closed ", "All features order: " + order);
}

void rows(const std::string& golden_path)
{
    self::menu_set(menu_layout(), false);
    const json drawn = self::menu_now()["menu"];
    check_names(drawn);
    check(row_of("away").value("reason", "") == "Not available: target nothing does not exist.", "reason: " + row_of("away").value("reason", ""));
    check(row_of("deleted-one").value("reason", "") == "Not available: this feature was deleted.", "deleted reason");
    check(row_of("plain").value("control", "") == "number", "a dropdown without choices is not a number box");
    check(row_of("diff").value("control", "") == "dropdown", "named choices are not a dropdown");
    check(row_of("god").value("control", "") == "none" && !row_of("god").value("button", true), "a toggle");
    const json golden = json::parse(loathe::files::read(golden_path).value_or(""), nullptr, false);
    if (golden != drawn) {
        loathe::files::write_atomic(paths::file("menu_rows.actual.json"), drawn.dump(2) + "\n");
        check(false, "menu_rows.json differs from resolve(). See " + util::narrow(paths::file("menu_rows.actual.json").wstring()));
    }
    check(self::menu_now()["menu"] == drawn, "keys or rows changed with the same layout");
}

void inputs()
{
    const json start = args_of("spawn");
    input("spawn", 0, 42);
    settle();
    check(args_of("spawn") == json::array({ 7, 42, true, "sword", 2 }), "index counts only asked inputs: " + args_of("spawn").dump());
    check(row_of("spawn")["inputs"][0]["value"] == 42, "the row does not show the input");
    input("spawn", 1, false);
    input("spawn", 3, 1);
    settle();
    check(args_of("spawn") == json::array({ 7, 42, false, "sword", 1 }), "bool and enum: " + args_of("spawn").dump());

    const json before = args_of("spawn");
    input("spawn", 0, "42");
    input("spawn", 0, std::numeric_limits<double>::infinity());
    input("spawn", 1, 1);
    input("spawn", 2, 5);
    input("spawn", 3, 3);
    input("spawn", 4, 1);
    input("spawn", -1, 1);
    input("spawn", "0", 1);
    input("speed", 0, 1);
    act({ { "op", "input" }, { "id", "spawn" }, { "index", 0 } });
    settle();
    check(args_of("spawn") == before && !def_of("speed").contains("args"), "a bad input was taken: " + args_of("spawn").dump());

    input("spawn", 0, 9007199254740993);
    settle();
    check(args_of("spawn")[1].dump() == "9007199254740993", "a 64-bit input lost digits");
    input("spawn", 0, 5.0);
    settle();
    check(args_of("spawn")[1].dump() == "5", "a whole number from a slider library is not a whole number");

    std::string wide;
    for (int i = 0; i < 200; i++) wide += "\xC3\xA9";
    input("spawn", 2, "a" + wide);
    settle();
    check(args_of("spawn")[3] == "a" + wide.substr(0, 254), "text is not cut to 256 on a character");

    value("diff", 2);
    settle();
    check(def_of("diff")["value"].dump() == "2", "a choice changed type: " + def_of("diff")["value"].dump());
    value("diff", 1);
    input("spawn", 0, 1);
    input("spawn", 1, true);
    input("spawn", 2, "sword");
    input("spawn", 3, 2);
    settle();
    check(args_of("spawn") == start, "inputs did not go back");
}

void reset()
{
    check(def_of("speed")["defaults"] == json{ { "value", 2 } }, "a feature saved without defaults: " + def_of("speed").value("defaults", json()).dump());
    value("speed", 7);
    value("lock", 50);
    act({ { "op", "enabled" }, { "id", "speed" }, { "on", true } });
    act({ { "op", "hotkey" }, { "id", "speed" }, { "hotkey", "F9" } });
    input("spawn", 0, 99);
    act({ { "op", "reset" } });
    settle();
    check(def_of("speed")["value"] == 2 && def_of("lock")["clamp_min"] == 10, "reset did not restore values");
    check(args_of("spawn")[1] == 1, "reset did not restore inputs");
    check(def_of("speed")["enabled"] == true && def_of("speed")["hotkey"] == "F9", "reset changed on/off or a hotkey");

    // Dashboard edits move the defaults. Menu changes do not.
    features::update("speed", { { "value", 5 } });
    value("speed", 8);
    settle();
    check(def_of("speed")["defaults"]["value"] == 5, "a menu change moved the default");
    act({ { "op", "reset" } });
    settle();
    check(def_of("speed")["value"] == 5, "an edit did not move the default");
    auto added = features::add({ { "name", "New" }, { "kind", "freeze" }, { "value", 3 }, { "target", at(&g_int[5]) }, { "defaults", { { "value", 100 } } } });
    check(added["defaults"] == json{ { "value", 3 } }, "add did not take the defaults itself");

    // Only the features the menu shows are reset.
    self::menu_set({ { "tabs", json::array({ { { "name", "T" }, { "items", json::array({ { { "type", "feature" }, { "id", "jumps" } } }) } } }) } }, false);
    value("speed", 9);
    value("jumps", 9);
    act({ { "op", "reset" } });
    settle();
    check(def_of("speed")["value"] == 9 && def_of("jumps")["value"] == 3, "reset reached outside the menu");

    for (auto& bad : { json{ { "choices", json::array({ { { "name", "a" }, { "value", "b" } } }) } },
                       json{ { "choices", json(std::vector<json>(65, { { "name", "a" }, { "value", 1 } })) } },
                       json{ { "params", json::array({ { { "name", "a" }, { "kind", "color" } } }) } },
                       json{ { "params", 3 } }, json{ { "defaults", 3 } } }) {
        bool refused = false;
        try { features::update("speed", bad); }
        catch (const std::exception&) { refused = true; }
        check(refused, "accepted " + bad.dump().substr(0, 80));
    }
}

void merging()
{
    ResetEvent(g_release);
    act({ { "op", "trigger" }, { "id", "wait" } });
    check(WaitForSingleObject(g_entered, 5000) == WAIT_OBJECT_0, "the blocking call did not start");
    const ULONGLONG started = GetTickCount64();
    for (int i = 0; i < 300; i++) input("spawn", 0, i);
    input("spawn", 2, "last");
    check(GetTickCount64() - started < 2000, "act waited");
    SetEvent(g_release);
    check(until([] { return args_of("spawn")[3] == "last"; }) && args_of("spawn")[1] == 299,
          "queued inputs were not merged: " + args_of("spawn").dump());
}

void typing()
{
    check(!hotkey::typing(), "typing before anyone typed");
    act({ { "op", "typing" }, { "on", true } });
    check(hotkey::typing(), "typing on");
    Sleep(700);
    act({ { "op", "typing" }, { "on", true } });
    Sleep(700);
    check(hotkey::typing(), "a repeat did not keep it on");
    Sleep(500);
    check(!hotkey::typing(), "typing did not run out after 1 second");
    act({ { "op", "typing" }, { "on", true } });
    act({ { "op", "typing" }, { "on", false } });
    check(!hotkey::typing(), "typing off");

    hotkey::Watch watch;
    act({ { "op", "typing" }, { "on", true } });
    check(!watch.step(true), "a key fired while typing");
    act({ { "op", "typing" }, { "on", false } });
    check(!watch.step(true), "a key held when typing ended fired");
    check(!watch.step(false) && watch.step(true), "the next press did not fire");
}

// ---- exported menu ----

json pack(json params)
{
    return { { "format", 1 }, { "game", { { "id", "menu-test" } } }, { "features", json::array({
        { { "id", "spawn" }, { "name", "Spawn" }, { "kind", "call" }, { "target", at((const void*)&nothing) },
          { "args", json::array({ 7, 1, true, "sword", 2 }) }, { "params", params },
          { "defaults", { { "args", json::array({ 0, 0, false, "", 1 }) } } } },
        // As 0.5.0-beta.1 wrote them: no params, choices or defaults.
        { { "id", "speed" }, { "name", "Speed" }, { "kind", "freeze" }, { "value", 2 }, { "target", at(&g_float[0]) } } }) } };
}
json player_file()
{
    detail::flush_feature_saves(false);
    return json::parse(loathe::files::read(paths::file("seer_player.json")).value_or("{}"), nullptr, false);
}

void player()
{
    detail::mod().pack = pack(spawn_params());
    features::load();
    check(args_of("spawn") == json::array({ 7, 1, true, "sword", 2 }) && def_of("speed")["value"] == 2, "an exported menu did not load");
    input("spawn", 0, 12);
    input("spawn", 2, "bow");
    value("speed", 6);
    check(until([] { return def_of("speed")["value"] == 6; }), "value");
    check(player_file()["features"]["spawn"]["args"] == json::array({ 7, 12, true, "bow", 2 }), "args were not saved: " + player_file().dump());

    features::load();  // a restart
    check(args_of("spawn") == json::array({ 7, 12, true, "bow", 2 }) && def_of("speed")["value"] == 6, "a restart lost the player's choices: " + args_of("spawn").dump());

    // Reset goes back to what was exported, and a restart keeps it.
    act({ { "op", "reset" } });
    check(until([] { return def_of("speed")["value"] == 2; }), "player reset");
    check(args_of("spawn") == json::array({ 7, 1, true, "sword", 2 }), "player reset of args: " + args_of("spawn").dump());
    check(!player_file()["features"]["spawn"].contains("args"), "unchanged args were saved");

    // Wrong types and unknown choices are dropped, one by one. A fixed input never comes from the file.
    json file = player_file();
    input("spawn", 0, 12);
    check(until([] { return args_of("spawn")[1] == 12; }), "input");
    file = player_file();
    file["features"]["spawn"]["args"] = json::array({ 100, "many", false, 4, 9 });
    loathe::files::write_atomic(paths::file("seer_player.json"), file.dump());
    features::load();
    check(args_of("spawn") == json::array({ 7, 1, false, "sword", 2 }), "bad saved args: " + args_of("spawn").dump());

    // A function whose inputs changed drops all of them.
    input("spawn", 0, 12);
    check(until([] { return args_of("spawn")[1] == 12; }), "input");
    player_file();
    json changed = spawn_params();
    changed[1]["name"] = "amount";
    detail::mod().pack = pack(changed);
    features::load();
    check(args_of("spawn") == json::array({ 7, 1, true, "sword", 2 }), "args for other inputs were kept: " + args_of("spawn").dump());
}
}

// A look from anywhere is safe to draw: every key is there and in range.
void looks()
{
    std::vector<std::string> bad;
    auto clean = [&](const json& in) { bad.clear(); return self::clean_look(in, [&](std::string w) { bad.push_back(std::move(w)); }); };
    const json plain = clean(nullptr);
    check(bad.empty() && clean(plain) == plain && bad.empty(), "the plain look is not stable");

    const json good = { { "layout", { { "pages", "left" }, { "columns", 2 }, { "details", true }, { "split", true }, { "height", 640 }, { "spacing", 10 } } },
                        { "background", { { "kind", "image" }, { "image", "sky.png" }, { "fit", "tile" }, { "opacity", 0 }, { "texture", "dots" } } },
                        { "font", { { "kind", "game" }, { "name", "data/fonts/title.ttf" }, { "size", 20 } } }, { "logo", "my logo.png" } };
    json out = clean(good);
    check(bad.empty(), "a good look had problems");
    for (auto& [key, part] : good.items())
        if (part.is_object()) for (auto& [k, v] : part.items()) check(out[key][k] == v, "the look lost " + key + "." + k);
        else check(out[key] == part, "the look lost " + key);

    out = clean({ { "layout", { { "pages", "middle" }, { "columns", 1e300 }, { "height", 5 } } }, { "corners", -4 }, { "border", "thick" },
                  { "background", { { "color", "red" }, { "opacity", 900 }, { "image", "../../secret.png" } } }, { "colors", 7 }, { "logo", "C:\\x.png" } });
    check(out["layout"]["pages"] == "top" && out["layout"]["columns"] == 2 && out["layout"]["height"] == 200 && out["corners"] == 0 &&
          out["border"] == 1 && out["background"]["opacity"] == 100 && out["background"]["image"] == "" && out["logo"] == "", "a bad look was kept");
    check(bad.size() == 6, std::format("a bad look gave {} problems", bad.size()));
    for (const char* path : { "../other/font.ttf", "C:/Windows/Fonts/arial.ttf", "/font.ttf", "\\\\pc\\font.ttf", "C:font.ttf", "data.pak", "" })
        check(clean({ { "font", { { "kind", "game" }, { "name", path } } } })["font"]["kind"] == "system", std::string("a font outside the game was kept: ") + path);
    check(self::clean_icon("sword") == "sword" && self::clean_icon("file:a.png") == "file:a.png" && self::clean_icon("file:../a.png").empty() &&
          self::clean_icon("<b>").empty(), "page icons are not checked");
}

// Who draws the menu: Seer's own overlay in every game, and the engine's only when it cannot.
void renderer_choice()
{
    auto pick = [](self::DrawerFacts f) { const auto d = self::choose_renderer(f); return d.renderer + "|" + d.why; };
    for (bool godot : { false, true }) {
        const std::string engine = godot ? "godot" : "unity";
        self::DrawerFacts f{ .want = "auto", .api = "dx11", .godot = godot, .mono = !godot };
        check(pick(f) == "imgui|", "auto does not pick Seer's own menu in a " + engine + " game: " + pick(f));
        f.overlay_failed = "ImGui failed";
        check(pick(f) == engine + "|ImGui failed", "a failed overlay does not fall back to the " + engine + " menu: " + pick(f));
        f.want = "imgui";
        check(pick(f) == engine + "|ImGui failed", "an explicit imgui loses the " + engine + " fallback: " + pick(f));
        f.managed_failed = "engine menu failed";
        check(pick(f) == "desktop|ImGui failed", "two failed menus do not give the window: " + pick(f));
        f = { .want = "auto", .api = "vulkan", .godot = godot, .mono = !godot, .exclusive = true };
        check(pick(f) == engine + "|Exclusive Vulkan fullscreen requires the in-game renderer", "exclusive Vulkan " + engine + ": " + pick(f));
        f = { .want = "auto", .godot = godot, .mono = !godot, .overlay = false };
        check(pick(f) == engine + "|", "a build without an overlay loses the " + engine + " menu: " + pick(f));
        f.overlay = true;
        f.want = "desktop";
        check(pick(f) == "desktop|", "desktop was not kept: " + pick(f));
    }
    check(pick({ .want = "unity", .mono = true }) == "unity|", "an explicit Unity menu is not kept");
    check(pick({ .want = "unity", .godot = true }) == "none|Unity IMGUI needs a Unity Mono game", "Unity IMGUI outside Unity Mono");
    check(pick({ .want = "auto" }) == "imgui|" && pick({ .want = "auto", .overlay_failed = "x" }) == "desktop|x", "other games changed");
    check(pick({ .want = "off", .mono = true }) == "none|turned off in the Menu Builder", "off");
    check(pick({ .want = "auto", .claimed = "My menu", .mono = true }) == "in-tab|drawn inside My menu", "a claimed menu");
    check(pick({ .want = "auto", .overlay = false }) == "none|this build has no in-game overlay (NO_OVERLAY)", "no overlay");
}

void files_and_place()
{
    auto fails = [](auto&& f) { try { f(); } catch (const std::runtime_error&) { return true; } return false; };
    const std::string png = std::string("\x89PNG\r\n\x1a\n", 8) + std::string(40, '\0') + "end";
    for (auto& t : { std::string("a"), std::string("ab"), std::string("abc"), png })
        check(self::base64_decode(loathe::server::base64(t)) == t, "base64 does not round trip");
    check(self::base64_decode("a===").empty() && self::base64_decode("ab=c").empty() && self::base64_decode("abc").empty(), "bad base64 was read");

    check(!self::file_add("logo.png", loathe::server::base64(png.substr(0, 20)), 0, 2), "half an upload counted as done");
    check(self::file_bytes("logo.png").empty(), "half an upload was saved");
    check(self::file_add("logo.png", loathe::server::base64(png.substr(20)), 1, 2) && self::file_bytes("logo.png") == png, "an upload in parts was not saved whole");
    check(fails([&] { self::file_add("logo.png", loathe::server::base64(png), 1, 2); }), "an upload can start in the middle");
    check(fails([&] { self::file_add("../x.png", loathe::server::base64(png), 0, 1); }), "a file can leave the folder");
    check(fails([&] { self::file_add("x.exe", loathe::server::base64(png), 0, 1); }), "any file type is accepted");
    check(fails([&] { self::file_add("font.ttf", loathe::server::base64(png), 0, 1); }), "a picture passes as a font");
    check(self::files_list().size() == 1, "refused files were saved");
    self::file_add("unused.png", loathe::server::base64(png), 0, 1);
    const json packed = self::files_packed({ { "tabs", json::array({ { { "icon", "file:logo.png" } } }) } });
    check(packed.size() == 1 && packed.contains("logo.png"), "an export does not hold just the files it uses");
    self::file_remove("logo.png");
    self::file_remove("unused.png");
    check(self::files_list().empty(), "files are not removed");

    check(self::place() == json({ { "x", -1 }, { "y", -1 }, { "scale", 1.0 } }), "a new menu does not start in its own place");
    self::set_place({ { "x", 0.25 }, { "y", 7 } });
    self::set_place({ { "scale", 1.2 } });
    check(self::place() == json({ { "x", 0.25 }, { "y", 1.0 }, { "scale", 1.2 } }), "the menu's place is not kept");
    self::set_place({ { "x", -1 }, { "y", -1 }, { "scale", 1 } });
}

int main(int argc, char** argv)
{
    const bool exported = argc > 2 && std::string(argv[2]) == "player";
    g_entered = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    paths::init(nullptr, "menu-test");
    std::error_code ec;
    for (const char* name : { "mod_features.json", "mod_features.json.bak", "mod_menu.json", "mod_menu.json.bak", "seer_menu.json", "seer_player.json" })
        std::filesystem::remove(paths::file(name), ec);
    if (exported) {
        player();
        return g_failed;
    }
    loathe::files::write_atomic(paths::file("mod_features.json"), json{ { "version", 1 }, { "features", menu_features() } }.dump(2));
    features::load();
    features::start();
    Sleep(300);  // the first pass works out what is available
    layout_rules();
    looks();
    renderer_choice();
    files_and_place();
    rows(argc > 1 ? argv[1] : "menu_rows.json");
    inputs();
    merging();
    reset();
    typing();
    features::stop();
    return g_failed;
}
