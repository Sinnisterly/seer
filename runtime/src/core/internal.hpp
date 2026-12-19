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
};

ModConfig& mod();
std::string game_build();                       // exe version + PE timestamp
std::optional<std::string> resource(const std::string& name);  // RCDATA bytes

// Pushes an event to connected dashboards.
void emit(const std::string& event, const json& data);
void set_emitter(std::function<void(const std::string&, const json&)> fn);

// Resolves a native ref (address, module+rva or target, with a pointer chain). features.cpp.
std::optional<uintptr_t> native_ref_address(const json& ref, std::string& why);

// Runtime lifecycle (runtime.cpp).
void attach(void* self);
void detach(bool process_exit);
bool shutting_down();

}
