#include "self/pieces.hpp"

#include "features/hotkey.hpp"
#include "loathe/features.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "loathe/script.hpp"
#include "loathe/util.hpp"
#include "loathe/world.hpp"
#include "self/look.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <regex>
#include <thread>

namespace loathe {
namespace self {
namespace {

using Bad = std::function<void(std::string)>;

// ---- reading untrusted numbers and text ----

double number_in(const json& o, const char* key, double fallback, double lo, double hi, const Bad& bad)
{
    auto v = o.find(key);
    if (v == o.end()) return fallback;
    if (!v->is_number() || !std::isfinite(v->get<double>())) {
        bad(std::string(key) + " is not a number");
        return fallback;
    }
    return std::clamp(v->get<double>(), lo, hi);
}

std::string text_in(const json& o, const char* key, size_t most, const std::string& fallback = "")
{
    if (!o.is_object()) return fallback;
    auto v = o.find(key);
    return v != o.end() && v->is_string() ? util::cut(v->get<std::string>(), most) : fallback;
}

// An engine reference as features use it. Only its size is checked: the engine checks the rest.
bool ref_ok(const json& r) { return r.is_object() && r.dump(-1, ' ', false, json::error_handler_t::replace).size() <= 2000; }

bool names_a_player(const json& ref)
{
    for (const char* k : { "class", "type", "name" })
        if (ref.contains(k) && ref[k].is_string() && util::lower(ref[k].get<std::string>()).find("player") != std::string::npos) return true;
    return false;
}

json clean_groups(const json& in, bool aim, const Bad& bad)
{
    json out = json::array();
    if (!in.contains("groups")) return out;
    if (!in["groups"].is_array()) {
        bad("groups is not a list");
        return out;
    }
    for (auto& g : in["groups"]) {
        if (out.size() >= 8) { bad("only 8 groups are used"); break; }
        if (!g.is_object() || !g.contains("ref") || !ref_ok(g["ref"])) { bad("group skipped, it needs a class"); continue; }
        if (aim && (names_a_player(g["ref"]) || names_a_player(g))) { bad("aim does not work on players"); continue; }
        json c = { { "engine", text_in(g, "engine", 16) }, { "ref", g["ref"] }, { "label", text_in(g, "label", 40) } };
        const std::string color = text_in(g, "color", 7);
        c["color"] = std::regex_match(color, std::regex("^#[0-9A-Fa-f]{6}$")) ? color : "#ff5a5a";
        for (const char* k : { "health", "health_max" })
            if (g.contains(k) && ((g[k].is_string() && g[k].get_ref<const std::string&>().size() <= 200) || ref_ok(g[k]))) c[k] = g[k];
        out.push_back(std::move(c));
    }
    return out;
}

bool clean_source(const json& s, json& out)
{
    if (!s.is_object()) return false;
    const std::string kind = text_in(s, "kind", 16);
    out = { { "kind", kind } };
    if (kind == "typed") {
        if (!s.contains("rows") || !s["rows"].is_array()) return false;
        json rows = json::array();
        for (auto& r : s["rows"]) {
            if (rows.size() >= 5000) break;
            if (!r.is_object() || !r.contains("value")) continue;
            const json& v = r["value"];
            if (!(v.is_string() && v.get_ref<const std::string&>().size() <= 256) && !(v.is_number() && std::isfinite(v.get<double>()))) continue;
            rows.push_back({ { "name", text_in(r, "name", 120) }, { "value", v } });
        }
        out["rows"] = std::move(rows);
        return true;
    }
    if (kind != "enum" && kind != "game" && kind != "objects") return false;
    if (!s.contains("ref") || !ref_ok(s["ref"])) return false;
    out["engine"] = text_in(s, "engine", 16);
    out["ref"] = s["ref"];
    for (const char* k : { "name", "value", "icon" })
        if (s.contains(k) && s[k].is_string()) out[k] = text_in(s, k, 200);
    return true;
}

// ---- the player's choices ----

std::mutex g_choice_mutex;  // one change at a time: read, edit, store
json& g_back = *new json;   // where the player was before the last teleport, guarded by it

template <class F> void edit_choices(F&& change)
{
    {
        std::lock_guard lock(g_choice_mutex);
        json c = features::choices();
        if (!c.is_object()) c = json::object();
        change(c);
        features::set_choices(c);
    }
    menu_touch();
}

json list_in(const json& c, const char* key)
{
    if (!c.is_object()) return json::array();
    auto v = c.find(key);
    return v != c.end() && v->is_array() ? *v : json::array();
}

json piece_choice(const json& c, const std::string& id)
{
    if (c.is_object() && c.contains("pieces") && c["pieces"].is_object() && c["pieces"].contains(id) && c["pieces"][id].is_object()) return c["pieces"][id];
    return json::object();
}

bool has(const json& list, const std::string& id)
{
    return std::any_of(list.begin(), list.end(), [&](const json& v) { return v == id; });
}

void drop_named(json& list, const std::string& name)
{
    std::erase_if(list.get_ref<json::array_t&>(), [&](const json& p) { return text_in(p, "name", 200) == name; });
}

// ---- notifications ----

struct Notice { std::string text, kind; ULONGLONG until; };
std::mutex g_notice_mutex;
std::deque<Notice>& g_notices = *new std::deque<Notice>;

// ---- lists and pictures, fetched off the drawing thread ----

struct List { json rows = json::array(); std::string note; bool asked = false, done = false; ULONGLONG at = 0; };
std::mutex g_fetch_mutex;
std::condition_variable g_fetch_wake;
std::map<std::string, List>& g_lists = *new std::map<std::string, List>;
std::map<std::string, std::string>& g_icon_names = *new std::map<std::string, std::string>;  // source+value -> "mem:N"
std::map<std::string, std::string>& g_icons = *new std::map<std::string, std::string>;       // "mem:N" -> png
std::deque<std::function<void()>>& g_jobs = *new std::deque<std::function<void()>>;
bool g_fetching = false;

// Call with g_fetch_mutex held.
void queue_job(std::function<void()> job)
{
    g_jobs.push_back(std::move(job));
    if (!g_fetching) {
        g_fetching = true;
        std::thread([] {
            for (;;) {
                std::function<void()> next;
                {
                    std::unique_lock lock(g_fetch_mutex);
                    g_fetch_wake.wait(lock, [] { return !g_jobs.empty(); });
                    next = std::move(g_jobs.front());
                    g_jobs.pop_front();
                }
                try {
                    next();
                } catch (const std::exception& e) {
                    log::debug("Menu", "List: {}", e.what());
                }
            }
        }).detach();
    }
    g_fetch_wake.notify_one();
}

void fetch_list(const std::string& key, const json& source)
{
    json rows = json::array();
    std::string note;
    try {
        for (int skip = 0; skip < 5000; skip += 200) {
            const json page = world::list_rows({ { "source", source }, { "skip", skip }, { "limit", 200 } });
            note = text_in(page, "note", 200);
            const json got = list_in(page, "rows");
            for (auto& r : got) rows.push_back(r);
            if (got.size() < 200) break;
        }
    } catch (const std::exception& e) {
        note = e.what();
    }
    {
        std::lock_guard lock(g_fetch_mutex);
        List& l = g_lists[key];
        l.rows = std::move(rows);
        l.note = std::move(note);
        l.asked = false;
        l.done = true;
        l.at = GetTickCount64();
    }
    menu_touch();
}

std::string source_key(const json& source) { return source.dump(-1, ' ', false, json::error_handler_t::replace); }

// The rows so far. A list that came back empty is asked for again after a few seconds.
List list_of(const json& source)
{
    const std::string key = source_key(source);
    std::lock_guard lock(g_fetch_mutex);
    List& l = g_lists[key];
    if (!l.asked && (!l.done || (l.rows.empty() && GetTickCount64() - l.at > 3000))) {
        l.asked = true;
        queue_job([key, source] { fetch_list(key, source); });
    }
    return l;
}

// ---- world sampling and aim ----

bool key_down(const hotkey::Key& k) { return k.valid() && (GetAsyncKeyState(k.vk) & 0x8000) && hotkey::game_focused(); }
bool (*g_key_down)(const hotkey::Key&) = key_down;

struct Aim { std::string id, key; bool hold = true; double radius = 120, smooth = 5, range = 100, height = .7; json look; std::vector<std::pair<int, json>> groups; };  // wanted index, class ref
std::mutex g_world_mutex;
std::vector<Aim>& g_aims = *new std::vector<Aim>;
json& g_wanted = *new json(json::array());
std::atomic<float> g_screen_w{ 0 }, g_screen_h{ 0 };  // 0 until something has been drawn

// The class named player, or built on one. Base names come from the engine; an unknown chain is asked again.
bool is_a_player(const json& ref)
{
    static std::map<std::string, std::pair<bool, ULONGLONG>> known;  // ref -> player?, when to ask again (0: never)
    auto [it, added] = known.try_emplace(source_key(ref), false, 0);
    if (!added && (!it->second.second || GetTickCount64() < it->second.second)) return it->second.first;
    bool player = names_a_player(ref);
    const json bases = player ? json() : world::class_bases(ref);
    if (bases.is_array())
        for (auto& b : bases) player |= b.is_string() && util::lower(b.get<std::string>()).find("player") != std::string::npos;
    it->second = { player, player || !bases.empty() ? 0 : GetTickCount64() + 5000 };
    return player;
}

int want_index(json& wanted, const json& g)
{
    json entry = { { "ref", g.value("ref", json::object()) } };
    if (const std::string engine = g.value("engine", ""); !engine.empty() && !entry["ref"].contains("engine")) entry["ref"]["engine"] = engine;
    for (const char* k : { "health", "health_max" })
        if (g.contains(k)) entry[k] = g[k];
    for (size_t i = 0; i < wanted.size(); i++)
        if (wanted[i] == entry) return (int)i;
    wanted.push_back(std::move(entry));
    return (int)wanted.size() - 1;
}

// Why a world piece cannot work in this game, "" when it can or Seer does not know yet.
std::string world_problem()
{
    static std::mutex m;
    static std::string note;
    static ULONGLONG at = 0;
    std::lock_guard lock(m);
    if (!at || GetTickCount64() - at > 2000) {
        at = GetTickCount64();
        try {
            const json s = world::status();
            note = s.value("supported", false) ? "" : text_in(s, "note", 200);
        } catch (const std::exception&) {
            note.clear();
        }
    }
    return note;
}

}

bool act_piece(const json& a);

namespace {

void save_spot(const json& a)
{
    std::string why;
    json spot = world::spot_here(why);
    if (!spot.is_object()) return menu::notify(why.empty() ? "Seer cannot tell where you are yet." : why, "bad");
    std::string told = "200 spots is the most. Remove one first.", kind = "bad";
    edit_choices([&](json& c) {
        json spots = list_in(c, "spots");
        if (spots.size() >= 200) return;
        std::string name = text_in(a, "name", 60);
        if (name.empty()) name = "Spot " + std::to_string(spots.size() + 1);
        spot["name"] = name;
        spots.push_back(spot);
        c["spots"] = spots;
        told = "Saved " + name, kind = "good";
    });
    menu::notify(told, kind);
}

void go_to(const json& spot)
{
    std::string why;
    const json here = world::spot_here(why);
    why.clear();
    if (!world::go(spot, why)) return menu::notify(why.empty() ? "Could not teleport." : why, "bad");
    std::lock_guard lock(g_choice_mutex);
    g_back = here;
}

void profile(const std::string& op, const std::string& name)
{
    if (name.empty()) return;
    if (op == "profile.save") {
        json set = json::object();
        for (auto& v : features::snapshot()) {
            if (v.is_action && v.inputs.empty()) continue;
            json inputs = json::array();
            for (auto& in : v.inputs) inputs.push_back(in.value("value", json()));
            set[v.id] = { { "on", v.enabled }, { "inputs", inputs } };
            if (v.has_value) set[v.id]["value"] = v.value;
        }
        std::string told = "20 profiles is the most. Remove one first.", kind = "bad";
        edit_choices([&](json& c) {
            json profiles = list_in(c, "profiles");
            drop_named(profiles, name);
            if (profiles.size() >= 20) return;
            profiles.push_back({ { "name", name }, { "features", set } });
            c["profiles"] = profiles;
            told = "Saved " + name, kind = "good";
        });
        return menu::notify(told, kind);
    }
    if (op == "profile.remove") {
        return edit_choices([&](json& c) {
            json profiles = list_in(c, "profiles");
            drop_named(profiles, name);
            c["profiles"] = profiles;
        });
    }
    json set;
    for (auto& p : list_in(features::choices(), "profiles"))
        if (text_in(p, "name", 200) == name) set = p.value("features", json::object());
    if (op != "profile.load" || !set.is_object()) return;
    // The player file can be edited by hand, so every type is checked. set_value and set_input check the rest.
    for (auto& v : features::snapshot()) {
        if (!set.contains(v.id) || !set[v.id].is_object()) continue;
        const json& s = set[v.id];
        if (v.has_value && s.contains("value") && s["value"].is_number()) features::set_value(v.id, s["value"].get<double>());
        const json inputs = list_in(s, "inputs");
        for (size_t i = 0; i < v.inputs.size() && i < inputs.size(); i++) features::set_input(v.id, (int)i, inputs[i]);
        if (!v.is_action && s.contains("on") && s["on"].is_boolean() && s["on"] != v.enabled) features::set_enabled(v.id, s["on"].get<bool>());
    }
    menu::notify("Loaded " + name, "good");
}

void grid_run(const json& a)
{
    if (!a.value("row", json()).is_number_integer()) return;
    const std::string key = text_in(a, "item", 32);
    const int row = a["row"].get<int>();
    const json layout = menu::layout();
    size_t t = 0, i = 0;
    if (std::sscanf(key.c_str(), "%zu/%zu", &t, &i) != 2 || t >= layout.at("tabs").size() || i >= layout["tabs"][t]["items"].size()) return;
    const json item = layout["tabs"][t]["items"][i];
    if (item.value("type", "") != "grid") return;
    const List list = list_of(item["source"]);
    // A list can change between showing and clicking, so a name that was sent has to match.
    if (row < 0 || row >= (int)list.rows.size() || (a.contains("name") && a["name"] != list.rows[row].value("name", json())))
        return menu::notify("The list changed. Pick again.", "bad");
    const std::string name = text_in(list.rows[row], "name", 60);
    if (features::run_with(item.value("feature", ""), item.value("input", 0), list.rows[row].value("value", json())))
        menu::notify(name.empty() ? "Done" : name, "good");
    else
        menu::notify("Could not use " + (name.empty() ? std::string("that row") : name), "bad");
}

json simple_row(const std::string& id, const std::string& text)
{
    return { { "type", "feature" }, { "id", id }, { "text", text }, { "style", "" }, { "tip", "" }, { "help", "" }, { "enabled", false },
             { "available", true }, { "reason", "" }, { "hasValue", false }, { "value", 0 }, { "min", 0 }, { "max", 0 }, { "step", 1 },
             { "hotkey", "" }, { "isAction", true }, { "group", "" }, { "button", true }, { "control", "none" },
             { "choices", json::array() }, { "inputs", json::array() } };
}

std::map<std::string, int> g_simple_pick;  // grid key -> row picked in a fallback menu, guarded by g_choice_mutex

// The fallback menus only know feature rows, so their clicks arrive with these made up ids.
bool act_simple(const std::string& op, const std::string& id, const json& a)
{
    if (id.starts_with("grid:")) {
        const std::string key = id.substr(5);
        std::unique_lock lock(g_choice_mutex);
        if (op == "value" && a.contains("value") && a["value"].is_number()) {
            g_simple_pick[key] = (int)std::clamp(a["value"].get<double>(), 0.0, 5000.0);
            lock.unlock();
            menu_touch();
        } else if (op == "trigger") {
            const int row = g_simple_pick[key];
            lock.unlock();
            grid_run({ { "item", key }, { "row", row } });  // the dropdown shows the same list
        }
        return true;
    }
    if (id.starts_with("script:")) {
        const char* key = op == "enabled" ? "on" : "value";
        if (op == "enabled" || op == "value" || op == "trigger") script::act(id.substr(7), a.contains(key) ? a[key] : json());
        return true;
    }
    if (op != "trigger") return id.starts_with("spot:") || id.starts_with("profile:");
    if (id == "spot:add") save_spot(json::object());
    else if (id == "spot:back") act_piece({ { "op", "spot.back" } });
    else if (id.starts_with("spot:")) act_piece({ { "op", "spot.go" }, { "index", std::atoi(id.c_str() + 5) } });
    else if (id == "profile:save") profile("profile.save", "Saved settings");
    else if (id.starts_with("profile:")) profile("profile.load", id.substr(8));
    else return false;
    return true;
}

}

json simple_menu(const json& m)
{
    json out = m;
    if (!out.is_object() || !out.contains("tabs") || out["tabs"].empty()) return out;
    bool told = false;
    for (auto& tab : out["tabs"]) {
        json items = json::array();
        for (auto& it : tab["items"]) {
            const std::string type = it.value("type", "");
            if (type == "grid") {
                json row = simple_row("grid:" + it.value("key", ""), it.value("title", "").empty() ? "Use" : it.value("title", ""));
                row["control"] = "dropdown";
                json choices = json::array();
                for (auto& r : list_in(it, "rows")) {
                    if (choices.size() >= 200) break;  // shortcut: a fallback dropdown holds 200; Seer's own menu searches them all
                    choices.push_back({ { "name", r.value("name", "") }, { "value", choices.size() } });
                }
                row["choices"] = std::move(choices);
                {
                    std::lock_guard lock(g_choice_mutex);
                    row["value"] = g_simple_pick[it.value("key", "")];
                }
                row["available"] = it.value("available", true);
                row["reason"] = it.value("reason", "");
                items.push_back(std::move(row));
            } else if (type == "spots") {
                if (!it.value("available", true)) {
                    items.push_back({ { "type", "text" }, { "text", it.value("reason", "") } });
                    continue;
                }
                items.push_back(simple_row("spot:add", "Save this spot"));
                if (it.value("back", false)) items.push_back(simple_row("spot:back", "Go back"));
                for (auto& s : list_in(it, "spots")) items.push_back(simple_row("spot:" + std::to_string(s.value("index", 0)), "Go to " + s.value("name", "")));
            } else if (type == "aim") {
                json row = simple_row(it.value("id", ""), it.value("title", "").empty() ? "Aim assist" : it.value("title", ""));
                row["isAction"] = row["button"] = false;
                row["enabled"] = it.value("on", false);
                row["available"] = it.value("available", true);
                row["reason"] = it.value("reason", "");
                items.push_back(std::move(row));
            } else if (type == "esp" || type == "radar") {
                if (!told) items.push_back({ { "type", "text" }, { "text", "ESP and radar need Seer's own menu, which this game does not support." } });
                told = true;
            } else {
                items.push_back(it);
            }
        }
        tab["items"] = std::move(items);
    }
    json page = json::array({ simple_row("profile:save", "Save these settings") });
    for (auto& n : list_in(m, "profiles"))
        if (n.is_string()) page.push_back(simple_row("profile:" + n.get<std::string>(), "Load " + n.get<std::string>()));
    out["tabs"].push_back({ { "name", "Profiles" }, { "icon", "" }, { "items", std::move(page) } });
    return out;
}

bool clean_piece(const json& in, const std::string& type, json& item, const Bad& bad)
{
    item["title"] = text_in(in, "title", 60);
    if (type == "spots") return true;
    if (type == "grid") {
        json source;
        const std::string feature = text_in(in, "feature", 64);
        if (feature.empty() || !in.contains("source") || !clean_source(in["source"], source)) {
            bad("grid needs a feature and a list");
            return false;
        }
        item["feature"] = feature;
        item["input"] = (int)number_in(in, "input", 0, 0, 15, bad);
        item["columns"] = (int)number_in(in, "columns", 3, 1, 4, bad);
        item["source"] = std::move(source);
        return true;
    }
    item["id"] = text_in(in, "id", 64);
    if (item["id"] == "") item["id"] = type;
    if (type == "radar") {
        item["esp"] = text_in(in, "esp", 64);
        const std::string corner = text_in(in, "corner", 2, "tr");
        item["corner"] = corner == "tl" || corner == "tr" || corner == "bl" || corner == "br" ? corner : "tr";
        item["size"] = (int)number_in(in, "size", 180, 80, 320, bad);
        item["range"] = number_in(in, "range", 50, 1, 100000, bad);
        return true;
    }
    item["range"] = number_in(in, "range", 100, 1, 100000, bad);
    if (type == "esp") {
        item["groups"] = clean_groups(in, false, bad);
        const json show = in.value("show", json::object());
        json s;
        for (const char* k : { "box", "name", "distance", "health", "line" })
            s[k] = show.is_object() && show.contains(k) && show[k].is_boolean() ? show[k].get<bool>() : std::string(k) != "line";
        item["show"] = s;
        return true;
    }
    item["groups"] = clean_groups(in, true, bad);
    std::string key = text_in(in, "key", 32, "MouseRight");
    if (!hotkey::parse(key).valid()) {
        bad("aim key " + key + " is not a key, using MouseRight");
        key = "MouseRight";
    }
    item["key"] = key;
    item["mode"] = text_in(in, "mode", 8) == "toggle" ? "toggle" : "hold";
    item["radius"] = number_in(in, "radius", 120, 10, 2000, bad);
    item["smooth"] = number_in(in, "smooth", 5, 1, 30, bad);
    item["height"] = number_in(in, "height", .7, 0, 1, bad);
    if (in.contains("look") && ref_ok(in["look"])) item["look"] = in["look"];
    return true;
}

// A script in the menu becomes its switch and the controls it made, drawn like any feature.
void resolve_scripts(json& drawn)
{
    const auto made = script::latest_rows();
    for (json& tab : drawn["tabs"]) {
        json items = json::array();
        for (json& it : tab["items"]) {
            if (it.value("type", "") != "script") {
                items.push_back(std::move(it));
                continue;
            }
            for (const json& r : *made) {
                const std::string id = r.value("id", ""), kind = r.value("kind", "");
                if (id.substr(id.find(':') + 1) != it.value("id", "")) continue;
                json row = simple_row("script:" + id, r.value("title", ""));
                if (kind != "button") row["isAction"] = row["button"] = false;
                if (kind == "script" || kind == "toggle") row["enabled"] = r.value("on", false);
                if (kind == "slider") {
                    const double low = r.value("min", 0.0), high = r.value("max", 1.0);
                    row["hasValue"] = true, row["control"] = "slider", row["bare"] = true;
                    row["value"] = r.value("value", low), row["min"] = low, row["max"] = high, row["step"] = high - low > 10 ? 1.0 : (high - low) / 100;
                }
                items.push_back(std::move(row));
            }
        }
        tab["items"] = std::move(items);
    }
}

void resolve_pieces(json& drawn, bool sample)
{
    if (drawn.contains("tabs")) resolve_scripts(drawn);
    const json c = features::choices();
    const json favorites = list_in(c, "favorites"), pinned = list_in(c, "pinned");
    const auto views = features::snapshot();
    json wanted = json::array();
    std::vector<Aim> aims;
    std::map<std::string, json> esps;  // id -> groups
    std::vector<json*> radars;

    auto tabs = drawn.find("tabs");
    for (size_t t = 0; tabs != drawn.end() && t < tabs->size(); t++) {
        for (json& it : (*tabs)[t]["items"]) {
            const std::string type = it.value("type", "");
            if (type == "feature") {
                const std::string id = it.value("id", "");
                // Only there when true, so plain menus resolve as they always did.
                if (has(favorites, id)) it["favorite"] = true;
                if (has(pinned, id)) it["pinned"] = true;
                auto v = std::find_if(views.begin(), views.end(), [&](auto& x) { return x.id == id; });
                if (v != views.end() && v->ask) it["ask"] = true;
            } else if (type == "grid") {
                auto v = std::find_if(views.begin(), views.end(), [&](auto& x) { return x.id == it.value("feature", ""); });
                const bool found = v != views.end();
                it["available"] = found && v->available;
                it["reason"] = found ? v->reason : "Its feature was deleted.";
                it["ask"] = found && v->ask;
                json others = json::array();
                for (size_t i = 0; found && i < v->inputs.size(); i++)
                    if ((int)i != it.value("input", 0)) {
                        json in = v->inputs[i];
                        in["index"] = i;
                        others.push_back(std::move(in));
                    }
                it["inputs"] = std::move(others);
                List list = list_of(it["source"]);
                it["total"] = list.rows.size();
                it["rows"] = std::move(list.rows);  // shortcut: up to 5000 rows copied per publish
                it["note"] = !list.done ? "Reading the list..." : list.note;
            } else if (type == "spots") {
                json spots = json::array();
                int index = 0;
                for (auto& s : list_in(c, "spots"))
                    spots.push_back({ { "index", index++ }, { "name", text_in(s, "name", 60) }, { "map", text_in(s, "map", 200) } });
                it["spots"] = std::move(spots);
                const std::string problem = world_problem();
                it["available"] = problem.empty();
                it["reason"] = problem;
                std::lock_guard lock(g_choice_mutex);
                it["back"] = g_back.is_object();
            } else if (type == "esp" || type == "radar" || type == "aim") {
                const json mine = piece_choice(c, it.value("id", ""));
                const bool on = mine.contains("on") && mine["on"] == true;
                const std::string problem = world_problem();
                it["on"] = on;
                if (mine.contains("range") && mine["range"].is_number()) it["range"] = std::clamp(mine["range"].get<double>(), 1.0, 100000.0);
                it["available"] = problem.empty();
                it["reason"] = problem;
                if (type == "radar") {
                    radars.push_back(&it);
                } else if (type == "esp") {
                    if (on)
                        for (auto& g : it["groups"]) g["index"] = want_index(wanted, g);
                    esps[it.value("id", "")] = it["groups"];
                } else if (on) {
                    Aim a{ it.value("id", ""), it.value("key", ""), it.value("mode", "") != "toggle", it.value("radius", 120.0), it.value("smooth", 5.0),
                           it.value("range", 100.0), it.value("height", .7), it.value("look", json()) };
                    for (auto& g : it["groups"]) {
                        const int index = want_index(wanted, g);
                        a.groups.push_back({ index, wanted[index]["ref"] });
                    }
                    aims.push_back(std::move(a));
                }
            }
        }
    }
    for (json* r : radars) {
        auto e = esps.find(r->value("esp", ""));
        if (e == esps.end()) continue;
        json groups = e->second;
        if ((*r)["on"].get<bool>())
            for (auto& g : groups) g["index"] = want_index(wanted, g);
        (*r)["groups"] = std::move(groups);
    }

    json names = json::array();
    for (auto& p : list_in(c, "profiles")) names.push_back(text_in(p, "name", 40));
    if (!names.empty()) drawn["profiles"] = std::move(names);
    if (c.is_object() && c.contains("notify") && c["notify"] == false) drawn["notifications"] = false;
    if (json n = notices(); !n.empty()) drawn["notices"] = std::move(n);

    if (!sample) return;
    bool changed;
    {
        std::lock_guard lock(g_world_mutex);
        g_aims = std::move(aims);
        changed = g_wanted != wanted;
        if (changed) g_wanted = wanted;
    }
    // Spots need no sampling: they ask when used.
    if (changed) world::want(wanted);
}

bool act_piece(const json& a)
{
    const std::string op = text_in(a, "op", 32), id = text_in(a, "id", 64);
    const bool on = a.contains("on") && a["on"] == true;
    if (id.find(':') != std::string::npos && (op == "trigger" || op == "value" || op == "enabled") && act_simple(op, id, a)) return true;
    if (op == "favorite" || op == "pin") {
        const char* key = op == "pin" ? "pinned" : "favorites";
        edit_choices([&](json& c) {
            json list = list_in(c, key);
            std::erase_if(list.get_ref<json::array_t&>(), [&](const json& v) { return v == id; });
            if (on && !id.empty() && list.size() < 200) list.push_back(id);
            c[key] = list;
        });
    } else if (op == "spot.add") {
        save_spot(a);
    } else if (op == "spot.go" || op == "spot.remove") {
        if (!a.value("index", json()).is_number_integer()) return true;
        const int index = a["index"].get<int>();
        const json spots = list_in(features::choices(), "spots");
        if (index < 0 || index >= (int)spots.size()) return true;
        if (op == "spot.go") go_to(spots[index]);
        else edit_choices([&](json& c) {
            json left = list_in(c, "spots");
            if (index < (int)left.size()) left.erase(left.begin() + index);
            c["spots"] = left;
        });
        menu_touch();
    } else if (op == "spot.back") {
        json back;
        {
            std::lock_guard lock(g_choice_mutex);
            back = g_back;
        }
        if (back.is_object()) go_to(back);
        menu_touch();
    } else if (op.starts_with("profile.")) {
        profile(op, text_in(a, "name", 40));
    } else if (op == "grid.run") {
        grid_run(a);
    } else if (op == "notifications") {
        edit_choices([&](json& c) { c["notify"] = on; });
    } else if (op == "enabled" || op == "value") {
        // ESP, radar and aim use the feature operations with their own id.
        bool piece = false;
        const json layout = menu::layout();
        for (auto& tab : layout.value("tabs", json::array()))
            for (auto& it : tab["items"]) {
                const std::string type = it.value("type", "");
                piece |= (type == "esp" || type == "radar" || type == "aim") && it.value("id", "") == id;
            }
        if (!piece) return false;
        edit_choices([&](json& c) {
            if (!c.contains("pieces") || !c["pieces"].is_object()) c["pieces"] = json::object();
            json mine = piece_choice(c, id);
            if (op == "enabled") mine["on"] = on;
            else if (a.contains("value") && a["value"].is_number() && std::isfinite(a["value"].get<double>()))
                mine["range"] = std::clamp(a["value"].get<double>(), 1.0, 100000.0);
            c["pieces"][id] = mine;
        });
    } else {
        return false;
    }
    return true;
}

json notices()
{
    std::lock_guard lock(g_notice_mutex);
    json out = json::array();
    const ULONGLONG now = GetTickCount64();
    for (auto& n : g_notices)
        if (n.until > now) out.push_back({ { "text", n.text }, { "kind", n.kind } });
    return out;
}

bool notices_expired()
{
    std::lock_guard lock(g_notice_mutex);
    const size_t before = g_notices.size();
    const ULONGLONG now = GetTickCount64();
    while (!g_notices.empty() && g_notices.front().until <= now) g_notices.pop_front();
    return g_notices.size() != before;
}

void set_screen(float w, float h) { g_screen_w = w, g_screen_h = h; }
void set_aim_keys(bool (*down)(const hotkey::Key&)) { g_key_down = down ? down : key_down; }

void aim_tick()
{
    static std::map<std::string, hotkey::Watch> watches;
    static std::map<std::string, bool> toggled;
    static std::string told;
    std::vector<Aim> aims;
    {
        std::lock_guard lock(g_world_mutex);
        aims = g_aims;
    }
    // Never with other players around. Asked before the first turn, then at least every 2 seconds.
    static ULONGLONG others_at = 0;
    static int others = -1;
    if (aims.empty()) {
        others_at = 0;
        return;
    }
    if (!others_at || GetTickCount64() - others_at >= 1000) {
        others_at = GetTickCount64();
        others = world::others();
    }
    if (others > 0) {
        {
            std::lock_guard lock(g_world_mutex);
            g_aims.clear();
        }
        others_at = 0;
        for (auto& a : aims) act_piece({ { "op", "enabled" }, { "id", a.id }, { "on", false } });
        menu::notify("Aim assist is off while other players are connected.", "bad");
        return;
    }
    for (auto& a : aims) {
        const hotkey::Key key = hotkey::parse(a.key);
        const bool down = g_key_down(key);
        if (watches[a.id].step(down)) toggled[a.id] = !toggled[a.id];
        const bool held = down && !hotkey::typing();
        // An open menu means no aim: the mouse is the menu's.
        if (menu::visible() || !(a.hold ? held : toggled[a.id])) continue;
        const auto frame = world::latest();
        if (!frame || !frame->camera.ok) continue;
        const double w = g_screen_w, h = g_screen_h;
        if (w <= 0 || h <= 0) continue;
        std::vector<int> groups;
        for (auto& [index, ref] : a.groups) {
            if (!is_a_player(ref)) groups.push_back(index);
            else if (told != "player") told = "player", menu::notify("Aim assist does not work on players.", "bad");
        }
        double best = a.radius * a.radius, target[3]{};
        bool found = false;
        for (auto& thing : frame->things) {
            if (std::find(groups.begin(), groups.end(), thing.group) == groups.end() || thing.health == 0) continue;
            double point[3], x, y, far2 = 0;
            const double* from = frame->has_player ? frame->player : frame->camera.pos;
            for (int i = 0; i < 3; i++) {
                point[i] = thing.pos[i] + frame->up[i] * thing.height * (a.height - .5);
                far2 += (thing.pos[i] - from[i]) * (thing.pos[i] - from[i]);
            }
            if (std::sqrt(far2) / std::max(1e-9, frame->units_per_meter) > a.range) continue;
            if (!world::project(frame->camera, w, h, point, x, y)) continue;
            const double d = (x - w / 2) * (x - w / 2) + (y - h / 2) * (y - h / 2);
            if (d > best) continue;
            best = d, found = true;
            std::copy(point, point + 3, target);
        }
        if (!found) continue;
        std::string why;
        if (!world::aim(target, a.smooth, why, a.look) && !why.empty() && why != told) {
            told = why;
            menu::notify(why, "bad");
        }
        break;
    }
}

std::string icon_name(const json& source, const json& value)
{
    const std::string key = source_key(source) + source_key(value);
    std::lock_guard lock(g_fetch_mutex);
    auto it = g_icon_names.find(key);
    if (it == g_icon_names.end()) {
        // shortcut: 512 pictures a session, then names only. Drop the oldest if a menu needs more.
        if (g_icon_names.size() >= 512) return "";
        it = g_icon_names.emplace(key, "mem:" + std::to_string(g_icon_names.size())).first;
        queue_job([name = it->second, source, value] {
            const json r = world::list_icon({ { "source", source }, { "value", value } });
            if (!r.is_object() || !r.contains("png") || !r["png"].is_string() || r["png"].get_ref<const std::string&>().size() > 400000) return;
            std::string bytes = base64_decode(r["png"].get<std::string>());
            {
                std::lock_guard lock(g_fetch_mutex);
                g_icons[name] = std::move(bytes);
            }
            menu_touch();
        });
    }
    return g_icons.count(it->second) ? it->second : "";
}

std::string icon_bytes(const std::string& name)
{
    std::lock_guard lock(g_fetch_mutex);
    auto it = g_icons.find(name);
    return it == g_icons.end() ? std::string() : it->second;
}

}

void menu::notify(const std::string& text, const std::string& kind)
{
    // Callers may hold the features lock; choices() takes it again, so it has to be recursive (it is).
    const json c = features::choices();
    if (text.empty() || (c.is_object() && c.contains("notify") && c["notify"] == false)) return;
    {
        std::lock_guard lock(self::g_notice_mutex);
        self::g_notices.push_back({ util::cut(text, 120), kind, GetTickCount64() + 3000 });
        while (self::g_notices.size() > 4) self::g_notices.pop_front();
    }
    self::menu_touch();
}

}
