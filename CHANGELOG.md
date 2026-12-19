# Changelog

## 0.4.0 (2026-12-19)

- **One DLL for every engine.** The universal `version.dll` now also works renamed to `winmm.dll`, `dinput8.dll`, `dxgi.dll` or `d3d9.dll`. It forwards to the real System32 DLL of whatever name it has. Use the name the game loads (Godot games load `winmm.dll` and `dinput8.dll`, not `version.dll`).
- **32-bit build** (`win32-universal`) for old 32-bit games such as Unreal Engine 3 titles. Windows can not load a 64-bit DLL into a 32-bit game, so this is the only case that needs a second file.
- **Overlay:** DirectX 9 and DirectX 12, next to DirectX 11 and OpenGL. Vulkan is not supported.
- **.NET bridge** for Godot C# games and other .NET (CoreCLR) games. The Explorer shows the Godot scene tree, or the game's classes with static values for plain .NET games. Search, Discover, features, Locate and the dumper all work.
- **Full IL2CPP support.** Seer reads the metadata from the running game, which the runtime has already decrypted, so an encrypted `global-metadata.dat` does not matter:
  - Explorer: objects in the scene, GameObjects with Transform and components, properties, structs (`1, 2, 3`), enums by name, arrays, and calls with arguments.
  - Search finds scene objects too. Discover rows show live values and can be saved as features.
  - Locate finds the live object through singletons, Unity's object list, or a static field in another class.
  - Start here shows the game's own name, version and graphics API.
  - Dumper: `dump.cs` with C# types, parameters, properties, modifiers and enum values, plus `script.json` for Il2CppDumper's IDA and Ghidra scripts.
- Calls into the game (Unity's API, getters, methods) now run on the game's main thread, where Unity allows them. In-game menu clicks no longer wait on it.
- Fixed: under Wine and Proton, Seer could freeze a game at start up by loading `dxgi.dll` while the game loaded its own DLLs.
- Tests: `FakeUnity.exe` with a fake `GameAssembly.dll` checks the IL2CPP engine without a real game. `DotnetHost.exe` checks the .NET bridge.

## 0.3.1 (2026-12-19)

- Fixed: the ImGui overlay crashed on its first frame when the menu was already turned on at game start. It applied the menu color before ImGui was set up.
## 0.3.0 (2026-12-19)

- **Export** in the Menu Builder: saves your menu, features and offsets as a standalone `version.dll` where you choose. It runs only the menu (no dashboard), loads only for its game, keeps the player's choices in `seer_player.json`, and shows "Made with Seer".
- In-game menu keeps the width set in the Menu Builder. ImGui used to resize it to fit, and Unity reset it after the first frame.
- Headings in the in-game menu are plain accent text with a line under them, so they no longer look like toggles.
- Feature dialogs: the name field is now "Name shown in menus", with a note that renaming it does not change what the feature controls. New features from the Explorer get a readable name (`m_godMode` becomes "God mode").
- A saved toggle that waits for the game says so once in `seer.log`.
## 0.2.1 (2026-12-19)

Fixes from testing the universal build in a Unity Mono game.

- Features:
  - New **On / off** kind (`toggle`): on writes `on_value`, off writes `off_value`. For methods like `SetGodMode(bool)` it calls them with `true` and `false`. `hold` keeps writing the on value.
  - **Add custom** on the Features page: a Unity class and member, or an address or pointer chain, with **Check it reads**.
  - Every editable row in the Explorer has a **Feature** button. **Test once** writes the value or calls the method before you save.
  - A crash-risk note in the feature dialogs.
  - Value slider: filled track, readable number, - and + buttons, min and max under it.
- Ctrl+F7 (and the menu hotkey) are read every 50 ms, so a quick tap is no longer missed.
- Game info: company and product from the game's `app.info`, the game's own version (not Unity's), and the graphics API confirmed from the game instead of a guess.
- Search: a search bar on the Explorer and a Search button at the top. Clicking a field or method opens the live object and highlights the row. Fields and properties are listed before methods, with their own result budget.
- Discover:
  - Run and Save work for methods that take arguments. Errors now show instead of failing quietly.
  - Methods with one bool get On and Off. Get and Set pairs (`GetHealth`, `SetHealth`) show the live value.
  - Values refresh every 2 seconds. Engine callbacks like Update and Awake are left out.
  - Members of a base class (Character) use the local player instead of a random object.
- Menu Builder: **Update in game** applies a new look or renderer right away, and **Remove from game** takes the menu out. The old renderer stops drawing when another takes over.
- Dumper: files are grouped by folder and long names wrap. In Unity games the native scan reads `GameAssembly.dll` or `UnityPlayer.dll` instead of the small launcher exe. The DLL's own forwarders are left out of the exports.

## 0.2.0 (2026-12-19)

- The dashboard is now **Seer**. Settings and logs are `seer.ini` and `seer.log`. An old `loathe.ini` is renamed once.
- New pages, grouped as Start, Find, Build and Advanced:
  - **Start here**: what game this is, which engine and graphics API, and what to do first.
  - **Discover**: likely cheats found by name (health, money, speed, debug switches), with inline editing and Save as feature.
  - **Find a value**: a memory scanner for numbers you can see. First scan, then narrow down with exact, changed, unchanged, increased or decreased.
  - **Menu Builder**: tabs, features, headings, text and lines, with a working preview, Send to game, and a pop-out window.
  - **Dumper**: engine dumps, IL2CPP metadata recovery and a native scan into the `dump` folder.
- Explorer: Search across objects, classes, fields and methods (Ctrl+K). Clicking a node now opens it and shows its children.
- In-game menu: ImGui overlay on DirectX 11 and OpenGL (`d3dcompiler` is loaded at runtime, no new imports), Unity IMGUI in Unity Mono games. Vulkan and DirectX 12 get a clear message and the pop-out window.
- In-game status text in the top left: the dashboard key and Ready, Not ready or Error. Ctrl+F7 or Settings hides it.
- `win64-universal` preset: one DLL that detects the engine, version and graphics API by itself.
- C API: `Loathe_MenuRevision`, `Loathe_MenuClaim`, `Loathe_MenuJson`, `Loathe_MenuAct` for menus that draw the layout themselves.
- Glossary tooltips on terms like offset, RVA, heap and static.

## 0.1.0 (2026-12-19)

First release.

- Proxy DLL for `version`, `dinput8`, `winmm`, `dxgi` and `d3d9`, x64 and x86. Unknown exes only forward.
- Self-healing offsets: multi-anchor voting, `site.verify`, `seen`, loosened pattern repair, repair policy (`auto` or `ask`), dated dumps, Save from the dashboard.
- Engines: Unity Mono (C# bridge + Harmony), Unity IL2CPP, Unreal UE3/UE4/UE5, Godot 3 and 4, native.
- Hooks with MinHook or SafetyHook.
- User-made features (freeze, set, scale, clamp, patch, call) in `mod_features.json`, with hotkeys. Shown in game through the Self-found tab (ImGui header, C++ API, C exports, C# wrapper).
- Web dashboard: Explorer, Signature Health and Watches, Patch Diff and Codegen, Features, Credits. Dark and light themes with a custom accent.
- Local server on port 7777 (falls back to 7778 to 7786), per-run key, Host and Origin checks, auto stop on exit, crash or idle.
- Safe files: missing files use defaults, broken files are moved aside and rewritten clean, all writes are atomic.
- MinGW and MSVC CMake presets, `loathe_add_mod()` for use in other repos.
- Mock mode in the browser and a Node mock server for dashboard work.
