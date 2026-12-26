// The in-game menu (mod_menu.json) and the status hint in the game's top left.
// Picks who draws them and keeps that renderer fed:
//   imgui  - the runtime's own ImGui overlay, the first choice in every game
//   unity  - Unity IMGUI through the C# bridge, when the overlay cannot draw (Unity Mono)
//   godot  - Godot's own controls, the same way (Godot C#)
//   desktop - a window over the game, when nothing can draw inside it
//   in-tab - the mod's own menu, after menu::claim()
//   none   - nothing can draw in this game (for example, a build without an overlay)
#include "self/look.hpp"
#include "self/pieces.hpp"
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
#include "loathe/script.hpp"
#include "loathe/settings.hpp"
#include "loathe/util.hpp"
#include "loathe/world.hpp"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <optional>
#include <regex>
#include <thread>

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
std::string g_managed_failed;  // why the Unity or Godot menu gave up. It is not tried again
const char* kFile = "mod_menu.json";

json default_layout()
{
    return { { "version", 1 }, { "title", "Mod menu" }, { "hotkey", "Insert" }, { "accent", "" }, { "width", 380 },
             { "renderer", "auto" }, { "enabled", false }, { "look", clean_look(nullptr, [](std::string) {}) },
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
        if (in["width"].is_number()) d["width"] = (int)std::clamp(in["width"].get<double>(), 240.0, 1600.0);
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
    if (in.contains("look")) d["look"] = clean_look(in["look"], bad);
    // Who made it, a note, and the menus it was built from. Only kept when there.
    if (auto v = str(in, "by", "")) d["by"] = util::cut(*v, 40);
    if (auto v = str(in, "note", "")) d["note"] = util::cut(*v, 300);
    if (in.contains("from") && !in["from"].is_array()) bad("from is not a list");
    else if (in.contains("from")) {
        json from = json::array();
        for (auto& f : in["from"]) {
            if (from.size() >= 8) break;
            if (!f.is_object()) { bad("from: skipped, not an object"); continue; }
            from.push_back({ { "title", util::cut(str(f, "title", "from: ").value_or(""), 60) }, { "by", util::cut(str(f, "by", "from: ").value_or(""), 40) } });
        }
        d["from"] = from;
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
        json tab = { { "name", util::cut(str(t, "name", where).value_or("Tab"), 40) }, { "icon", clean_icon(str(t, "icon", where).value_or("")) }, { "items", json::array() } };
        if (t.contains("items") && !t["items"].is_array()) bad(where + "items is not a list");
        else if (t.contains("items")) {
            int i = 0;
            for (auto& it : t["items"]) {
                const std::string at = std::format("tab {} item {}: ", n, ++i);
                if (!it.is_object()) { bad(at + "skipped, not an object"); continue; }
                if (tab["items"].size() >= 200) { bad(at + "and the rest skipped, a tab holds 200 items"); break; }
                const std::string type = str(it, "type", at).value_or("");
                const bool piece = type == "grid" || type == "spots" || type == "esp" || type == "radar" || type == "aim";
                if (!piece && type != "feature" && type != "text" && type != "header" && type != "separator" && type != "all-features" &&
                    type != "section" && type != "subtab" && type != "reset" && type != "script") {
                    bad(at + "skipped, unknown type");
                    continue;
                }
                json item = { { "type", type } };
                if (piece) {
                    if (self::clean_piece(it, type, item, [&](std::string why) { bad(at + why); })) tab["items"].push_back(item);
                    continue;
                }
                if (auto v = str(it, "id", at)) item["id"] = *v;
                if (auto v = str(it, "text", at)) item["text"] = util::cut(*v, 200);
                if (auto v = str(it, "style", at)) {
                    static const char* kStyles[] = { "", "button", "toggle-only", "stepper", "number", "dropdown" };
                    if (std::find(std::begin(kStyles), std::end(kStyles), *v) != std::end(kStyles)) item["style"] = *v;
                    else bad(at + "style " + *v + " is not known");
                }
                if (auto v = str(it, "help", at)) item["help"] = util::cut(*v, 200);
                // Scripts (self/script.cpp). Renderers skip the item: it is drawn from script::latest_rows().
                if (type == "script" && !script::clean_item(it, item)) {
                    bad(at + "skipped, a script needs an id and at most 200 KB of text");
                    continue;
                }
                if (type == "section" && it.contains("folded")) {
                    if (it["folded"].is_boolean()) item["folded"] = it["folded"];
                    else bad(at + "folded is not true or false");
                }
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
    const std::string text = item.value("text", ""), style = item.value("style", "");
    std::string control = !v.has_value || style == "toggle-only" ? "none" : style == "stepper" || style == "number" || style == "dropdown" ? style : v.choices.empty() ? "slider" : "dropdown";
    if (control == "dropdown" && v.choices.empty()) control = "number";
    std::string reason = v.reason;
    if (!v.available) {
        reason = reason.empty() ? "Not available." : "Not available: " + reason;
        if (std::string(".!?").find(reason.back()) == std::string::npos) reason += '.';
    }
    return { { "type", "feature" }, { "id", v.id }, { "text", text.empty() ? v.name : text }, { "style", style },
             { "tip", v.description }, { "help", item.value("help", "") }, { "enabled", v.enabled }, { "available", v.available }, { "reason", reason },
             { "hasValue", v.has_value }, { "value", v.value }, { "min", v.min }, { "max", v.max }, { "step", v.step },
             { "hotkey", v.hotkey }, { "isAction", v.is_action }, { "group", v.group },
             { "button", v.is_action || style == "button" }, { "control", control }, { "choices", v.choices }, { "inputs", v.inputs } };
}

json resolve(const json& layout)
{
    auto list = features::snapshot();
    json out = { { "title", layout.value("title", "Mod menu") }, { "hotkey", layout.value("hotkey", "Insert") },
                 { "accent", layout.value("accent", "") }, { "width", layout.value("width", 380) }, { "look", layout.value("look", json::object()) }, { "place", place() }, { "tabs", json::array() } };
    if (auto c = detail::credit(); !c.empty()) out["credit"] = c;
    if (out["accent"].get<std::string>().empty()) out["accent"] = settings::get().accent;
    for (size_t t_at = 0; t_at < layout["tabs"].size(); t_at++) {
        const json& t = layout["tabs"][t_at];
        json tab = { { "name", t["name"] }, { "icon", t.value("icon", "") }, { "items", json::array() } };
        for (size_t at = 0; at < t["items"].size(); at++) {
            const json& it = t["items"][at];
            std::string type = it["type"];
            // Where the row is in the layout, so renderers can remember what is open.
            const std::string key = std::format("{}/{}", t_at, at);
            if (type == "all-features") {
                // Ungrouped first, so nothing sits under another group's heading, then each group once.
                std::vector<std::string> groups{ "" };
                for (auto& v : list)
                    if (std::find(groups.begin(), groups.end(), v.group) == groups.end()) groups.push_back(v.group);
                for (auto& group : groups) {
                    if (!group.empty())
                        tab["items"].push_back({ { "type", "section" }, { "key", key + "/" + group }, { "text", group }, { "folded", false } });
                    for (auto& v : list)
                        if (v.group == group) tab["items"].push_back(feature_item(v, json::object()));
                }
                if (list.empty())
                    tab["items"].push_back({ { "type", "text" }, { "text", "No features yet. Make some in the web dashboard." } });
            } else if (type == "feature") {
                std::string id = it.value("id", "");
                auto f = std::find_if(list.begin(), list.end(), [&](auto& v) { return v.id == id; });
                if (f != list.end()) tab["items"].push_back(feature_item(*f, it));
                else {
                    features::View gone;
                    gone.id = gone.name = id;
                    gone.available = false;
                    gone.reason = "this feature was deleted";
                    tab["items"].push_back(feature_item(gone, it));
                }
            } else if (type == "section") {
                tab["items"].push_back({ { "type", type }, { "key", key }, { "text", it.value("text", "Section") }, { "folded", it.value("folded", false) } });
            } else if (type == "subtab") {
                tab["items"].push_back({ { "type", type }, { "key", key }, { "text", it.value("text", "Page") } });
            } else if (type == "reset") {
                tab["items"].push_back({ { "type", type }, { "text", it.value("text", "Reset") } });
            } else {
                json row = it;
                // Where a grid is, so grid.run can find it again.
                if (type == "grid") row["key"] = key;
                tab["items"].push_back(row);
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
    resolve_pieces(drawn, true);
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
    DrawerFacts f;
    f.want = l.value("renderer", "auto");
    f.api = graphics();
    f.godot = godot_ui();
    f.mono = is_unity_mono();
    f.overlay = g_overlay != nullptr;
    bool hint_on = settings::get().hint;
    std::unique_lock lock(g_mutex);
    f.claimed = g_claimed;
    f.managed_failed = g_managed_failed;
    f.exclusive = g_exclusive;
    Drawer d = choose_renderer(f);
    // The overlay hooks the game's drawing, so only install it when something will be shown.
    bool need = d.renderer == "imgui" && (l.value("enabled", false) || hint_on);
    // None of this runs under the lock: the hooks install() adds run on the game's render
    // thread and read the menu state, and making a probe device can wait on that thread.
    lock.unlock();
    if (need) {
        // install() is cheap once done and adds hooks for graphics DLLs the game loads later.
        std::string err, failed;
        bool ok = g_overlay->install(&err);
        if (ok) g_overlay_installed = true;
        if (g_overlay->state(&failed) == OverlayState::failed) {
            f.overlay_failed = failed;
            d = choose_renderer(f);
        } else if (!ok && !g_overlay_installed) {
            f.overlay_failed = err.empty() ? "the overlay could not hook this game's drawing" : err;
            d = choose_renderer(f);
            // Nothing is hooked, so there is no game window to put a menu over yet.
            if (d.renderer == "desktop") d.renderer = "none";
        }
    }
    std::string r = d.renderer, why = d.why;
    if (r == "desktop") {
        const char* blocked = g_overlay->window_blocked();
        if (!blocked && f.exclusive) blocked = kNeedsWindowed;
        if (blocked) {
            r = "none";
            why = blocked;
        }
    }
    lock.lock();
    if (r != g_renderer || why != g_reason) {
        if (r == "none" && !why.empty()) log::info("Menu", "No in-game menu: {}{}{}", why, why.ends_with('.') ? "" : ".", detail::player() ? " Feature hotkeys still work." : " The browser pop-out still works.");
        else if (r != "none") log::info("Menu", "In-game menu and status text drawn by {}{}", r == "desktop" ? "Windows desktop overlay" : r == "godot" ? "Godot UI" : r == "unity" ? "Unity IMGUI" : r == "imgui" ? "the ImGui overlay" : g_claimed,
                                        r != "in-tab" && !why.empty() ? " (" + why + ")" : "");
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
    hotkey::Watch menu_key, hint_key;
    std::string last_sent;
    unsigned tick = 0;
    bool driver_checked = false;
    bool display_ready = false;
    bool cursor_held = false;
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
            if (notices_expired()) g_rev++;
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
            if (g_overlay) g_overlay->window(menu::renderer() == "desktop" && (display_ready || (!godot_ui() && !is_unity_mono())));
            std::string r;
            {
                std::lock_guard lock(g_mutex);
                r = g_renderer;
            }
            bool feed = changed || g_visible || cursor_held || current % 5 == 0;
            if (!feed) {
                Sleep(50);
                continue;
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
            if (managed && bridge && bridge->ready()) feed_managed(*bridge, r, l.value("enabled", false), current % 20 == 0, last_sent);
            // Games lock the cursor to the middle of the screen, so it is let go while a menu is open.
            // After the update above: a Unity menu that has not heard it closed would take it again.
            const bool open = g_visible && l.value("enabled", false);
            const bool own = r == "imgui" || r == "desktop";
            if (g_overlay && g_overlay->cursor) g_overlay->cursor(open && own);
            if (bridge && bridge->ready()) game_cursor(*bridge, open && (own || managed), cursor_held);
        } catch (const std::exception& e) {
            log::debug("Menu", "{}", e.what());
        } catch (...) {
        }
        Sleep(50);
    }
    if (g_overlay && !detail::shutting_down()) {
        g_overlay->window(false);
        if (g_overlay->cursor) g_overlay->cursor(false);
    }
}
}

void feed_managed(Engine& bridge, const std::string& r, bool enabled, bool poll_hint, std::string& last_sent)
{
    json m = simple_menu(menu::resolved());
    m["enabled"] = enabled;
    m["visible"] = g_visible.load();
    json msg = { { "op", "update" }, { "menu", m }, { "hint", menu::hint() } };
    std::string body = msg.dump(-1, ' ', false, json::error_handler_t::replace), failed;
    auto check = [&](const json& res) {
        if (res.is_object() && res.contains("error") && res["error"].is_string()) failed = res["error"].get<std::string>();
    };
    if (body != last_sent) {
        json res = bridge.menu(msg);
        // Retry pending startup on the next update, even if the layout is unchanged.
        if (res.is_object() && res.value("waitingForFrame", false)) last_sent.clear();
        else last_sent = body;
        if (r == "godot") report_driver(res);
        check(res);
    }
    // A menu that breaks later only says so when asked, and no update goes out while nothing changes.
    if (failed.empty() && (g_visible || (poll_hint && msg["hint"].is_object() && msg["hint"].value("visible", false)))) {
        json res = bridge.menu({ { "op", "poll" } });
        if (res.is_object() && res.contains("actions"))
            for (auto& a : res["actions"]) menu::act(a);
        check(res);
    }
    if (failed.empty()) return;
    {
        std::lock_guard lock(g_mutex);
        g_managed_failed = r + " UI failed: " + failed;
        g_reason = g_managed_failed;
        g_renderer = "none";
        log::warn("Menu", "{}", g_managed_failed);
    }
    pick_renderer();
}

// Seer's own menu comes first. The engine's menu covers a game the overlay cannot draw in,
// and the window over the game covers the rest.
Drawer choose_renderer(const DrawerFacts& f)
{
    if (!f.claimed.empty()) return { "in-tab", "drawn inside " + f.claimed };
    if (f.want == "off") return { "none", "turned off in the Menu Builder" };
    const std::string engine = f.godot ? "godot" : f.mono ? "unity" : "";
    const bool managed = f.managed_failed.empty(), fallback = managed && !engine.empty();
    if (fallback && f.exclusive && f.api == "vulkan") return { engine, "Exclusive Vulkan fullscreen requires the in-game renderer" };
    if (f.want == "unity") {
        if (!f.mono) return { "none", "Unity IMGUI needs a Unity Mono game" };
        if (managed) return { "unity", "" };
    }
    if (!f.overlay) {
        if (fallback) return { engine, "" };
        return { "none", managed ? "this build has no in-game overlay (NO_OVERLAY)" : f.managed_failed };
    }
    if (f.want == "desktop") return { "desktop", "" };
    if (!f.overlay_failed.empty()) return { fallback ? engine : "desktop", f.overlay_failed };
    return { "imgui", "" };
}

void game_cursor(Engine& engine, bool free, bool& held)
{
    if (!free && !held) return;
    try {
        const json res = engine.menu({ { "op", "cursor" }, { "free", free } });
        held = free || (res.is_object() && res.contains("error"));  // a failed give back is tried again
    } catch (const std::exception& e) {
        log::debug("Menu", "Cursor: {}", e.what());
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
    features::set_aim_tick(aim_tick);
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
    if (self::act_piece(a)) return;
    if (op == "trigger") features::trigger(id);
    else if (op == "enabled") features::set_enabled(id, a.value("on", false));
    // The value keeps its JSON type, as from the dashboard, so 64-bit integers stay exact.
    else if (op == "value" && a.contains("value")) detail::set_feature_value(id, a["value"]);
    else if (op == "input" && a.contains("value") && a.value("index", json()).is_number_integer())
        features::set_input(id, a["index"].get<int>(), a["value"]);
    else if (op == "reset") {
        // What the menu shows: the dashboard's other values are not the player's to undo.
        std::vector<std::string> ids;
        const json drawn = self::resolve(menu::layout());
        for (auto& tab : drawn["tabs"])
            for (auto& row : tab["items"])
                if (row["type"] == "feature") ids.push_back(row["id"]);
        features::reset(ids);
    }
    else if (op == "hotkey") features::set_hotkey(id, a.value("hotkey", ""));
    else if (op == "close") set_visible(false);
    else if (op == "place") {
        self::set_place(a);
        self::g_rev++;
    }
}
}

// Clicks come from the game's render thread. They run on a worker, in order, so a
// feature that needs the game's main thread can never stall a frame.
void act(const json& a)
{
    if (!a.is_object()) return;
    // At once, not queued behind a slow feature: a hotkey must not fire on the next key.
    if (a.value("op", json()) == "typing") return hotkey::set_typing(a.value("on", json()) == true);
    static std::mutex m;
    static std::condition_variable cv;
    static std::deque<json>& q = *new std::deque<json>;
    static bool started = false;
    {
        std::lock_guard lock(m);
        // A dragged slider or a text box sends a value every frame: only the newest one waiting matters.
        const json op = a.value("op", json());
        if (!q.empty() && (op == "value" || op == "input") && q.back().value("op", json()) == op &&
            q.back().value("id", json()) == a.value("id", json()) && q.back().value("index", json()) == a.value("index", json()))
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
             { "rendererName", self::g_renderer == "desktop" ? "Windows overlay (windowed or borderless)" : self::g_renderer == "godot" ? "Godot UI (simpler look)" : self::g_renderer == "unity" ? "Unity IMGUI (simpler look)" :
                               self::g_renderer == "imgui" ? std::string("Seer's own look") + (active.empty() ? "" : " on " + active) :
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
void menu_touch() { g_rev++; }
json menu_now()
{
    json drawn = resolve(menu::layout());
    resolve_pieces(drawn, false);
    return { { "menu", drawn }, { "revision", g_rev.load() + features::revision() } };
}

json clean_menu(const json& in, std::vector<std::string>* problems) { return clean(in, problems); }

// Saves a cleaned layout. The renderer only hears about it from pick_renderer.
void menu_store(const json& d)
{
    if (!files::write_atomic(paths::file(kFile), d.dump(2)))
        throw std::runtime_error("Could not save the menu. The previous layout is still active.");
    files::keep_backup(paths::file(kFile));
    if (!d.value("enabled", false)) g_visible = false;  // removed from the game
    {
        std::lock_guard lock(g_mutex);
        g_layout = d;
    }
    g_rev++;
}

void menu_repick() { pick_renderer(); }

json menu_set(const json& layout_in, bool send)
{
    if (detail::player()) throw std::runtime_error("an exported menu cannot be changed");
    std::vector<std::string> problems;
    json in = layout_in;
    // A dashboard that does not know these keys must not wipe them.
    if (in.is_object()) {
        const json old = menu::layout();
        for (const char* k : { "by", "note", "from" })
            if (!in.contains(k) && old.contains(k)) in[k] = old[k];
    }
    json d = clean(in, &problems);
    if (send) d["enabled"] = true;
    menu_store(d);
    pick_renderer();
    if (send) {
        g_visible = true;
        log::info("Menu", "Menu sent to the game. {} shows or hides it.", d.value("hotkey", "Insert"));
    }
    return { { "layout", d }, { "status", menu::status() }, { "problems", problems } };
}
}

}
