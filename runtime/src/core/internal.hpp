#pragma once
// Runtime internals shared between source files. Not part of the public SDK.
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "loathe/game.hpp"
#include "loathe/json.hpp"

namespace loathe::detail {

struct ModConfig
{
    std::string mod_name;
    bool dashboard = false;
    bool managed = false;
    std::vector<GameInfo> games;
    int game = -1;  // index into games
    bool universal = false;      // built with ANY_GAME
    bool detected = false;       // this game was not listed: its profile was made at startup
    json pack;                   // an exported menu packed on the end of this DLL (player mode), or null
};

ModConfig& mod();
std::string game_build();                       // exe version + PE timestamp
std::optional<std::string> resource(const std::string& name);  // RCDATA bytes

// Pushes an event to connected dashboards.
void emit(const std::string& event, const json& data);
void set_emitter(std::function<void(const std::string&, const json&)> fn);

// Exported menus (pack.cpp). A DLL with a pack runs in player mode: no dashboard,
// menu, features and offsets come from the pack.
enum class Pack { None, Loaded, Damaged };   // Damaged: the export marker is there, the pack is not readable
Pack load_pack(void* self);                  // DllMain only
bool player();
const json& pack_section(const char* name);  // "menu", "features", "offsets", "game"; null when missing
std::string credit();                        // "Made with Seer" in player mode, else empty
std::string export_file_name();              // "version.dll"
std::string build_export(std::string& why);  // empty on failure
// The features that can leave this PC. An address inside a module becomes module + RVA; any other
// raw address means nothing in another run, so those are left out and named in left_out.
json portable_features(std::vector<std::string>* left_out = nullptr);
// What an exported menu and a .seermenu file both hold. The game must be known.
json make_pack(json layout, const json& features, const json& offsets);

// Resolves a native ref (address, module+rva or target, with a pointer chain). features.cpp.
std::optional<uintptr_t> native_ref_address(const json& ref, std::string& why);

// features::set_value for the dashboard: keeps a 64-bit integer exact. features.cpp.
bool set_feature_value(const std::string& id, const json& value);
// Feature changes are written a moment after they are made. This writes them now.
void flush_feature_saves(bool at_exit);
bool feature_save_failed();  // the last write did not work

// For opening a shared menu (features.cpp). Every feature arrives off, and one file write covers them all.
bool valid_feature(const json& def, std::string& why);
std::vector<std::string> add_features(const std::vector<json>& defs);  // all or none; returns the new ids
void turn_off_features(const std::vector<std::string>& ids);          // throws when one cannot be turned off
void remove_features(const std::vector<std::string>& ids);            // turns them off first; all or none
bool opened_feature(const std::string& id);  // still the one add_features last added

// Offset entries in the shape of mod_offsets.json (targets.cpp). add_offsets saves them
// into the file and resolves them; remove_offsets takes the same names out again.
bool valid_offset_target(const json& entry, std::string& why);
void add_offsets(const json& entries);
void remove_offsets(const json& entries);

// Runtime lifecycle (runtime.cpp).
void attach(void* self);
void detach(bool process_exit);
void unity_window_destroyed();
bool shutting_down();
bool dashboard_connected();  // at least one dashboard socket is open

}
