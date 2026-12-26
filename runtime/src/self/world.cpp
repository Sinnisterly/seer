// See loathe/world.hpp. One thread samples while something is wanted; each sample is an
// engine call that hops to the game's thread, so the camera follows the game's frames.
#include "loathe/world.hpp"
#include "loathe/engine.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

namespace loathe::world {

namespace {

constexpr double kLimit = 1e9;  // further than any level; anything past it is a bad read
constexpr size_t kMaxThings = 200, kMaxRows = 5000;

std::mutex g_mutex;  // never held across an engine call
// Never destroyed: at process exit the sampling thread is already gone, and destroying these then crashes or hangs.
std::condition_variable& g_wake = *new std::condition_variable;
json g_groups = json::array();
std::shared_ptr<const Frame> g_frame = std::make_shared<Frame>();
std::thread& g_thread = *new std::thread;
bool g_quit = false;

double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

bool point(const json& v, double out[3])
{
    if (!v.is_array() || v.size() != 3) return false;
    for (int i = 0; i < 3; i++) {
        if (!v[i].is_number()) return false;
        out[i] = v[i].get<double>();
        if (!std::isfinite(out[i]) || std::fabs(out[i]) > kLimit) return false;
    }
    return true;
}

std::string text(const json& o, const char* key)
{
    auto it = o.is_object() ? o.find(key) : o.end();
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

double number(const json& o, const char* key, double fallback)
{
    auto it = o.is_object() ? o.find(key) : o.end();
    return it != o.end() && it->is_number() ? it->get<double>() : fallback;
}

Engine* engine_named(const json& source)
{
    const std::string id = text(source, "engine");
    return id.empty() ? engines::primary() : engines::get(id);
}

// The player, map and scale parts of a frame.
void read_player(Engine& e, Frame& f)
{
    const json p = e.world_player();
    if (!p.is_object()) return;
    f.has_player = p.contains("pos") && point(p["pos"], f.player);
    f.flat = p.value("flat", false);
    f.units_per_meter = number(p, "units_per_meter", 1);
    if (auto note = text(p, "note"); !note.empty()) f.note = note;
    double up[3];
    if (p.contains("up") && point(p["up"], up)) std::copy(up, up + 3, f.up);
}

void read_things(Engine& e, const json& groups, Frame& f)
{
    f.things.clear();
    const json r = e.world_things(groups);
    if (!r.is_object()) return;
    if (auto note = text(r, "note"); !note.empty()) f.note = note;
    const json cost = r.value("cost", json());
    f.cost_read = number(cost, "read", 0);
    f.cost_refresh = number(cost, "refresh", 0);
    auto it = r.find("things");
    if (it == r.end() || !it->is_array()) return;
    for (const json& t : *it) {
        if (f.things.size() >= kMaxThings) break;
        Thing out;
        if (!t.is_object() || !t.contains("pos") || !point(t["pos"], out.pos)) continue;
        out.key = (uint64_t)number(t, "key", 0);
        out.group = (int)number(t, "group", 0);
        out.height = number(t, "height", 0);
        out.health = (float)number(t, "health", -1);
        out.health_max = (float)number(t, "health_max", -1);
        out.name = text(t, "name");
        f.things.push_back(std::move(out));
    }
}

void publish(const Frame& f)
{
    auto next = std::make_shared<const Frame>(f);
    std::lock_guard lock(g_mutex);
    g_frame = std::move(next);
}

void sample()
{
    using clock = std::chrono::steady_clock;
    Frame f;
    clock::time_point slow{};
    for (;;) {
        json groups;
        {
            std::unique_lock lock(g_mutex);
            if (g_groups.empty()) {
                g_frame = std::make_shared<Frame>();
                g_wake.wait(lock, [] { return g_quit || !g_groups.empty(); });
                slow = {};
            }
            if (g_quit) return;
            groups = g_groups;
        }
        try {
            Engine* e = engines::primary();
            if (e && e->ready()) {
                f.camera = {};
                f.camera.ok = e->world_camera(f.camera) && f.camera.ok;
                if (clock::now() - slow >= std::chrono::milliseconds(100)) {
                    slow = clock::now();
                    f.note.clear();
                    read_player(*e, f);
                    read_things(*e, groups, f);
                }
                f.id++;
                publish(f);
            }
        } catch (const std::exception&) {
            // A busy or closing game drops this sample, not the thread.
        }
        std::unique_lock lock(g_mutex);
        // shortcut: camera is polled about 100 times a second instead of hooking each engine's frame.
        g_wake.wait_for(lock, std::chrono::milliseconds(f.camera.ok ? 8 : 100), [] { return g_quit; });
    }
}

json vec(const double v[3]) { return { v[0], v[1], v[2] }; }

json to_json(const Frame& f)
{
    const Camera& c = f.camera;
    json things = json::array();
    for (const Thing& t : f.things) {
        json o{ { "key", t.key }, { "group", t.group }, { "pos", vec(t.pos) }, { "height", t.height }, { "name", t.name } };
        if (t.health >= 0) o["health"] = t.health;
        if (t.health_max >= 0) o["health_max"] = t.health_max;
        things.push_back(std::move(o));
    }
    return { { "id", f.id },
             { "camera", { { "ok", c.ok }, { "pos", vec(c.pos) }, { "right", vec(c.right) }, { "up", vec(c.up) }, { "forward", vec(c.forward) },
                           { "fov_y", c.fov_y }, { "ortho", c.ortho }, { "ortho_height", c.ortho_height } } },
             { "player", f.has_player ? vec(f.player) : json(nullptr) },
             { "units_per_meter", f.units_per_meter }, { "up", vec(f.up) }, { "flat", f.flat }, { "things", std::move(things) }, { "note", f.note },
             { "cost", { { "read", f.cost_read }, { "refresh", f.cost_refresh } } } };
}

// ---- other players ----

std::mutex g_others_mutex;
int g_others = -1;
std::chrono::steady_clock::time_point g_others_at{};  // zero: not asked yet

// ---- lists ----

std::mutex g_lists_mutex;
std::map<std::string, json> g_lists;  // source -> {rows, note}, kept until a refresh
std::map<std::string, json> g_icons;  // source and value -> {png}

bool value_ok(const json& v)
{
    if (v.is_number() || v.is_string()) return true;
    return v.is_object() && v.size() == 1 && v.contains("object") && v["object"].is_number_integer();
}

// Keeps what a list may hold, whatever the source gave.
json clean_rows(const json& rows)
{
    json out = json::array();
    if (!rows.is_array()) return out;
    for (const json& r : rows) {
        if (out.size() >= kMaxRows) break;
        if (!r.is_object() || !r.contains("value") || !value_ok(r["value"])) continue;
        std::string name = text(r, "name");
        if (name.empty()) name = r["value"].is_string() ? r["value"].get<std::string>() : r["value"].dump();
        json row{ { "name", std::move(name) }, { "value", r["value"] } };
        if (r.contains("icon") && r["icon"].is_boolean()) row["icon"] = r["icon"];
        out.push_back(std::move(row));
    }
    return out;
}

std::string lower(std::string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

}

void want(json groups)
{
    if (!groups.is_array()) groups = json::array();
    std::lock_guard lock(g_mutex);
    if (g_quit) return;
    g_groups = std::move(groups);
    if (g_groups.empty()) g_frame = std::make_shared<Frame>();
    else if (!g_thread.joinable()) g_thread = std::thread(sample);
    g_wake.notify_all();
}

std::shared_ptr<const Frame> latest()
{
    std::lock_guard lock(g_mutex);
    return g_frame;
}

void stop()
{
    std::thread t;
    {
        std::lock_guard lock(g_mutex);
        g_quit = true;
        g_groups = json::array();
        t = std::move(g_thread);
    }
    g_wake.notify_all();
    if (t.joinable()) t.join();
    std::lock_guard lock(g_mutex);
    g_quit = false;
    g_frame = std::make_shared<Frame>();
    std::lock_guard lists(g_lists_mutex);
    g_lists.clear();
    g_icons.clear();
    std::lock_guard others(g_others_mutex);
    g_others_at = {};
}

bool project(const Camera& c, double w, double h, const double p[3], double& x, double& y)
{
    if (!c.ok || !(w > 0) || !(h > 0)) return false;
    const double d[3]{ p[0] - c.pos[0], p[1] - c.pos[1], p[2] - c.pos[2] };
    const double z = dot(d, c.forward);
    double half;  // half the height of the view at the point's depth
    if (c.ortho) {
        if (!(z >= 0)) return false;
        half = c.ortho_height / 2;
    } else {
        if (!(z > 1e-6)) return false;
        half = z * std::tan(c.fov_y * 3.14159265358979323846 / 360);
    }
    if (!(half > 0)) return false;
    x = (dot(d, c.right) / (half * w / h) + 1) * w / 2;
    y = (1 - dot(d, c.up) / half) * h / 2;
    return std::isfinite(x) && std::isfinite(y);
}

json spot_here(std::string& why)
{
    Engine* e = engines::primary();
    const json p = e ? e->world_player() : json(nullptr);
    double pos[3];
    if (p.is_object() && p.contains("pos") && point(p["pos"], pos)) return { { "pos", vec(pos) }, { "map", text(p, "map") } };
    why = text(p, "note");
    if (why.empty()) why = "Seer cannot find where the player is in this game.";
    return nullptr;
}

bool go(const json& spot, std::string& why)
{
    double pos[3];
    if (!spot.is_object() || !spot.contains("pos") || !point(spot["pos"], pos)) {
        why = "That spot is not a valid place.";
        return false;
    }
    const json here = spot_here(why);
    if (here.is_null()) return false;
    const std::string map = text(spot, "map");
    if (map != text(here, "map")) {
        why = "That spot was saved in another map (" + map + ").";
        return false;
    }
    Engine* e = engines::primary();
    return e && e->world_move(pos, why);
}

bool aim(const double target[3], double smooth, std::string& why, const json& look)
{
    for (int i = 0; i < 3; i++)
        if (!std::isfinite(target[i]) || std::fabs(target[i]) > kLimit) {
            why = "That target is not a valid place.";
            return false;
        }
    Engine* e = engines::primary();
    if (!e) {
        why = "Seer has not found the game yet.";
        return false;
    }
    return e->world_look(target, std::isfinite(smooth) ? std::clamp(smooth, 1.0, 30.0) : 1.0, look, why);
}

int others()
{
    std::lock_guard lock(g_others_mutex);
    const auto now = std::chrono::steady_clock::now();
    if (g_others_at != std::chrono::steady_clock::time_point{} && now - g_others_at < std::chrono::seconds(1)) return g_others;
    try {
        Engine* e = engines::primary();
        if (!e || !e->ready()) return -1;  // not cached: the game is still being found
        g_others = std::max(e->world_others(), -1);
    } catch (...) {
        g_others = -1;
    }
    g_others_at = now;
    return g_others;
}

json class_bases(const json& ref)
{
    try {
        Engine* e = ref.is_object() ? engine_named(ref) : nullptr;
        json r = e ? e->class_bases(ref) : json();
        return r.is_array() ? r : json::array();
    } catch (const std::exception&) {
        return json::array();
    }
}

json status()
{
    json out{ { "supported", false }, { "camera", false }, { "player", false }, { "note", "" } };
    Engine* e = engines::primary();
    if (!e || !e->ready()) {
        out["note"] = "Seer is still finding the game.";
        return out;
    }
    const json p = e->world_player();
    if (!p.is_object()) {
        out["note"] = "Seer cannot tell where things are in " + e->label() + " games.";
        return out;
    }
    Camera c;
    double pos[3];
    out["supported"] = true;
    out["camera"] = e->world_camera(c) && c.ok;
    out["player"] = p.contains("pos") && point(p["pos"], pos);
    out["note"] = text(p, "note");
    if (p.contains("look")) out["look"] = p["look"];
    return out;
}

json preview(const json& groups)
{
    Frame f;
    Engine* e = engines::primary();
    if (!e || !e->ready()) {
        f.note = "Seer is still finding the game.";
        return to_json(f);
    }
    f.camera.ok = e->world_camera(f.camera) && f.camera.ok;
    read_player(*e, f);
    if (groups.is_array() && !groups.empty()) read_things(*e, groups, f);
    if (f.note.empty() && !f.camera.ok) f.note = "Seer cannot see the game's camera right now.";
    return to_json(f);
}

json list_rows(const json& args)
{
    const json source = args.is_object() ? args.value("source", json()) : json();
    const std::string kind = text(source, "kind");
    json list;
    if (kind == "typed") {
        list = { { "rows", clean_rows(source.value("rows", json())) }, { "note", "" } };
    } else if (kind == "enum" || kind == "game" || kind == "objects") {
        if (text(source, "ref").empty() && !(source.contains("ref") && source["ref"].is_object()))
            return { { "rows", json::array() }, { "total", 0 }, { "note", "Choose what this list reads from." } };
        const std::string key = source.dump();
        const bool refresh = args.contains("refresh") && args["refresh"] == true;
        {
            std::lock_guard lock(g_lists_mutex);
            if (refresh) g_icons.clear();
            if (auto it = g_lists.find(key); !refresh && it != g_lists.end()) list = it->second;
        }
        if (list.is_null()) {
            Engine* e = engine_named(source);
            const json r = e ? e->rows({ { "source", source } }) : json();
            std::string note = text(r, "note");
            if (!r.is_object()) note = "This game engine cannot make that list.";
            list = { { "rows", clean_rows(r.is_object() ? r.value("rows", json()) : json()) }, { "note", note } };
            // An empty answer is often just too early (still on the title screen), so it is asked again.
            if (!list["rows"].empty()) {
                std::lock_guard lock(g_lists_mutex);
                if (g_lists.size() >= 64) g_lists.clear();
                g_lists[key] = list;
            }
        }
    } else {
        return { { "rows", json::array() }, { "total", 0 }, { "note", "That kind of list is not known." } };
    }

    const std::string search = lower(text(args, "search"));
    const auto skip = (size_t)std::clamp(number(args, "skip", 0), 0.0, (double)kMaxRows);
    const auto limit = (size_t)std::clamp(number(args, "limit", 200), 0.0, 200.0);
    json rows = json::array();
    size_t total = 0, index = 0;
    for (const json& r : list["rows"]) {
        const size_t at = index++;  // grid.run names a row by its place in the whole list
        if (!search.empty() && lower(r["name"].get<std::string>()).find(search) == std::string::npos) continue;
        if (total++ < skip || rows.size() >= limit) continue;
        rows.push_back(r);
        rows.back()["index"] = at;
    }
    return { { "rows", std::move(rows) }, { "total", total }, { "note", list["note"] } };
}

json list_icon(const json& args)
{
    const json source = args.is_object() ? args.value("source", json()) : json();
    if (!source.is_object() || !args.contains("value") || !value_ok(args["value"])) return { { "note", "No picture." } };
    const std::string key = source.dump() + args["value"].dump();
    {
        std::lock_guard lock(g_lists_mutex);
        if (auto it = g_icons.find(key); it != g_icons.end()) return it->second;
    }
    Engine* e = engine_named(source);
    json r = e ? e->picture({ { "source", source }, { "value", args["value"] } }) : json();
    if (!r.is_object()) return { { "note", "No picture for this game." } };
    if (r.contains("png")) {
        std::lock_guard lock(g_lists_mutex);
        // shortcut: the whole picture cache is dropped when full; keep the newest instead if grids ever exceed it.
        if (g_icons.size() >= 2000) g_icons.clear();
        g_icons[key] = r;
    }
    return r;
}

}
