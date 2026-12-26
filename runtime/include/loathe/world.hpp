#pragma once
// Where things are in the game: the camera, the player and the objects of chosen
// classes, for ESP, radar, aim and teleport. Also the rows of game lists and their pictures.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "json.hpp"

namespace loathe::world {

// Unit vectors, engine units, vertical degrees. ortho_height is the full height of the view in engine units.
struct Camera { bool ok = false; double pos[3]{}, right[3]{}, up[3]{}, forward[3]{}; double fov_y = 60; bool ortho = false; double ortho_height = 0; };
// pos is the middle of the object and height its whole size along Frame::up, so it spans
// pos - up*height/2 (feet) to pos + up*height/2 (head). Height 0 means unknown: draw a point.
struct Thing { uint64_t key = 0; int group = 0; double pos[3]{}; double height = 0; float health = -1, health_max = -1; std::string name; };
struct Frame { uint64_t id = 0; Camera camera; bool has_player = false; double player[3]{}; double units_per_meter = 1; bool flat = false; std::vector<Thing> things; std::string note; double up[3]{ 0, 1, 0 }; double cost_read = 0, cost_refresh = 0; };
// cost: milliseconds of game time the last read of the things and the last refresh of the list took.
// up is the game's world up: Unity and Godot 3D +Y, Unreal +Z, Godot 2D -Y (screen up).

// What to sample. [] stops all sampling. groups: [{ref, health?, health_max?, range?}], ref is a class ref as features use.
void want(json groups);
// The last sample, never null. Never waits, so a drawing thread may call it.
std::shared_ptr<const Frame> latest();
// World point to screen pixels. False when behind the camera. A point off screen gives x, y outside 0..w, 0..h.
bool project(const Camera&, double w, double h, const double point[3], double& x, double& y);
json spot_here(std::string& why);                // {pos:[x,y,z], map} read on the game thread, null on failure
bool go(const json& spot, std::string& why);     // refuses another map, NaN, out of range
// look: {yaw ref, pitch ref} for games where Seer cannot turn the camera itself (Unity).
bool aim(const double point[3], double smooth, std::string& why, const json& look = nullptr);

// How many OTHER players are connected, -1 when the engine cannot tell. Asked at most once a second,
// on the game's thread (so it may wait for it). Never throws.
int others();

// Names of a class ref's base classes, nearest first ([] when unknown). May wait for the game's thread.
json class_bases(const json& ref);

// world.status: {supported, camera, player, note, look?:{needed, suggestions:[{label, yaw, pitch}]}}
json status();
json preview(const json& groups);     // world.preview: one Frame as JSON
json list_rows(const json& args);     // list.rows: {source, search?, skip?, limit?, refresh?} -> {rows:[{name,value,index,icon?}], total, note}
json list_icon(const json& args);     // list.icon: {source, value} -> {png} or {note}
void stop();                          // ends the sampling thread, before the engines go away

}
