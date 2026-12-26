#pragma once
// A readable listing of Unreal script bytecode: Blueprints (UE4, UE5) and UnrealScript (UE3).
#include "self/code.hpp"

#include <span>

namespace loathe::engines {

struct ScriptFormat
{
    bool ue3 = false;
    bool doubles = false;  // UE5 keeps vectors and rotations as doubles
    int pointer = 8;       // 4 in 32-bit UE3 games
};

// What the pointers and names in the code mean in the running game. Empty when the game has no
// such thing, which stops the listing: a wrong read must not be shown as code.
struct ScriptNames
{
    std::function<std::optional<code::Named>(uint64_t)> object;    // functions, classes, assets
    std::function<std::optional<code::Named>(uint64_t)> property;  // variables and fields
    std::function<std::optional<std::string>(int32_t index, int32_t number)> name;  // an FName
};

// Writes the listing to out. Returns why it stopped early, or "".
std::string script_listing(code::Listing& out, std::span<const uint8_t> script, const ScriptFormat& format, const ScriptNames& names);

}
