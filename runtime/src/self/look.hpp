// How the menu looks: the "look" part of mod_menu.json, and the pictures and fonts it uses.
#pragma once
#include <functional>
#include <set>
#include <string>
#include <vector>
#include "loathe/json.hpp"

namespace loathe::self {

// Every key filled in and in range, so whoever draws can read it without checking.
// {
//   layout:     { pages: left|right|top|bottom, columns: 1|2, details: bool, split: bool, height: 0 (as tall as its rows) or 200-1400, spacing: 0-20 }
//   colors:     { text, dim, row, field, line }          "#RRGGBB"; the accent is the menu's own "accent"
//   corners:    0-24, border: 0-4, row_opacity: 0-100
//   background: { kind: color|gradient|image, color, color2, angle: 0-359, opacity: 0-100,
//                 texture: none|stripes|dots|grid, strength: 0-100, image: file name or "", fit: stretch|fill|tile }
//   font:       { kind: system|file|game, name: a system font, a saved file, or a path inside the game's folder, size: 12-28 }
//   logo:       file name or ""
//   preset, theme: names the dashboard shows; nothing draws from them
// }
json clean_look(const json& in, const std::function<void(std::string)>& bad);

// A page's icon: a built-in name such as "sword", "file:<saved picture>", or "".
std::string clean_icon(const std::string& icon);

// Saved pictures and fonts, in mod_menu_files next to the DLL, or inside an exported menu.
// Every function throws std::runtime_error with a message for the user.
json files_list();                                      // [{ name, size, kind: image|font }]
std::string file_bytes(const std::string& name);        // empty when missing
bool file_add(const std::string& name, const std::string& data, int part, int parts);  // base64; true when complete
void file_remove(const std::string& name);
json files_packed(const json& layout);                  // { name: base64 } of the files the layout uses
std::set<std::string> files_used(const json& layout);    // names of those files, "" never among them
json game_fonts();                                      // paths of .ttf and .otf files in the game's folder

// The font to draw with: a file on disk, or bytes when the font is inside the DLL.
struct FontSource { std::wstring path; std::string bytes; float size = 17; };
FontSource font_source(const json& look);

// Where the player put the menu and how big: { x, y: 0-1 of the free space, or -1 when never moved; scale: 0.6-1.6 }.
json place();
void set_place(const json& p);

std::string base64_decode(const std::string& in);  // empty when not base64

}
