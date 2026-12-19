#pragma once
// Per-game hooks. A game module is a folder under games/ with game.json,
// offsets.json and optional .cpp files. Code in those files can run when the
// runtime is ready:
//
//   LOATHE_ON_READY("my-game")
//   {
//       auto hp = loathe::targets::address("Player.Health");
//       ...
//   }
#include <string>
#include <vector>

#include "config.hpp"

namespace loathe {

struct GameInfo
{
    std::string id;
    std::string display;
    std::string engine;  // native, unity, unreal, godot
    std::vector<std::string> exes;
};

const GameInfo* current_game();     // nullptr when this exe is not a known game
std::vector<GameInfo> known_games();

using GameFn = void (*)();
struct GameCallbacks
{
    GameCallbacks(const char* game_id, GameFn on_ready, GameFn on_shutdown = nullptr);
};

namespace detail {
void run_ready(const std::string& game_id);
void run_shutdown(const std::string& game_id);
}

}

#define LOATHE_ON_READY_(game, fn)                                         \
    static void fn();                                                      \
    static ::loathe::GameCallbacks LOATHE_CAT(fn, _reg){ game, &fn };      \
    static void fn()
#define LOATHE_ON_READY(game) LOATHE_ON_READY_(game, LOATHE_CAT(loathe_ready_, __COUNTER__))

#define LOATHE_ON_SHUTDOWN_(game, fn)                                         \
    static void fn();                                                         \
    static ::loathe::GameCallbacks LOATHE_CAT(fn, _reg){ game, nullptr, &fn }; \
    static void fn()
#define LOATHE_ON_SHUTDOWN(game) LOATHE_ON_SHUTDOWN_(game, LOATHE_CAT(loathe_shutdown_, __COUNTER__))
