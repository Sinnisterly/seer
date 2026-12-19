# Changelog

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
