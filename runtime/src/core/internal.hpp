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

// Resolves a native ref (address, module+rva or target, with a pointer chain). features.cpp.
std::optional<uintptr_t> native_ref_address(const json& ref, std::string& why);

// features::set_value for the dashboard: keeps a 64-bit integer exact. features.cpp.
bool set_feature_value(const std::string& id, const json& value);
// Feature changes are written a moment after they are made. This writes them now.
void flush_feature_saves(bool at_exit);
bool feature_save_failed();  // the last write did not work

// Runtime lifecycle (runtime.cpp).
void attach(void* self);
void detach(bool process_exit);
void unity_window_destroyed();
bool shutting_down();
bool dashboard_connected();  // at least one dashboard socket is open

}
