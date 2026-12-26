# Seer

A modding SDK that builds into one proxy DLL (`version.dll` by default). The universal build works in Unity (Mono and IL2CPP), Unreal, Godot (GDScript and C#), .NET and custom engine games, and can be renamed to `winmm.dll`, `dinput8.dll`, `dxgi.dll` or `d3d9.dll` for games that do not load `version.dll`. Drop it next to a game's exe and you get:

- **Export forwarding.** The game still gets the real `version.dll` functions. Unknown exes only forward and do nothing else.
- **Self-healing offsets.** Targets are found by several anchors (signatures, string refs, RTTI). When an update moves something, the runtime finds it again, re-binds it live, and writes a dated dump you can review and save.
- **Seer, a local web dashboard.** Finds the game's engine, version and graphics API by itself. Discover lists likely cheats by name, Find a value searches the game's objects or all of memory for a number you can see, and the Explorer browses and searches the whole game and shows what uses each value or function. Save what works as features.
- **An in-game menu builder.** Lay out your features, preview them, and send the menu to the game. Pick a layout and a theme, then change the colors, background, font, icons and logo. Seer draws it on DirectX 9, 11 and 12, Vulkan and OpenGL. In other games the menu opens in a window on top.
- **Ready-made menu pieces.** Items, Teleport, ESP, radar and aim assist for single player games, plus search, favorites, pins, profiles and notices in every menu. Which pieces work depends on the engine.
- **Lua scripts** for menus, with a limited set of functions.
- **View code and watch calls.** See what a function does as C#, Blueprint steps, GDScript or assembly, and see when it runs.
- **Menus you can share.** Export a DLL for players, or a menu file that other menu makers can open in Seer and build on.
- **Dumpers.** Unity Mono, .NET and Godot C# as readable code. IL2CPP adds `il2cpp.h`, signatures and text for IDA and Ghidra. Unreal gets a C++ SDK with callable functions, global offsets, function addresses and a `.usmap` file. There are Godot scripts too, and a native scan for any game: modules, exports, C++ classes, strings and a starter file of offsets. After a game update, Seer shows what changed. Everything goes in a `dump` folder next to the DLL.
- **In-game status text.** The top left of the game shows the dashboard key and whether it is ready. Ctrl+F7 hides it.
- **User-made features.** Freeze, set, scale, clamp, byte patch or call. Saved in `mod_features.json` with hotkeys. They show up in your in-game menu's "Self-found" tab.
- **Hooks.** MinHook (default) or SafetyHook.
- **Unity Mono support.** A C# bridge plus Harmony, embedded in the DLL.
- **Unity IL2CPP support.** Scene objects, components, properties, structs, enums and calls with arguments, read through the game's own `il2cpp_` functions. Calls run on the game's main thread.
- **Unreal Engine 3, 4 and 5.** For UE4 and 5, Seer measures the memory layout in the running game, so there are no per-version offsets to set. For UE3 it measures the layout in 64-bit games, and in 32-bit games that do not fit the usual one. When the usual scan finds nothing, Seer follows known engine texts in the game to the same data. Seer reads and edits properties, structs and array elements, and calls functions with values.
- **.NET and Godot C# support.** The same C# bridge, loaded into the game's .NET runtime.
- **GDScript support.** In Godot 4.1 and later, Seer reads and edits script variables, runs methods and makes features through Godot's own extension interface, with no offsets to find. Older Godot versions need a SceneTree address by hand.
- **32-bit games.** A `win32-universal` build for old 32-bit games.

By loathe. GPL-3.0.

![Start here](docs/screenshots/20-start-here.png)

## What Seer does on your PC, and why antivirus tools flag it

Seer does the same kinds of things some harmful programs do, so antivirus tools may flag or remove it:

- It is a DLL that the game loads because it has the name of a Windows system DLL, such as `version.dll`. It passes the real functions on.
- It reads and changes the game's memory.
- It hooks functions in the game, which means it redirects them through its own code.
- It opens a dashboard that only this PC can reach. The server listens on `127.0.0.1` and every request needs a random key made for that run. See [Security](docs/security.md).
- It starts one helper program to show C# code.

About the helper:

- It is built on the ILSpy decompiler engine (ICSharpCode.Decompiler, MIT license).
- It starts only when someone opens C# code.
- Seer writes it to `seer_helper/<hash>/` in its data folder, which is the game's folder, or `%AppData%\Seer\<game>\` when that one is not writable.
- Before each start, Seer checks every file of the helper by SHA-256 against the copy inside the DLL. A changed file is not run.
- It talks to Seer over private pipes, with no window.
- It opens only code files inside the game's folder. It has no code that writes files or uses the network.
- It closes when the game closes.
- Exported player DLLs do not contain it.
- Its source is in [managed/SeerCode](managed/SeerCode). Building Seer with the .NET SDK builds it too. A build without the SDK has no C# view.

To check that a download is the one built from this source, see [how to check a download](#use-the-ready-made-dll). Each release also lists SHA-256 hashes in `SHA256SUMS.txt`.

## Quick start

### Use the ready-made DLL

1. Download the 64-bit (`win64`) or 32-bit (`win32`) zip from the [Releases page](https://github.com/Sinnisterly/Seer/releases) and unzip it. Pick the one that matches the game, not your PC.
2. Put `version.dll` next to the game's exe. Some games need [another name](docs/user-guide.md#which-file-to-use).
3. Start the game and press **Ctrl+F8** to open the dashboard. Keep the browser link private.

To check a download, run `gh attestation verify <file> -R Sinnisterly/seer` with the [GitHub CLI](https://cli.github.com) on the zip or on the DLL inside it, or compare its SHA-256 (`Get-FileHash <file>`) with the release's `SHA256SUMS.txt`. The first shows that GitHub Actions built the file from this repository's source. The second only shows that your copy matches the release. Neither is a Windows code signature, so SmartScreen and antivirus warnings can still appear.

### Build it yourself

You need:

- CMake 3.25+ and Git
- Node 20.19 or 22.12+ for the dashboard
- the .NET SDK or `mcs` (Mono) for the C# bridge
- Visual Studio 2022 or later with C++, or MinGW-w64 and Ninja
- an internet connection for the first build

With Visual Studio:

```sh
npm ci --prefix dashboard
cmake --preset win64-universal-msvc
cmake --build --preset win64-universal-msvc
```

The DLL is `build/win64-universal-msvc/out/Release/version.dll`.

With MinGW:

```sh
npm ci --prefix dashboard
cmake --preset win64-universal
cmake --build build/win64-universal
```

The DLL is `build/win64-universal/out/version.dll`.

For 32-bit games, use `win32` in place of `win64`. MinGW then needs its i686 compilers.

### Other presets

`win64-native` is only for the bundled ExampleGame fixture.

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
| `mod_menu_files/` | Pictures and fonts you added to the menu |
| `seer_menu.json` | Where you moved the menu in the game, and its size |
| `mod_scripts.json` | Which scripts you turned on or off |
| `seer_helper/` | The C# code reader, written when you first view C# code |
| `dump/` | Output of the Dumper page. Safe to delete |

Any of these can be deleted or hand-edited. A missing file means defaults. A broken file is moved to `*.broken.<date>.*`, a clean one is written from what still loaded, and the last good copy stays as `.bak`.

## Known limits

- Do not use Seer in online games or games with anti-cheat. You risk a ban.
- The DLLs are not signed, so antivirus software may flag or remove them.
- This beta is built and tested with Visual Studio only. The MinGW builds are untested.
- A 64-bit DLL does not load in a 32-bit game, or the other way around. The game then fails to start with error 0xc000007b. Use the other DLL.
- IL2CPP: obfuscated names stay obfuscated. If a game hides the `il2cpp_` functions, 64-bit games get other ways to find them; if none can be trusted, and in 32-bit games, the Explorer stays off.
- GDScript games on Godot older than 4.1: Seer only reads values at offsets you enter, after you find the SceneTree address by hand.
- When Seer cannot draw inside a game, its menu opens in a window on top, which needs windowed or borderless mode.

### Engine status

This table lists only the tests recorded in this repository.

| Engine | Tested with | Real game |
| --- | --- | --- |
| Unity (Mono) | Valheim 1.0.32 | Valheim, Citizen Sleeper 2 |
| Unity (IL2CPP) | a fake `GameAssembly.dll` test program | Vampire Survivors 1.17, Tale of Immortal |
| Unreal 4 and 5 | a fake game with the layouts of UE4.18 to 5.8 | Dragon Quest XI and Hellblade (UE4), Pseudoregalia and RoboCop: Rogue City (UE5) |
| Unreal 3 | a fake game with the 32-bit and 64-bit layouts | A Hat in Time (64-bit), Dishonored (32-bit) |
| Godot GDScript 4.1+ | a small test project in Godot 4.1.4, 4.3, 4.8 and 32-bit 4.8 | Not tested in a real game |
| Godot 4.0 and 3.x | no recorded test | Not tested in a real game |
| Godot C# | no recorded test in Godot | Slay the Spire 2 |
| .NET | a small .NET 8 program under Wine | Stardew Valley |
| Native and custom engines | the bundled ExampleGame | Not tested in a real game |

## Docs

- [User guide](docs/user-guide.md): Seer, page by page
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

Uses MinHook (BSD-2), SafetyHook (Boost 1.0), Zydis (MIT), Harmony (MIT) with MonoMod, Mono.Cecil, Iced and parts of .NET (all MIT), Dear ImGui (MIT), the Vulkan headers (MIT), nlohmann/json (MIT), React (MIT) and TanStack Virtual (MIT). Their license texts are in [THIRD_PARTY_NOTICES](THIRD_PARTY_NOTICES.md).

The way Seer measures Unreal layouts follows [Dumper-7](https://github.com/Encryqed/Dumper-7). No code was copied. The test layouts come from [UE4SS](https://github.com/UE4SS-RE/RE-UE4SS).

This is an unofficial tool and is not affiliated with any game or publisher. Use it on games you own, offline or where mods are allowed.

## License

GPL-3.0. See [LICENSE](LICENSE).
