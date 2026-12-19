# loathe-boilerplate

A modding SDK that builds into one proxy DLL (`version.dll` by default). Drop it next to a game's exe and you get:

- **Export forwarding.** The game still gets the real `version.dll` functions. Unknown exes only forward and do nothing else.
- **Self-healing offsets.** Targets are found by several anchors (signatures, string refs, RTTI). When an update moves something, the runtime finds it again, re-binds it live, and writes a dated dump you can review and save.
- **A local web dashboard.** Browse the game live (Unity, Unreal, Godot or plain native memory), watch values, test edits, and save what works as features.
- **User-made features.** Freeze, set, scale, clamp, byte patch or call. Saved in `mod_features.json` with hotkeys. They show up in your in-game menu's "Self-found" tab.
- **Hooks.** MinHook (default) or SafetyHook.
- **Unity Mono support.** A C# bridge plus Harmony, embedded in the DLL.

By loathe. GPL-3.0.

![Explorer](docs/screenshots/1-explorer-unity.png)

## Quick start

Needs CMake 3.24+, Ninja, MinGW-w64 (or Visual Studio 2022), and Node 20+ for the first dashboard build.

```sh
cmake --preset win64-native
cmake --build build/win64-native
```

Copy `build/win64-native/out/version.dll` next to the game exe and start the game. Press **Ctrl+F8** to open the dashboard. The address is also in `loathe.log`.

| Preset | What it builds |
| --- | --- |
| `win64-native` | x64, native game example, MinHook |
| `win64-native-safetyhook` | x64, SafetyHook instead of MinHook |
| `win32-native` | x86 build |
| `win64-unity` | x64 with the C# bridge and Harmony (needs `mcs` or `dotnet`) |
| `win64-bundle` | all example games in one DLL |
| `*-msvc` | the same with Visual Studio |

## Files next to the game

| File | What it is |
| --- | --- |
| `loathe.ini` | Settings: accent color, port, idle timeout, repair policy, hotkeys, log level |
| `loathe.log` | This run's log. The last run is kept as `loathe.prev.log` |
| `mod_offsets.json` | Your offsets. Overrides the defaults built into the DLL |
| `mod_offsets(YYYY-MM-DD_HH-MM-SS).json` | A dump written after a repair. Not loaded until you press Save |
| `mod_features.json` | Features you made in the dashboard |

Any of these can be deleted or hand-edited. A missing file means defaults. A broken file is moved to `*.broken.<date>.*`, a clean one is written from what still loaded, and the last good copy stays as `.bak`.

## Docs

- [User guide](docs/user-guide.md): the dashboard, tab by tab
- [Adding a game](docs/adding-a-game.md): `games/<name>/`, offsets, hooks
- [Offsets format](docs/offsets-format.md): `mod_offsets.json` and how repair works
- [Use it in your menu](docs/use-in-your-menu.md): the SDK as a dependency, `loathe_add_mod()`
- [Menu integration](docs/menu-integration.md): the Self-found tab for ImGui, other native menus and Unity C#
- [Security](docs/security.md): what the dashboard server allows
- [CHANGELOG](CHANGELOG.md), [CONTRIBUTING](CONTRIBUTING.md)

## Dashboard without a game

```sh
cd dashboard
npm install
npm run dev          # in-browser mock data
npm run build && npm run mock   # Node mock server, same protocol as the DLL
```

## Credits

By loathe. [github.com/Sinnisterly](https://github.com/Sinnisterly) and [ko-fi.com/loathed](https://ko-fi.com/loathed).

Uses MinHook (BSD-2), SafetyHook (Boost 1.0), Zydis (MIT), Harmony (MIT), nlohmann/json (MIT), React (MIT) and TanStack Virtual (MIT).

This is an unofficial tool and is not affiliated with any game or publisher. Use it on games you own, offline or where mods are allowed.

## License

GPL-3.0. See [LICENSE](LICENSE).
