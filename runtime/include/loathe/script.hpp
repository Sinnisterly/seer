#pragma once
// Lua scripts for menu makers. Scripts run on Seer's own thread and reach the game only through
// refusal() below. What they draw and the controls they make are handed to renderers as copies.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "json.hpp"

namespace loathe {
class Engine;
}

namespace loathe::script {

// Screen pixels from the top left. color is 0xRRGGBB.
struct Shape
{
    enum Kind : uint8_t { Text, Box, Line, Circle } kind = Text;
    float a = 0, b = 0, c = 0, d = 0;  // Text x,y. Box x,y,w,h. Line x1,y1,x2,y2. Circle x,y,radius.
    uint32_t color = 0xffffff;
    std::string text;
};

// What every running script draws right now. Never waits, so a drawing thread may call it.
std::shared_ptr<const std::vector<Shape>> latest_shapes();
void set_screen(float width, float height);  // what d.width and d.height report

// [{id, kind:"script"|"button"|"toggle"|"slider", title, on?, value?, min?, max?}]: one "script" row
// (its on/off switch) for every script in the menu, then what running scripts made. Never waits.
std::shared_ptr<const json> latest_rows();
void act(const std::string& row_id, const json& value = nullptr);  // never waits

#ifdef IMGUI_VERSION
// Call once a frame from the thread that draws with ImGui.
inline void paint_shapes(ImDrawList* out)
{
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    set_screen(screen.x, screen.y);
    const auto shapes = latest_shapes();
    for (const Shape& s : *shapes) {
        const ImU32 color = IM_COL32((s.color >> 16) & 255, (s.color >> 8) & 255, s.color & 255, 255);
        if (s.kind == Shape::Text) out->AddText(ImVec2(s.a, s.b), color, s.text.c_str());
        else if (s.kind == Shape::Box) out->AddRect(ImVec2(s.a, s.b), ImVec2(s.a + s.c, s.b + s.d), color);
        else if (s.kind == Shape::Line) out->AddLine(ImVec2(s.a, s.b), ImVec2(s.c, s.d), color);
        else out->AddCircle(ImVec2(s.a, s.b), s.c, color);
    }
}
#endif

// Why a script may not touch this, or null when it may. chain is the object's class and every
// base class (Engine::script_chain), member is what is being read, written or called, or "".
const char* refusal(const std::string& engine, const json& chain, const std::string& member);

// Tests stand in their own engines. An empty list goes back to the game's.
void test_engines(std::vector<Engine*> list);

// seer.notify goes here. The log gets it either way.
void on_notify(std::function<void(const std::string&)> show);

void start();
void shutdown();  // stops every script and ends the thread, before the engines go away

// api: script.run, script.stop, script.check, script.log
json run(const std::string& text, const std::string& id);  // {id}, throws with the syntax error
void stop(const std::string& id);
json check(const std::string& text);                       // {ok, line?, error?}
json log_since(uint64_t since);                            // {lines, running, next}

// Menu items {type:"script", id, title, text}.
bool clean_item(const json& in, json& out);                // false: not a usable script item
json in_layout(const json& layout);                        // [{title, text}]
void keep_on(json& layout);                                // drops scripts this player has not turned on

}
