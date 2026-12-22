# Seer

A modding SDK that builds into one proxy DLL (`version.dll` by default). The universal build works in Unity (Mono and IL2CPP), Unreal, Godot (GDScript and C#), .NET and custom engine games, and can be renamed to `winmm.dll`, `dinput8.dll`, `dxgi.dll` or `d3d9.dll` for games that do not load `version.dll`. Drop it next to a game's exe and you get:

- **Export forwarding.** The game still gets the real `version.dll` functions. Unknown exes only forward and do nothing else.
- **Self-healing offsets.** Targets are found by several anchors (signatures, string refs, RTTI). When an update moves something, the runtime finds it again, re-binds it live, and writes a dated dump you can review and save.
- **Seer, a local web dashboard.** Finds the game's engine, version and graphics API by itself. Discover lists likely cheats by name, Find a value scans memory for a number you can see, and the Explorer browses and searches the whole game. Save what works as features.
- **An in-game menu builder.** Lay out your features, preview them, and send the menu to the game. Seer uses ImGui on DirectX 9, 11 and 12, Vulkan and OpenGL, Unity IMGUI in Mono games, and Godot UI in Godot C# games.
- **Dumpers.** Unity Mono, IL2CPP (runtime declarations and validated metadata when available, plus `script.json` for IDA and Ghidra), .NET and Godot C#, Unreal (Dumper-7 style SDK headers), Godot, and a native scan for any game: modules, exports, RTTI classes, strings and an offsets scaffold. Written to a `dump` folder next to the DLL.
- **In-game status text.** The top left of the game shows the dashboard key and whether it is ready. Ctrl+F7 hides it.
- **User-made features.** Freeze, set, scale, clamp, byte patch or call. Saved in `mod_features.json` with hotkeys. They show up in your in-game menu's "Self-found" tab.
- **Hooks.** MinHook (default) or SafetyHook.
- **Unity Mono support.** A C# bridge plus Harmony, embedded in the DLL.
- **Unity IL2CPP support.** Scene objects, components, properties, structs, enums and calls with arguments, read through the game's own `il2cpp_` functions. Calls run on the game's main thread.
- **Unreal Engine 3, 4 and 5.** Seer measures the memory layout in the running game, so there are no per-version offsets to set. It reads and edits properties, structs and array elements, and calls functions with values.
- **.NET and Godot C# support.** The same C# bridge, loaded into the game's .NET runtime.
- **GDScript support.** In Godot 4.1 and later, Seer reads and edits script variables, runs methods and makes features through Godot's own extension interface, with no offsets to find. Older Godot versions need a SceneTree address by hand.
- **32-bit games.** A `win32-universal` build for old 32-bit games.

By loathe. GPL-3.0.

![Start here](docs/screenshots/20-start-here.png)

## Quick start

Needs CMake 3.25+, Ninja, MinGW-w64 (or Visual Studio 2022 or later), and Node 20.19 or 22.12+ for the first dashboard build.

```sh
npm ci --prefix dashboard
cmake --preset win64-native
cmake --build build/win64-native
```

The native preset is for the bundled ExampleGame fixture. For other supported games, use the universal preset listed below. Press **Ctrl+F8** to open the dashboard. Keep the browser link private.

| Preset | What it builds |
| --- | --- |
| `win64-native` | x64, native game example, MinHook |
| `win64-native-safetyhook` | x64, SafetyHook instead of MinHook |
| `win32-native` | x86 build |
| `win64-unity` | x64 with the C# bridge and Harmony (needs `mcs` or `dotnet`) |
| `win64-bundle` | all example games in one DLL |
| `win64-universal` | x64 for any game: detects the engine itself, includes the C# bridge and the ImGui overlay |
| `win32-universal` | the same for 32-bit games |
| `*-msvc` | the same with Visual Studio (any version from 2022). For example, `cmake --preset win64-universal-msvc`, then `cmake --build --preset win64-universal-msvc` |

## Files next to the game

| File | What it is |
| --- | --- |
| `seer.ini` | Settings: accent color, port, idle timeout, repair policy, hotkeys, in-game text, log level. An old `loathe.ini` is renamed to this once |
| `seer.log` | This run's log. The last run is kept as `seer.prev.log` |
| `mod_offsets.json` | Your offsets. Overrides the defaults built into the DLL |
| `mod_offsets(YYYY-MM-DD_HH-MM-SS).json` | A dump written after a repair. Not loaded until you press Save |
| `mod_features.json` | Features you made in the dashboard |
| `mod_menu.json` | The in-game menu layout from the Menu Builder |
| `dump/` | Output of the Dumper page. Safe to delete |

Any of these can be deleted or hand-edited. A missing file means defaults. A broken file is moved to `*.broken.<date>.*`, a clean one is written from what still loaded, and the last good copy stays as `.bak`.

## Docs

- [User guide](docs/user-guide.md): Seer, page by page
- [Adding a game](docs/adding-a-game.md): `games/<name>/`, offsets, hooks
- [Offsets format](docs/offsets-format.md): `mod_offsets.json` and how repair works
- [Use it in your menu](docs/use-in-your-menu.md): the SDK as a dependency, `loathe_add_mod()`
- [Menu integration](docs/menu-integration.md): the Self-found tab for ImGui, other native menus and Unity C#
- [Beginner review](docs/beginner-review.md): pain points from a first-time user and what changed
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

Uses MinHook (BSD-2), SafetyHook (Boost 1.0), Zydis (MIT), Harmony (MIT), Dear ImGui (MIT), the Vulkan headers (MIT), nlohmann/json (MIT), React (MIT) and TanStack Virtual (MIT). Their license texts are in [THIRD_PARTY_NOTICES](THIRD_PARTY_NOTICES.md).

The way Seer measures Unreal layouts follows [Dumper-7](https://github.com/Encryqed/Dumper-7). No code was copied. The test layouts come from [UE4SS](https://github.com/UE4SS-RE/RE-UE4SS).

This is an unofficial tool and is not affiliated with any game or publisher. Use it on games you own, offline or where mods are allowed.

## License

GPL-3.0. See [LICENSE](LICENSE).
