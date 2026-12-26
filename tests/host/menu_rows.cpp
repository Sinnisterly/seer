// The ImGui rows, clicked and typed into without a game or a graphics device.
#include "rows.hpp"
#include "imgui_internal.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

using loathe::json;

namespace {
int failures = 0;
#define CHECK(x) (static_cast<bool>(x) ? void() : void((std::printf("line %d: %s\n", __LINE__, #x), ++failures)))

json menu;
std::unique_ptr<loathe::overlay::Rows> rows;
std::vector<json> sent;
std::map<std::string, ImRect> at;  // where each control was drawn in the last frame
ULONGLONG now = 1000;

void frame()
{
    at.clear();
    now += 16;
    ImGui::GetIO().DeltaTime = 0.016f;
    rows->prepare(menu, ImGui::GetIO().DisplaySize.y);
    ImGui::NewFrame();
    rows->window(menu, now);
    ImGui::Render();
}

void frames(int n = 3) { while (n--) frame(); }

// A menu nobody has touched yet.
void fresh()
{
    rows = std::make_unique<loathe::overlay::Rows>();
    rows->base_scale = 1;
    rows->act = [](json a) { sent.push_back(std::move(a)); };
    rows->probe = [](const std::string& key) { at[key] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); };
    sent.clear();
    frames();
}

bool drawn(const std::string& key) { return at.count(key) != 0; }

void click(const std::string& key, float x = .5f)
{
    if (!drawn(key)) {
        std::printf("not drawn: %s\n", key.c_str());
        ++failures;
        return;
    }
    ImRect r = at[key];
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(r.Min.x + (r.Max.x - r.Min.x) * x, (r.Min.y + r.Max.y) / 2);
    frames();
    io.AddMouseButtonEvent(0, true);
    frames();
    io.AddMouseButtonEvent(0, false);
    frames();
    io.AddMousePosEvent(-1000, -1000);
    frames();
}

// Every action sent since the last call, typing aside.
std::vector<json> take()
{
    std::vector<json> out;
    for (auto& a : sent)
        if (a.value("op", "") != "typing") out.push_back(a);
    sent.clear();
    return out;
}

bool sent_only(const json& a)
{
    auto got = take();
    if (got.size() == 1 && got[0] == a) return true;
    for (auto& g : got) std::printf("  sent %s\n", g.dump().c_str());
    if (got.empty()) std::printf("  sent nothing\n");
    return false;
}

// Replaces what is in a text or number box, then leaves it.
void type(const std::string& key, const char* text)
{
    click(key);
    auto& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiKey_A, true);
    frames();
    io.AddKeyEvent(ImGuiKey_A, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frames();
    io.AddInputCharactersUTF8(text);
    frames();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frames();
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frames();
}

void hover(const std::string& key)
{
    ImGui::GetIO().AddMousePosEvent(at[key].GetCenter().x, at[key].GetCenter().y);
    frames();
    ImGui::GetIO().AddMousePosEvent(-1000, -1000);
    frames();
}

// Every kind of row, clicked and typed into.
void controls(bool details)
{
    // Pages, sections and folding. The keys are the runtime's: tab and row.
    CHECK(drawn("subtab:0/0") && drawn("subtab:0/14") && drawn("section:0/1") && drawn("section:0/4"));
    CHECK(drawn("speed:value") && drawn("jumps:plus") && !drawn("diff") && !drawn("away"));
    click("section:0/4");  // starts folded
    CHECK(drawn("diff:value") && drawn("plain:value") && drawn("lock") && drawn("gold") && drawn("spawn") && drawn("reset"));
    click("section:0/1");
    CHECK(!drawn("speed") && drawn("diff"));
    click("section:0/1");
    take();

    if (details) {
        hover("speed");
        CHECK(drawn("details:speed") && !drawn("help:speed"));
    } else {
        CHECK(drawn("help:speed") && !drawn("help:jumps"));
    }
    click("lock");
    CHECK(sent_only({ { "op", "enabled" }, { "id", "lock" }, { "on", true } }));

    // A slider is sent once, on release, as a whole number when it is one, and the old copy
    // does not flicker back.
    click("speed:value", 0);
    CHECK(sent_only({ { "op", "value" }, { "id", "speed" }, { "value", 1 } }));
    CHECK(rows->shown("speed", -1, 2.0) == 1);
    frames(400);  // the copy never shows it: give up after 5 seconds
    CHECK(rows->shown("speed", -1, 2.0) == 2.0);
    click("speed:value", .75f);
    auto a = take();
    CHECK(a.size() == 1 && a[0]["op"] == "value" && a[0]["value"] > 6);

    click("jumps:plus");
    CHECK(sent_only({ { "op", "value" }, { "id", "jumps" }, { "value", 4 } }));
    click("jumps:plus");  // counts from what was sent, before the copy catches up
    CHECK(sent_only({ { "op", "value" }, { "id", "jumps" }, { "value", 5 } }));
    click("jumps:minus");
    CHECK(sent_only({ { "op", "value" }, { "id", "jumps" }, { "value", 4 } }));

    type("plain:value", "123");
    a = take();
    CHECK(a.size() == 1 && a[0]["value"].is_number_integer() && a[0]["value"] == 123);

    // A button with a number box, as a saved function is.
    type("gold:value", "900");
    CHECK(sent_only({ { "op", "value" }, { "id", "gold" }, { "value", 900 } }));
    click("gold");
    CHECK(sent_only({ { "op", "trigger" }, { "id", "gold" } }));

    click("diff:value");
    click("diff:choice:Hard");
    const json& diff = menu["tabs"][0]["items"][5];
    CHECK(diff["id"] == "diff");
    CHECK(sent_only({ { "op", "value" }, { "id", "diff" }, { "value", static_cast<int>(diff["choices"][2]["value"].get<double>()) } }));
    CHECK(loathe::overlay::Rows::preview(diff, 7) == "7");  // not in the list: the number shows, not a wrong name

    // Inputs, and typing while a text box has the keyboard.
    click("spawn:input:2");
    sent.clear();
    for (int i = 0; i < 60; i++) frame();  // about a second
    int typing = 0;
    for (auto& s : sent) typing += s.value("op", "") == "typing" && s.value("on", false);
    CHECK(typing >= 2);
    sent.clear();

    type("spawn:input:0", "7");
    CHECK(sent_only({ { "op", "input" }, { "id", "spawn" }, { "index", 0 }, { "value", 7 } }));
    type("spawn:input:0", "2.5");
    CHECK(sent_only({ { "op", "input" }, { "id", "spawn" }, { "index", 0 }, { "value", 2.5 } }));
    click("spawn:input:1");
    CHECK(sent_only({ { "op", "input" }, { "id", "spawn" }, { "index", 1 }, { "value", false } }));
    type("spawn:input:2", "Shield");
    CHECK(sent_only({ { "op", "input" }, { "id", "spawn" }, { "index", 2 }, { "value", "Shield" } }));
    click("spawn:input:3");
    click("spawn:choice:Common");
    CHECK(sent_only({ { "op", "input" }, { "id", "spawn" }, { "index", 3 }, { "value", 1 } }));
    click("spawn");
    CHECK(sent_only({ { "op", "trigger" }, { "id", "spawn" } }));

    // Reset needs a second click within 3 seconds.
    click("reset");
    CHECK(take().empty());
    now += 3100;
    frames();
    click("reset");
    CHECK(take().empty());
    click("reset");
    CHECK(sent_only({ { "op", "reset" } }));

    // Unavailable rows show their reason and send nothing.
    click("subtab:0/14");
    CHECK(drawn("away") && !drawn("diff"));
    CHECK(drawn("reason:away") && drawn("reason:closed") && drawn("reason:deleted-one"));
    take();
    click("away");
    click("away:value", .9f);
    click("closed");
    CHECK(take().empty());
}

// The header drags the menu, the corner sizes it, and neither lets it leave the screen.
void placing()
{
    fresh();
    auto& io = ImGui::GetIO();
    auto drag = [&](const std::string& key, ImVec2 by) {
        const ImVec2 from(at[key].Min.x + 20 < at[key].Max.x ? at[key].Min.x + 20 : at[key].GetCenter().x, at[key].GetCenter().y);
        io.AddMousePosEvent(from.x, from.y);
        frames();
        io.AddMouseButtonEvent(0, true);
        frames();
        io.AddMousePosEvent(from.x + by.x, from.y + by.y);
        frames();
        io.AddMouseButtonEvent(0, false);
        frames();
        io.AddMousePosEvent(-1000, -1000);
        frames();
    };
    const ImRect before = at["header"];
    drag("header", ImVec2(100, 50));
    auto a = take();
    CHECK(a.size() == 1 && a[0]["op"] == "place" && a[0]["x"] > 0 && a[0]["x"] <= 1 && a[0]["y"] > 0 && a[0]["scale"] == 1.0);
    CHECK(std::fabs(at["header"].Min.x - before.Min.x - 100) < 2);  // stays there before the runtime answers
    drag("header", ImVec2(9000, 9000));
    CHECK(at["header"].Max.x <= io.DisplaySize.x && at["header"].Min.y < io.DisplaySize.y);
    a = take();
    CHECK(a.size() == 1 && a[0]["x"] == 1.0 && a[0]["y"] == 1.0);

    menu["place"] = { { "x", 0 }, { "y", 0 }, { "scale", 1 } };
    fresh();
    const float width = at["header"].GetWidth();
    drag("grip", ImVec2(120, 0));
    a = take();
    CHECK(a.size() == 1 && a[0]["op"] == "place" && a[0]["scale"] > 1.1 && a[0]["scale"] <= 1.6);
    CHECK(at["header"].GetWidth() > width + 60);
    click("grip");
    click("grip");
    take();
    frames(30);
    click("grip");
    sent.clear();
    io.AddMousePosEvent(at["grip"].GetCenter().x, at["grip"].GetCenter().y);
    frames();
    for (int i = 0; i < 2; i++) {
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    }
    io.AddMousePosEvent(-1000, -1000);
    frames();
    a = take();
    CHECK(!a.empty() && a.back() == json({ { "op", "place" }, { "x", -1.0 }, { "y", -1.0 }, { "scale", 1.0 } }));

    // Saved on a bigger screen: still all of it on this one.
    menu["place"] = { { "x", 1 }, { "y", 1 }, { "scale", 1.6 } };
    const ImVec2 was = io.DisplaySize;
    io.DisplaySize = ImVec2(640, 480);
    fresh();
    CHECK(at["header"].Min.x >= 0 && at["header"].Max.x <= 640 && at["header"].Min.y >= 0 && at["grip"].Max.y <= 480);
    io.DisplaySize = was;
    menu.erase("place");

    fresh();
    click("close");
    CHECK(sent_only({ { "op", "close" } }));
    click("tab:1");
    CHECK(!drawn("section:0/1") && drawn("section:1/0/Player"));
    click("tab:0");
    CHECK(drawn("speed:value"));

    // Ctrl and click on a slider types the number.
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    click("speed:value", .2f);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frames();
    take();
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiKey_A, true);
    frames();
    io.AddKeyEvent(ImGuiKey_A, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frames();
    io.AddInputCharactersUTF8("3");
    frames();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frames();
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frames();
    CHECK(sent_only({ { "op", "value" }, { "id", "speed" }, { "value", 3 } }));
}
}

void press(ImGuiKey key)
{
    auto& io = ImGui::GetIO();
    io.AddKeyEvent(key, true);
    frames();
    io.AddKeyEvent(key, false);
    frames();
}

// Wanders with the arrows (always the same way) until the ring is on the named control.
bool walk_to(const std::string& name)
{
    unsigned seed = 1;
    for (int i = 0; i < 1500; i++) {
        if (rows->focused_name == name) return true;
        seed = seed * 1103515245u + 12345u;
        const ImGuiKey keys[] = { ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow, ImGuiKey_RightArrow };
        press(keys[seed >> 16 & 3]);
    }
    std::printf("  never reached %s, stopped at %s\n", name.c_str(), rows->focused_name.c_str());
    return false;
}

void keyboard()
{
    press(ImGuiKey_Enter);
    CHECK(take().empty());  // no ring yet, so Enter does nothing
    CHECK(walk_to("search"));
    press(ImGuiKey_Enter);
    frames();
    CHECK(ImGui::GetIO().WantTextInput);
    press(ImGuiKey_DownArrow);
    CHECK(rows->focused_name == "search");  // the box keeps the keys
    take();
    press(ImGuiKey_Escape);
    CHECK(!ImGui::GetIO().WantTextInput && take().empty());  // leaves the box, the menu stays
    press(ImGuiKey_Escape);
    CHECK(sent_only({ { "op", "close" } }));

    CHECK(walk_to("speed:star"));
    take();  // wandering over sliders changes them
    press(ImGuiKey_Enter);
    CHECK(sent_only({ { "op", "favorite" }, { "id", "speed" }, { "on", true } }));
    press(ImGuiKey_RightArrow);
    CHECK(rows->focused_name == "speed:pin");
    CHECK(walk_to("jumps:plus"));
    take();
    press(ImGuiKey_Space);
    auto sent_now = take();
    CHECK(sent_now.size() == 1 && sent_now[0]["op"] == "value" && sent_now[0]["id"] == "jumps");
}

// Moves the mouse onto a control and leaves it there.
void point(const std::string& key)
{
    ImGui::GetIO().AddMousePosEvent(at[key].GetCenter().x, at[key].GetCenter().y);
    frames();
}

void away()
{
    ImGui::GetIO().AddMousePosEvent(-1000, -1000);
    frames();
}

// Pieces fold, stars hide, one search finds everything, the item list and Remove.
void pieces(const json& base)
{
    auto feature = [](const char* id, const char* text, bool button) {
        return json{ { "type", "feature" }, { "id", id }, { "text", text }, { "enabled", false }, { "available", true }, { "button", button },
                     { "control", "none" }, { "favorite", false }, { "pinned", false }, { "hotkey", "" }, { "inputs", json::array() } };
    };
    auto list = [](const char* key, const char* title, int count, const char* word) {
        json rows = json::array();
        for (int i = 0; i < count; i++) rows.push_back({ { "name", std::string(word) + " " + std::to_string(i) }, { "value", i } });
        return json{ { "type", "grid" }, { "key", key }, { "title", title }, { "columns", 3 }, { "feature", "give" }, { "available", true },
                     { "source", { { "kind", "typed" } } }, { "rows", rows },
                     { "inputs", json::array({ { { "index", 1 }, { "name", "Amount" }, { "kind", "number" }, { "value", 1 } } }) } };
    };
    json m = base;
    m.erase("credit");
    m["width"] = 460;
    m["look"]["layout"].update({ { "pages", "top" }, { "columns", 1 }, { "details", false }, { "split", false }, { "height", 1500 } });
    m["tabs"] = json::array({
        { { "name", "Main" }, { "items", json::array({ feature("a", "Fly", false), feature("act", "Heal", true), list("0/2", "", 20, "Potion"),
              { { "type", "spots" }, { "available", true }, { "back", false }, { "spots", json::array({ { { "index", 0 }, { "name", "Door" }, { "map", "Cave" } } }) } },
              { { "type", "esp" }, { "id", "e" }, { "on", false }, { "available", true }, { "range", 100 } } }) } },
        { { "name", "More" }, { "items", json::array({ list("1/0", "Animals", 3, "Zebra") }) } } });
    menu = loathe::overlay::with_own_pages(m);
    now += 10000;
    fresh();
    ImGui::GetIO().AddMousePosEvent(-1000, -1000);
    frames();

    // Folded at first; a click and Enter open.
    CHECK(drawn("piece:grid:0/2") && drawn("piece:spots") && drawn("piece:e") && drawn("world:e"));
    CHECK(!drawn("tile:0") && !drawn("spot:save") && !drawn("e:value") && !drawn("grid:search:0/2"));
    click("piece:e");
    CHECK(drawn("e:value") && take().empty());
    click("world:e");
    CHECK(sent_only({ { "op", "enabled" }, { "id", "e" }, { "on", true } }));
    click("piece:spots");
    CHECK(drawn("spot:save") && !drawn("spot:back") && drawn("spot:go:0"));
    click("piece:spots");
    CHECK(!drawn("spot:save"));
    CHECK(walk_to("piece:spots"));
    take();
    press(ImGuiKey_Enter);
    CHECK(drawn("spot:save") && take().empty());

    // Remove asks first.
    click("spot:remove:0");
    CHECK(take().empty() && drawn("confirm:yes") && !drawn("spot:go:0"));
    click("confirm:no");
    CHECK(take().empty() && drawn("spot:go:0"));
    click("spot:remove:0");
    click("confirm:yes");
    CHECK(sent_only({ { "op", "spot.remove" }, { "index", 0 } }));

    // Star and pin: under the mouse or the ring only, and they move nothing.
    fresh();
    away();
    CHECK(!drawn("a:marks") && !drawn("act:marks"));
    const ImRect name_control = at["a"], star_at = at["a:star"], below = at["act"];
    point("a");
    CHECK(drawn("a:marks") && !drawn("act:marks"));
    CHECK(at["a"].Min.x == name_control.Min.x && at["act"].Min.y == below.Min.y && at["a:star"].Min.x == star_at.Min.x);
    CHECK(star_at.Max.x <= name_control.Min.x && at["a:pin"].Max.x <= name_control.Min.x);
    away();
    CHECK(!drawn("a:marks"));
    CHECK(walk_to("act"));
    frames();
    CHECK(drawn("act:marks") && !drawn("a:marks"));
    take();
    press(ImGuiKey_LeftArrow);
    CHECK(rows->focused_name == "act:pin");

    // Items: a plain list without pictures, its own search above 12 rows, Use on the picked line.
    fresh();
    click("piece:grid:0/2");
    CHECK(drawn("grid:search:0/2") && !drawn("grid:run:0/2") && !drawn("give:input:1"));
    CHECK(at["tile:1"].Min.y >= at["tile:0"].Max.y && at["tile:0"].GetWidth() > 300);  // no tiles, whatever columns says
    click("tile:2", .2f);
    CHECK(drawn("grid:run:0/2") && drawn("give:input:1"));
    CHECK(at["grid:run:0/2"].GetCenter().y > at["tile:2"].Min.y && at["grid:run:0/2"].GetCenter().y < at["tile:2"].Max.y);
    take();
    click("grid:run:0/2");
    CHECK(sent_only({ { "op", "grid.run" }, { "item", "0/2" }, { "row", 2 }, { "name", "Potion 2" } }));

    // The search at the top finds an item in a folded list on another page, and opens it on the match.
    fresh();
    type("search", "zebra 1");
    CHECK(drawn("piece:grid:1/0") && drawn("tile:1") && !drawn("tile:0") && !drawn("grid:search:1/0") && !drawn("piece:spots"));
    take();
    click("tile:1", .2f);
    click("grid:run:1/0");
    CHECK(sent_only({ { "op", "grid.run" }, { "item", "1/0" }, { "row", 1 }, { "name", "Zebra 1" } }));
    fresh();
    type("search", "teleport");
    CHECK(drawn("piece:spots") && !drawn("piece:grid:0/2") && !drawn("a"));
    fresh();
    click("tab:1");
    click("piece:grid:1/0");
    CHECK(drawn("tile:0") && !drawn("grid:search:1/0"));  // 3 rows
}

int main(int argc, char** argv)
{
    const json source = json::parse(std::ifstream(argc > 1 ? argv[1] : "menu_rows.json"));
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1600, 4000);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;

    // Every control works in every layout.
    struct Layout { const char* pages; int columns; bool details, split; int width; };
    for (const Layout l : { Layout{ "top", 1, false, false, 500 }, { "left", 1, false, false, 640 }, { "top", 1, true, false, 760 },
                            { "bottom", 2, false, true, 820 }, { "top", 2, true, false, 1100 }, { "right", 1, true, true, 860 } }) {
        const int before = failures;
        menu = source;
        menu["width"] = l.width;
        menu["look"]["layout"].update({ { "pages", l.pages }, { "columns", l.columns }, { "details", l.details }, { "split", l.split }, { "height", 1200 } });  // tall enough that nothing scrolls out of reach
        now += 10000;
        fresh();
        controls(l.details);
        if (failures != before) std::printf("  in layout %s, %d columns, details %d, split %d\n", l.pages, l.columns, l.details, l.split);
    }

    menu = source;
    menu["look"]["layout"]["height"] = 1200;
    now += 10000;
    fresh();
    keyboard();
    pieces(source);

    menu = source;
    menu.erase("look");  // older data draws with the defaults
    menu.erase("place");
    placing();

    rows.reset();
    ImGui::DestroyContext();
    std::printf("%d failures\n", failures);
    return failures != 0;
}
