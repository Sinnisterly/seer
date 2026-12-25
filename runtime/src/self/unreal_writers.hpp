#pragma once
// Unreal's dump formats: a C++ SDK, offsets files, disassembler scripts and a .usmap.
// Fed only by the type list and Engine::dump_facts(), so it runs without a game.
#include "self/writers.hpp"

namespace loathe::self {

// formats: any of "sdk", "offsets", "ida", "usmap".
std::unique_ptr<Writer> unreal_writer(const std::filesystem::path& dump, const json& facts, const Formats& formats);
}
