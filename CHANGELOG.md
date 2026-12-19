# Changelog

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
