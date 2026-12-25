// The in-game menu (mod_menu.json) and the status hint in the game's top left.
// Picks who draws them and keeps that renderer fed:
//   unity  - Unity IMGUI through the C# bridge (Unity Mono games)
//   imgui  - the runtime's own ImGui overlay (DirectX 11 and OpenGL games)
//   in-tab - the mod's own menu, after menu::claim()
//   none   - nothing can draw in this game (for example, a build without an overlay)
#include "self/self.hpp"
#include "core/internal.hpp"
#include <stdexcept>
#include "features/hotkey.hpp"
#include "loathe/dashboard.hpp"
#include "loathe/engine.hpp"
#include "loathe/features.hpp"
#include "loathe/files.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "loathe/paths.hpp"
#include "loathe/settings.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <optional>
#include <regex>
#include <thread>
#include "desktop_menu.hpp"

namespace loathe {

namespace self {
namespace {
std::mutex g_mutex;
json g_layout;                  // saved layout, cleaned
std::string g_claimed;          // name of the mod's own menu that draws the tab
std::atomic<uint64_t> g_rev{ 1 };
std::atomic<bool> g_visible{ false };
std::atomic<bool> g_run{ false };
std::thread* g_thread = nullptr;
const OverlayApi* g_overlay = nullptr;
std::string g_display_mode;
bool g_exclusive = false;
std::string g_renderer = "none";     // what is drawing right now
std::string g_reason;                // why nothing (or something limited) is drawing
std::string g_state = "starting", g_state_why;
std::atomic<bool> g_overlay_installed{false};
const char* kFile = "mod_menu.json";

json default_layout()
{
    return { { "version", 1 }, { "title", "Mod menu" }, { "hotkey", "Insert" }, { "accent", "" }, { "width", 380 },
             { "renderer", "auto" }, { "enabled", false },
             { "tabs", json::array({ { { "name", "Self-found" }, { "items", json::array({ { { "type", "all-features" } } }) } } }) } };
}

// Keeps only what renderers understand, so a hand-edited file never breaks a renderer.
// Anything skipped or replaced with a default is added to problems.
json clean(const json& in, std::vector<std::string>* problems)
{
    json d = default_layout();
    auto bad = [&](std::string why) { if (problems) problems->push_back(std::move(why)); };
    if (!in.is_object()) {
        bad("the file is not a JSON object");
        return d;
    }
    auto str = [&](const json& o, const char* k, const std::string& where) -> std::optional<std::string> {
        auto v = o.find(k);
        if (v == o.end()) return std::nullopt;
        if (v->is_string()) return v->get<std::string>();
        bad(where + k + " is not text");
        return std::nullopt;
    };
    if (auto v = str(in, "title", "")) d["title"] = util::cut(*v, 60);
    if (auto v = str(in, "hotkey", "")) d["hotkey"] = util::cut(*v, 32);
    if (auto v = str(in, "accent", ""); v && !v->empty()) {
        if (std::regex_match(*v, std::regex("^#[0-9A-Fa-f]{6}$"))) d["accent"] = *v;
        else bad("accent is not a color like #3FB950");
    }
    if (!hotkey::parse(d["hotkey"].get<std::string>()).valid()) {
        bad("hotkey " + d["hotkey"].get<std::string>() + " is not a key, using Insert");
        d["hotkey"] = "Insert";
    }
    if (in.contains("width")) {
        // Clamped as a double: a huge number does not fit in an int.
        if (in["width"].is_number()) d["width"] = (int)std::clamp(in["width"].get<double>(), 240.0, 900.0);
        else bad("width is not a number");
    }
    if (in.contains("enabled")) {
        if (in["enabled"].is_boolean()) d["enabled"] = in["enabled"];
        else bad("enabled is not true or false");
    }
    if (auto r = str(in, "renderer", "")) {
        if (*r == "desktop" || *r == "auto" || *r == "imgui" || *r == "unity" || *r == "off") d["renderer"] = *r;
        else bad("renderer " + *r + " is not known, using auto");
    }
    if (!in.contains("tabs")) return d;
    if (!in["tabs"].is_array()) {
        bad("tabs is not a list");
        return d;
    }
    json tabs = json::array();
    int n = 0;
    for (auto& t : in["tabs"]) {
        const std::string where = std::format("tab {}: ", ++n);
        if (!t.is_object()) { bad(where + "skipped, not an object"); continue; }
        if (tabs.size() >= 12) { bad(where + "skipped, a menu holds 12 tabs"); continue; }
        json tab = { { "name", util::cut(str(t, "name", where).value_or("Tab"), 40) }, { "items", json::array() } };
        if (t.contains("items") && !t["items"].is_array()) bad(where + "items is not a list");
        else if (t.contains("items")) {
            int i = 0;
            for (auto& it : t["items"]) {
                const std::string at = std::format("tab {} item {}: ", n, ++i);
                if (!it.is_object()) { bad(at + "skipped, not an object"); continue; }
                if (tab["items"].size() >= 200) { bad(at + "and the rest skipped, a tab holds 200 items"); break; }
                const std::string type = str(it, "type", at).value_or("");
                if (type != "feature" && type != "text" && type != "header" && type != "separator" && type != "all-features") {
                    bad(at + "skipped, unknown type");
                    continue;
                }
                json item = { { "type", type } };
                if (auto v = str(it, "id", at)) item["id"] = *v;
                if (auto v = str(it, "text", at)) item["text"] = util::cut(*v, 200);
                if (auto v = str(it, "style", at)) item["style"] = *v;
                tab["items"].push_back(item);
            }
        }
        tabs.push_back(tab);
    }
    d["tabs"] = tabs;
    return d;
}

void load()
{
    if (detail::player()) {
        // An exported menu: the layout is in the DLL and is always on.
        std::vector<std::string> problems;
        json d = clean(detail::pack_section("menu"), &problems);
        d["enabled"] = true;
        std::lock_guard lock(g_mutex);
        g_layout = d;
        return;
    }
    auto path = paths::file(kFile);
    auto file = files::load_json(path);  // moves a broken file aside and keeps .bak
    json d = default_layout();
    if (file.from != files::JsonLoad::From::Missing) {
        std::vector<std::string> problems;
        d = clean(file.doc, &problems);
        for (auto& p : problems) log::warn("Menu", "mod_menu.json: {}", p);
        if (!problems.empty()) files::rewrite_clean(path, d);
    }
    std::lock_guard lock(g_mutex);
    g_layout = d;
}

json feature_item(const features::View& v, const json& item)
{
    std::string text = item.value("text", "");
    return { { "type", "feature" }, { "id", v.id }, { "text", text.empty() ? v.name : text }, { "style", item.value("style", "") },
             { "tip", v.description }, { "enabled", v.enabled }, { "available", v.available }, { "reason", v.reason },
             { "hasValue", v.has_value }, { "value", v.value }, { "min", v.min }, { "max", v.max }, { "step", v.step },
             { "hotkey", v.hotkey }, { "isAction", v.is_action }, { "group", v.group } };
}

json resolve(const json& layout)
{
    auto list = features::snapshot();
    json out = { { "title", layout.value("title", "Mod menu") }, { "hotkey", layout.value("hotkey", "Insert") },
                 { "accent", layout.value("accent", "") }, { "width", layout.value("width", 380) }, { "tabs", json::array() } };
    if (auto c = detail::credit(); !c.empty()) out["credit"] = c;
    if (out["accent"].get<std::string>().empty()) out["accent"] = settings::get().accent;
    for (auto& t : layout["tabs"]) {
        json tab = { { "name", t["name"] }, { "items", json::array() } };
        for (auto& it : t["items"]) {
            std::string type = it["type"];
            if (type == "all-features") {
                // Ungrouped first, so nothing sits under another group's heading, then each group once.
                std::vector<std::string> groups{ "" };
                for (auto& v : list)
                    if (std::find(groups.begin(), groups.end(), v.group) == groups.end()) groups.push_back(v.group);
                for (auto& group : groups) {
                    if (!group.empty()) tab["items"].push_back({ { "type", "header" }, { "text", group } });
                    for (auto& v : list)
                        if (v.group == group) tab["items"].push_back(feature_item(v, json::object()));
                }
                if (list.empty())
                    tab["items"].push_back({ { "type", "text" }, { "text", "No features yet. Make some in the web dashboard." } });
            } else if (type == "feature") {
                std::string id = it.value("id", "");
                auto f = std::find_if(list.begin(), list.end(), [&](auto& v) { return v.id == id; });
                if (f != list.end()) tab["items"].push_back(feature_item(*f, it));
                else
                    tab["items"].push_back({ { "type", "feature" }, { "id", id }, { "text", it.value("text", id) }, { "available", false },
                                             { "reason", "this feature was deleted" } });
            } else {
                tab["items"].push_back(it);
            }
        }
        out["tabs"].push_back(tab);
    }
    return out;
}

bool is_unity_mono()
{
    Engine* e = engines::get("unity");
    return e && e->label().find("Mono") != std::string::npos;
}

bool godot_ui()
{
    auto* e = engines::get("dotnet");
    return e && e->label().find("Godot") != std::string::npos;
}

// The last finished copy of what the menu draws. The worker loop builds it, so a thread
// that draws never waits for the features. The lock is never held during other work.
std::mutex g_copy_mutex;
json g_drawn = { { "tabs", json::array() } };
std::vector<features::View> g_views;
std::atomic<uint64_t> g_drawn_rev{ 0 };

// Waits for the features, so only the worker (or startup) calls it.
void publish()
{
    const uint64_t rev = g_rev.load() + features::revision();
    if (rev == g_drawn_rev) return;
    json drawn = resolve(menu::layout());
    auto views = features::snapshot();
    std::lock_guard lock(g_copy_mutex);
    g_drawn.swap(drawn);
    g_views.swap(views);
    g_drawn_rev = rev;
}

// Decides who draws. Called when the layout or the game's state changes.
void pick_renderer()
{
    json l = menu::layout();
    std::string want = l.value("renderer", "auto");
    std::string api = graphics();
    std::string r = "none", why;
    bool godot = godot_ui();
    bool hint_on = settings::get().hint;
    std::unique_lock lock(g_mutex);
    if (!g_claimed.empty()) {
        r = "in-tab";
        why = "drawn inside " + g_claimed;
    } else if (want == "off") {
        why = "turned off in the Menu Builder";
    } else if (g_exclusive && api == "vulkan" && (godot || is_unity_mono())) {
        r = godot ? "godot" : "unity";
        why = "Exclusive Vulkan fullscreen requires the in-game renderer";
    } else if ((want == "auto" || want == "unity") && is_unity_mono()) {
        r = "unity";
    } else if (want == "unity") {
        why = "Unity IMGUI needs a Unity Mono game";
    } else if (want == "auto" && godot) {
        r = "godot";
    } else if (!g_overlay) {
        why = "this build has no in-game overlay (NO_OVERLAY)";
    } else if (want == "desktop" || (api == "vulkan" && g_overlay->vulkan_failed())) {
        r = "desktop";
    } else {
        r = "imgui";
    }
    // The overlay hooks the game's drawing, so only install it when something will be shown.
    bool need = r == "imgui" && (l.value("enabled", false) || hint_on);
    // install() is cheap once done and adds hooks for graphics DLLs the game loads later.
    // Not under the lock: the hooks it adds run on the game's render thread and read the
    // menu state, and making a probe device can wait on that thread.
    if (need) {
        std::string err;
        lock.unlock();
        bool ok = g_overlay->install(&err);
        lock.lock();
        if (ok) {
            g_overlay_installed = true;
        } else if (!g_overlay_installed) {
            r = "none";
            why = err.empty() ? "the overlay could not hook this game's drawing" : err;
        }
    }
    if (r != g_renderer || why != g_reason) {
        if (r == "none" && !why.empty()) log::info("Menu", "No in-game menu: {}.{}", why, detail::player() ? " Feature hotkeys still work." : " The browser pop-out still works.");
        else if (r != "none") log::info("Menu", "In-game menu and status text drawn by {}", r == "desktop" ? "Windows desktop overlay" : r == "godot" ? "Godot UI" : r == "unity" ? "Unity IMGUI" : r == "imgui" ? "the ImGui overlay" : g_claimed);
        g_renderer = r;
        g_reason = why;
        g_rev++;
    }
}

json state_hint()
{
    auto s = settings::get();
    std::string state, why, color;
    std::string ds = dashboard::status(&why);
    std::string text;
    {
        std::lock_guard lock(g_mutex);
        if (g_state == "failed") { state = "error"; why = g_state_why; }
        else if (g_state == "starting") state = "not-ready";
    }
    if (detail::player()) {
        // Exported menu: no dashboard. The hint names the menu key and the credit.
        json l = menu::layout();
        if (state.empty()) state = "ready";
        std::string key = l.value("hotkey", "Insert");
        std::string title = l.value("title", "the menu");
        if (state == "ready") { text = std::format("{} opens {}", key, title); color = "#3FB950"; }
        else if (state == "not-ready") { text = std::format("{} - the game is still loading", title); color = "#D29922"; }
        else { text = "Error: " + (why.empty() ? std::string("see seer.log") : why); color = "#F85149"; }
        return { { "visible", s.hint }, { "key", key }, { "hideKey", s.key_hint }, { "text", text },
                 { "tip", std::format("{} hides this. {}", s.key_hint, detail::credit()) }, { "state", state }, { "color", color } };
    }
    if (state.empty()) state = ds == "error" ? "error" : ds == "off" ? "off" : "ready";
    if (state == "ready") { text = "Ready"; color = "#3FB950"; }
    else if (state == "not-ready") { text = "Not ready, the game is still loading"; color = "#D29922"; }
    else if (state == "off") { text = "No web dashboard in this build"; color = "#8B949E"; }
    else { text = "Error: " + (why.empty() ? std::string("see seer.log") : why); color = "#F85149"; }
    return { { "visible", s.hint && state != "off" }, { "key", s.key_dashboard }, { "hideKey", s.key_hint },
             { "text", std::format("{} opens the web dashboard - {}", s.key_dashboard, text) },
             { "tip", std::format("{} hides this", s.key_hint) }, { "state", state }, { "color", color } };
}

void report_driver(const json& res)
{
    if (res.contains("driver")) {
        auto driver = res.value("driver", "");
        if (driver == "vulkan") set_graphics("vulkan", true);
        else if (driver == "d3d12") set_graphics("dx12", true);
        else if (driver.rfind("opengl", 0) == 0) set_graphics("opengl", true);
        log::debug("Menu", "Godot UI {}", res.dump());
    }
}

void loop()
{
    DesktopMenu desktop;
    hotkey::Watch menu_key, hint_key;
    std::string last_sent;
    unsigned tick = 0;
    bool bridge_failed = false;
    bool driver_checked = false;
    bool display_ready = false;
    while (g_run && !detail::shutting_down()) {
        try {
            // Keys are read every 50 ms like the other hotkeys: a quick tap is shorter than 250 ms.
            auto s = settings::get();
            json l = menu::layout();
            bool changed = false;
            if (hint_key.pressed(hotkey::parse(s.key_hint))) {
                s.hint = !s.hint;
                settings::update(s);
                log::info("Menu", "Status text {}. {} brings it back.", s.hint ? "shown" : "hidden", s.key_hint);
                g_rev++;
                pick_renderer();
                changed = true;
            }
            if (l.value("enabled", false) && menu_key.pressed(hotkey::parse(l.value("hotkey", "Insert")))) {
                g_visible = !g_visible;
                g_rev++;
                changed = true;
            }
            publish();  // before the engine calls below, which can take a while
            // A late DXGI load can still precede swap-chain creation by less than a second.
            const auto current = tick++;
            if (current % 40 == 0) {
                pick_renderer();
                if (godot_ui() || is_unity_mono()) {
                    auto* engine = engines::get(godot_ui() ? "dotnet" : "unity");
                    if (engine && engine->ready()) {
                        json display;
                        try { display = engine->menu({ { "op", "display" } }); }
                        catch (const std::exception& e) { log::debug("Menu", "Waiting for display info: {}", e.what()); }
                        if (display.is_object() && display.contains("mode")) {
                            display_ready = true;
                            auto api = display.value("graphics", "");
                            if (!api.empty()) set_graphics(api, true);
                            {
                                std::lock_guard lock(g_mutex);
                                auto mode = display.value("mode", "");
                                if (mode != g_display_mode) log::info("Menu", "Display mode {} ({})", mode, api);
                                g_display_mode = mode;
                                g_exclusive = display.value("exclusive", false);
                            }
                            pick_renderer();
                        }
                    }
                }
            }
            // The bridge is fed every 250 ms, or every 50 ms while the menu is open or right after a key.
            // Owned windows must not join the game window during its initial mode switch.
            desktop.tick(menu::renderer() == "desktop" && (display_ready || (!godot_ui() && !is_unity_mono())));
            bool feed = changed || g_visible || current % 5 == 0;
            if (!feed) {
                Sleep(50);
                continue;
            }

            std::string r;
            {
                std::lock_guard lock(g_mutex);
                r = g_renderer;
            }
            bool managed = r == "unity" || r == "godot";
            Engine* bridge = engines::get(godot_ui() ? "dotnet" : "unity");
            if (!managed && (!last_sent.empty() || (godot_ui() && !driver_checked)) && bridge && bridge->ready()) {
                // Another renderer took over (or the menu was removed): clear the managed UI.
                json off = { { "op", "update" }, { "menu", { { "enabled", false }, { "visible", false } } },
                             { "hint", { { "visible", false } } } };
                auto res = bridge->menu(off);
                if (godot_ui() && res.contains("driver")) {
                    report_driver(res);
                    driver_checked = true;
                }
                last_sent.clear();
            }
            if (managed && bridge && bridge->ready() && !bridge_failed) {
                json m = menu::resolved();
                m["enabled"] = l.value("enabled", false);
                m["visible"] = g_visible.load();
                json msg = { { "op", "update" }, { "menu", m }, { "hint", menu::hint() } };
                std::string body = msg.dump(-1, ' ', false, json::error_handler_t::replace);
                if (body != last_sent) {
                    json res = bridge->menu(msg);
                    // Retry pending startup on the next update, even if the layout is unchanged.
                    if (res.is_object() && res.value("waitingForFrame", false)) last_sent.clear();
                    else last_sent = body;
                    if (r == "godot") report_driver(res);
                    if (res.is_object() && res.contains("error") && res["error"].is_string()) {
                        std::lock_guard lock(g_mutex);
                        g_renderer = "none";
                        g_reason = r + " UI failed: " + res["error"].get<std::string>();
                        bridge_failed = true;
                        log::warn("Menu", "{}", g_reason);
                    }
                }
                if (g_visible) {
                    json res = bridge->menu({ { "op", "poll" } });
                    if (res.is_object() && res.contains("actions"))
                        for (auto& a : res["actions"]) menu::act(a);
                }
            }
        } catch (const std::exception& e) {
            log::debug("Menu", "{}", e.what());
        } catch (...) {
        }
        Sleep(50);
    }
}
}

void register_overlay(const OverlayApi* api) { g_overlay = api; }

void overlay_early()
{
    if (g_overlay && g_overlay->early && !detail::shutting_down()) g_overlay->early();
}

void set_runtime_state(const std::string& state, const std::string& why)
{
    {
        std::lock_guard lock(g_mutex);
        g_state = state;
        g_state_why = why;
    }
    g_rev++;
}

void menu_start()
{
    if (g_run.exchange(true)) return;
    load();
    publish();
    g_thread = new std::thread(loop);  // never destroyed, see features.cpp
}

void menu_stop()
{
    if (!g_run.exchange(false)) return;
    if (g_thread && g_thread->joinable() && !detail::shutting_down()) g_thread->join();
    if (g_overlay && g_overlay_installed && !detail::shutting_down()) g_overlay->uninstall();
}
}

namespace menu {

json layout()
{
    std::lock_guard lock(self::g_mutex);
    return self::g_layout.is_null() ? self::default_layout() : self::g_layout;
}

json resolved()
{
    std::lock_guard lock(self::g_copy_mutex);
    return self::g_drawn;
}

uint64_t revision() { return self::g_drawn_rev; }

bool visible() { return self::g_visible; }
void set_visible(bool on)
{
    self::g_visible = on;
    self::g_rev++;
}

void claim(const std::string& menu_name)
{
    {
        std::lock_guard lock(self::g_mutex);
        self::g_claimed = menu_name.empty() ? "your menu" : menu_name;
    }
    log::info("Menu", "{} draws the menu itself", menu_name);
    self::g_rev++;
}

namespace {
void do_act(const json& a)
{
    std::string op = a.value("op", ""), id = a.value("id", "");
    if (op == "trigger") features::trigger(id);
    else if (op == "enabled") features::set_enabled(id, a.value("on", false));
    else if (op == "value" && a.contains("value") && a["value"].is_number()) features::set_value(id, a["value"].get<double>());
    else if (op == "hotkey") features::set_hotkey(id, a.value("hotkey", ""));
    else if (op == "close") set_visible(false);
}
}

// Clicks come from the game's render thread. They run on a worker, in order, so a
// feature that needs the game's main thread can never stall a frame.
void act(const json& a)
{
    if (!a.is_object()) return;
    static std::mutex m;
    static std::condition_variable cv;
    static std::deque<json>& q = *new std::deque<json>;
    static bool started = false;
    {
        std::lock_guard lock(m);
        // A dragged slider sends a value every frame: only the newest one waiting matters.
        if (!q.empty() && a.value("op", json()) == "value" && q.back().value("op", json()) == "value" && q.back().value("id", json()) == a.value("id", json()))
            q.back() = a;
        else if (q.size() < 256) q.push_back(a);
        if (!started) {
            started = true;
            std::thread([] {
                for (;;) {
                    json next;
                    {
                        std::unique_lock lock(m);
                        cv.wait(lock, [] { return !q.empty(); });
                        next = std::move(q.front());
                        q.pop_front();
                    }
                    try {
                        do_act(next);
                    } catch (...) {
                    }
                }
            }).detach();
        }
    }
    cv.notify_one();
}

json status()
{
    json l = layout();
    std::string api = self::graphics();
    std::lock_guard lock(self::g_mutex);
    std::string active = self::g_overlay && self::g_overlay_installed ? self::g_overlay->active_api() : "";
    bool can = self::g_renderer != "none";
    return { { "renderer", self::g_renderer }, { "displayMode", self::g_display_mode }, { "exclusive", self::g_exclusive },
             { "rendererName", self::g_renderer == "desktop" ? "Windows overlay (windowed or borderless)" : self::g_renderer == "godot" ? "Godot UI" : self::g_renderer == "unity" ? "Unity IMGUI (drawn by the game)" :
                               self::g_renderer == "imgui" ? std::string("ImGui overlay") + (active.empty() ? "" : " on " + active) :
                               self::g_renderer == "in-tab" ? "Inside " + self::g_claimed : "None" },
             { "available", can }, { "reason", self::g_reason }, { "graphics", api }, { "overlayBuilt", self::g_overlay != nullptr },
             { "enabled", l.value("enabled", false) }, { "visible", self::g_visible.load() }, { "hotkey", l.value("hotkey", "Insert") },
             { "claimed", self::g_claimed },
             { "alternative", can ? "" : "Use the pop-out menu window from the dashboard, and give features hotkeys so they work in game." } };
}

json hint() { return self::state_hint(); }
std::string renderer()
{
    std::lock_guard lock(self::g_mutex);
    return self::g_renderer;
}

}

std::vector<features::View> features::latest()
{
    std::lock_guard lock(self::g_copy_mutex);
    return self::g_views;
}

// Saving and sending a layout from the dashboard (api.cpp calls this).
namespace self {
json menu_now() { return { { "menu", resolve(menu::layout()) }, { "revision", g_rev.load() + features::revision() } }; }

json menu_set(const json& layout_in, bool send)
{
    if (detail::player()) throw std::runtime_error("an exported menu cannot be changed");
    std::vector<std::string> problems;
    json d = clean(layout_in, &problems);
    if (send) d["enabled"] = true;
    if (!files::write_atomic(paths::file(kFile), d.dump(2)))
        throw std::runtime_error("Could not save the menu. The previous layout is still active.");
    files::keep_backup(paths::file(kFile));
    if (!d.value("enabled", false)) g_visible = false;  // removed from the game
    {
        std::lock_guard lock(g_mutex);
        g_layout = d;
    }
    g_rev++;
    pick_renderer();
    if (send) {
        g_visible = true;
        log::info("Menu", "Menu sent to the game. {} shows or hides it.", d.value("hotkey", "Insert"));
    }
    return { { "layout", d }, { "status", menu::status() }, { "problems", problems } };
}
}

}
