#pragma once
// The in-game menu built in the dashboard's Menu Builder, saved as mod_menu.json.
//
// Who draws it:
//   - Your own menu, if you call claim(). Draw resolved() in a tab (see imgui_self_found.hpp).
//   - Otherwise the runtime picks: Unity IMGUI in Unity Mono games, Godot UI in Godot
//     C# games, its own ImGui window in DirectX 9, 11, 12, OpenGL and Vulkan games, or a
//     separate Windows overlay when none of those work. The browser pop-out always works.
//     status() says which and why.
#include <cstdint>
#include <string>

#include "json.hpp"

namespace loathe::menu {

json layout();                  // the saved layout
// resolved(), revision() and act() never wait for the game, so a thread that draws can
// call them. resolved() is a copy made a moment after each change.
json resolved();                // layout with live feature state filled in: what renderers draw
uint64_t revision();            // changes whenever resolved() does
bool visible();
void set_visible(bool on);
// A short message at the edge of the screen. kind: "info", "good" or "bad".
void notify(const std::string& text, const std::string& kind = "info");
// Your mod draws the menu itself, inside its own window. Stops the standalone window.
void claim(const std::string& menu_name);
// A click from any renderer: {op:"trigger"|"enabled"|"value"|"hotkey", id, on?, value?, hotkey?},
// {op:"input", id, index, value} (index counts only the row's inputs), {op:"reset"}, or
// {op:"typing", on}, sent again every 500 ms while a text field has focus.
void act(const json& action);
json status();
// Who draws right now: "unity", "imgui", "in-tab" or "none".
std::string renderer();

// The small status text in the game's top left ("Ctrl+F8 opens the web dashboard - Ready").
// {visible, text, state, color}
json hint();

}
