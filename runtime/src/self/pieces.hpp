// The ready-made menu pieces (grid, spots, ESP, radar, aim) and what every menu gets
// for free: favorites, pinned rows, profiles and notifications.
#pragma once
#include <functional>
#include <string>

#include "features/hotkey.hpp"
#include "loathe/json.hpp"

namespace loathe::self {

// menu.cpp's clean(): fills item from in, or returns false after telling bad why.
bool clean_piece(const json& in, const std::string& type, json& item, const std::function<void(std::string)>& bad);
// Adds what a renderer needs to each piece of a resolved menu, and the player's choices.
// sample: also tell the world sampler and the aim thread what the menu uses now.
void resolve_pieces(json& drawn, bool sample);
// The menu.act operations of this file. False when op is not one of them.
bool act_piece(const json& a);
// Publishes the menu again: notices changed or something arrived from the game.
void menu_touch();
json notices();             // at most 4, 3 seconds each
bool notices_expired();     // true once, when a notice has just run out
// The same menu with pieces as plain rows, for the Unity and Godot fallback menus.
json simple_menu(const json& m);
void aim_tick();
void set_aim_keys(bool (*down)(const hotkey::Key&));  // tests: who says the aim key is down
void set_screen(float w, float h);
// An item's picture, asked for by a drawing thread. "" until it has arrived.
std::string icon_name(const json& source, const json& value);
std::string icon_bytes(const std::string& name);

}
