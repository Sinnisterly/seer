# Adding a game

Each game is a folder under `games/`:

```
games/my-game/
  game.json      required
  offsets.json   optional default offsets
  *.cpp          optional hooks and game code
```

## game.json

```json
{
  "id": "my-game",
  "display": "My Game",
  "engine": "native",
  "exes": ["MyGame.exe", "MyGame-Win64-Shipping.exe"]
}
```

`engine` is one of these:

- `native`
- `unity`, `unity-mono`, `unity-il2cpp`
- `unreal`, `ue3`, `ue4`, `ue5`. Use `ue3` for Unreal Engine 3, because `unreal` starts with the UE4 and 5 layouts.
- `godot`, `godot3`, `godot4`
- `dotnet`
- `detect`, to let Seer work it out from the game's files

Unity Mono, .NET and Godot C# games also need the C# bridge. Build with `-DLOATHE_WITH_MANAGED=ON`, and in your own project pass `MANAGED` to `loathe_add_mod()`.

Exe names are not case sensitive. If the running exe is not listed for any game in the DLL, it only forwards exports and does nothing else.

## Build it

Add the folder name to the build:

```sh
cmake --preset win64-native -DLOATHE_GAMES="my-game"
cmake --build build/win64-native
```

Several games can share one DLL: `-DLOATHE_GAMES="my-game;other-game"`.

## Game code

```cpp
#include <loathe/sdk.hpp>

namespace {
using TakeDamageFn = int (*)(void*, int);
TakeDamageFn g_original = nullptr;

int take_damage(void* self, int amount) { return g_original(self, amount / 2); }
}

LOATHE_ON_READY("my-game")
{
    uintptr_t at = loathe::targets::address("Player.TakeDamage");
    if (!at) return;  // broken: the hook stays off, the rest still works
    if (loathe::hooks::create("Half damage", at, &take_damage, &g_original))
        loathe::hooks::enable("Half damage");
}

LOATHE_ON_SHUTDOWN("my-game")
{
    // optional cleanup
}
```

`LOATHE_ON_READY` runs on the worker thread after offsets are resolved, never inside `DllMain`.

Useful calls:

| Call | Does |
| --- | --- |
| `targets::address(name)` | Address of a target or rva, `0` when broken |
| `hooks::create / enable / remove` | Hooks with MinHook or SafetyHook |
| `mem::read<T> / write<T>` | Guarded reads and writes, page protection handled |
| `mem::chain(base, offsets)` | Pointer chains |
| `scan::Pattern::parse / scan::find` | Pattern scanning |
| `log::info / warn / error` | `std::format` style logging to `seer.log` |

## Finding offsets

1. Build with the game listed and an empty or partial `offsets.json`.
2. Open the dashboard (Ctrl+F8). Use the Explorer to find what you want.
3. Click **Pin** on a member to add it to the offsets. Press **Save**.
4. Copy the saved `mod_offsets.json` content into `games/my-game/offsets.json` so it ships as the default.

For native code, add at least two anchors per target (a signature and a string reference work well). That is what lets the runtime heal it after an update.
