# Changelog

## Unreleased

New:

- More Unreal 3 games work, 64-bit ones included: Seer measures where a game keeps its data when the usual layout does not fit. Tested in A Hat in Time and Dishonored. Calling functions there still needs `UObject.ProcessEvent` set by hand.
- When the usual scan of an Unreal game finds nothing, Seer follows known engine texts in the game to its objects and names. It checks what it finds, and takes nothing if two places fit.
- An Unreal dump lists each `.pak` file in `paks.txt`: its mount point, version and whether its file list is locked.
- 64-bit Unity IL2CPP games that hide or rename the `il2cpp_` functions can work in the Explorer. Seer finds the functions through `UnityPlayer.dll` or the game's own data, checks them, and stays off if it cannot trust them.
- Home warns you when a well-known anti-cheat is next to the game. Seer does not block anything and never touches the anti-cheat.
- **Find by shape** finds a class by what is inside it: what it is built on, the kinds of values it has, and what its functions take and give back. It helps when names are scrambled.
- Classes can hide the empty ones, and show only those with an object in the game right now.
- **Find a value** can search the game's own objects and shows the class and field of each result. Searching all of memory is still there.
- Menu Builder has ready-made pieces: Items with search and pictures, Teleport with saved spots, ESP, radar and aim assist. ESP, radar, aim and spots work in Unity, Unreal 4 and 5 and Godot. Aim assist is for single player games and turns itself off when Seer can tell that other players are connected.
- Every menu has search, favorites, pins, profiles, notices and keyboard control.
- Features have **More options**: ask first, repeat, turn off after a time, and do it to every object of a kind.
- Menus can carry Lua scripts, with a limited set of functions. Scripts from a shared menu start turned off.
- **Code** shows what a function does: C# and IL, IL2CPP and native assembly, Blueprint and UnrealScript listings, or GDScript. The C# view uses a helper program that Seer writes next to its own files.
- **Watch calls** shows when a function runs, and **Find by doing** finds the functions that run when you do something in the game.
- Seer remembers each game. Start here says whether Seer has seen the game before, when, and what changed since last time: the version, the Steam build, the engine, the folder or the game's code files. **Forget this game** deletes the record. Exported menus keep no record.
- Discover lists only what you can change or run right now, and each row names the object it acts on. Everything else is under **Not usable right now**, with the reason. Constants are left out.
- Discover can run functions that take up to six numbers, true or false values, text or named choices. It asks for each value and shows what the function returned. Save one as a feature and it sends the same values every time.
- Unreal Engine 3: on/off values can be read and changed. On 32-bit games, function calls now pass the function correctly. UE3 calls still need `UObject.ProcessEvent` set by hand.
- Menu Builder: sections that fold, pages inside a tab, a reset button, and help text under a row. Each feature can be a slider, a dropdown with named choices, - and + buttons, a number box or only a switch.
- Menus can ask the player for a function's values: numbers, text, true or false, or a named choice.
- Older versions of Seer do not know the new rows. They leave them out and keep your original as `mod_menu.broken.<time>.json`.
- Values that have names in the game bring them along as dropdown choices. Unreal's one-byte enum values can now be changed.
- When Seer cannot draw inside a game, the same menu opens in a window on top of it. It replaces the plain text list of the old Windows overlay and covers games on DirectX 8, DirectX 10 and DirectDraw. The game has to be windowed or borderless.
- Seer's hotkeys pause while the player types in the menu.
- Unreal dumps make a C++ SDK you can build a mod with: the game's structs with their fields in place, its functions ready to call, and an example that finds the player. `offsets.hpp`, `offsets.json` and `functions.csv` list the global offsets (GObjects, GNames, GWorld, ProcessEvent), every field, and every function with its flags and address.
- Unreal dumps also name the game's functions in IDA and Ghidra, and write a `.usmap` file for FModel and UAssetGUI (Unreal 4 and 5).
- IL2CPP dumps add `il2cpp.h`, full function signatures, all of the game's text, and the addresses of the text and classes the game has loaded.
- After a game update, a new dump shows what was added, removed, moved or changed type since the last version, with anything your features use first.
- Every engine writes `types.jsonl`, one type on each line in the same form, for your own scripts.
- Menus have a new look that Seer draws itself, the same in every game. Menu Builder has a **Look** page with six layouts and five themes. You can change every color, the corners, the font, and the background: a color, a gradient or your own picture, with a texture and any opacity.
- Pages can have icons, and the menu can have a logo. An exported menu carries your pictures and fonts.
- Players can move and resize the menu, and it opens the same way next time.
- Menus can be shared with other menu makers. **Share** in Menu Builder, which used to be **Export**, makes the DLL for players or a `.seermenu` file. **Open a menu** shows what is inside a menu file or an exported DLL, then adds its pages to your menu, replaces your menu or takes only its look. Everything arrives turned off, and **Undo** puts your menu back.
- Search covers every value, function and class in the game, in every engine. It used to look only inside classes with names like Player or Manager in Unreal, Godot and Unity IL2CPP games. Filter by kind, or write `type: float` to find values of one type.
- **Used by** shows what changes, reads or calls a value, function or class, and which of your features use it. What Seer can see depends on the engine, and the window says so.
- Unreal classes, structs and enums open on their own page with their live objects, properties, functions and values. A value or function from search opens the live object it belongs to.
- Patch Diff compares any two of the last five game versions. A search saves a version too, so you do not have to dump before an update.
- The Dumper page asks what you want to do and says what to open each file with.

Fixes:

- Unreal games without a version file show the right engine version on Home, read from the game itself. 64-bit Unreal 3 games are no longer taken for Unreal 5.
- A menu that fails to draw, at the start or later, now moves to the window over the game. Seer used to say it was showing when nothing was.
- Exported menus leave out features that use a memory address from one run of the game. On another PC they could change something else in the game's memory. The Share window names them.
- The menu in Unity games is as tall as its rows and has a solid background.
- The menu draws inside Godot games on DirectX 12, such as Slay the Spire 2. It used to open in a window on top.
- While the menu is open, the game lets go of the mouse and gets it back when you close it.
- Dumps: enums are written as enums, with their values. Unity Mono and .NET dumps gain constants with values, events and constructors, and one unreadable member no longer hides the rest of its class. Unreal dumps include widget and animation Blueprints.
- Unreal: when several objects share a class, Seer picks the local player's.
- Unreal: in games without Unreal's usual player functions, calling functions no longer works on one launch and fails on the next.
- Editing values and using your features stays quick while a dump runs. In big games they could wait several seconds.
- Unity: an update that changes only the game's code now counts as a new build.
- Unity IL2CPP: games that leave out some optional engine functions no longer stop answering.
- The slider of a clamp feature moves its lowest value. It used to do nothing. Players of an exported menu set their clamp sliders once more.
- Menus list features without a group first, so they no longer sit under another group's heading. Two menu tabs can share a name.
- Discover is much faster in C# games with thousands of classes, such as Slay the Spire 2.
- Movement speed in Discover no longer fills up with names that only contain "run", such as `HasRunEnded`.
- Patch Diff keeps a separate uploaded file for each side.
- Godot class pages no longer offer calls that cannot work.
- A result message shows above an open dialog instead of behind it.

## 0.5.0-beta.1 (2026-12-22)

Fixes from a full code and security review.

New:

- 64-bit and 32-bit DLLs are ready to download. GitHub Actions builds them, with checksums and a verification record you can check with `gh attestation verify`.
- GDScript games: in Godot 4.1 and later the Explorer, search, Discover, features, method calls and the dumper work without any offsets, on 64-bit and 32-bit.
- The in-game menu and status text draw inside Vulkan games, exclusive fullscreen included. The Windows overlay is now the fallback.
- Unreal Engine 5.3 to 5.8: properties can be read and edited. Seer measures the layout in the running game for every Unreal 4 and 5 version, including builds with a changed object table, case-preserving names or numbers kept in the name table.
- Unreal functions can be called with values, and they return their result. Seer finds ProcessEvent itself. Method features for Unreal work, including static functions.
- Unreal: map and set lookups work in UE5, and `enums.txt` lists the values.

Menu and dashboard fixes:

- Unity IL2CPP: games close quickly again after using Seer. A frozen value or a Discover scan could keep the game from closing for a minute, longer the more you played.
- Unity IL2CPP: Discover reads every class with a matching name. It used to stop after 160 and could miss the player. Values that are live in the game are listed first.
- A save that an antivirus or another program blocks for a moment is retried right away instead of waiting for your next change.
- Changing a feature while the in-game menu is open no longer freezes games that draw on their own render thread, such as Valheim. `menu::resolved()` and the Self-found tab header no longer wait for the game.
- Pressing Enter in a value box sends only what you typed.
- Editing a clamp feature changes the limits it uses.
- The dashboard says when it has lost the game and refuses edits until it is back. It used to look as if they had worked.
- Leaving with unsaved menu edits asks first.
- Exporting saves only a real DLL, in every browser.
- Hotkeys that the game cannot use are refused, and Tab still moves between controls.
- The dashboard can no longer turn off the hooks that draw Seer's own menu.
- A long menu title or name with accented or non-Latin characters no longer stops the layout from saving.
- A wrong value in `mod_menu.json` is skipped and logged. It no longer stops features and the dashboard from starting.
- When Seer has to clean up `mod_menu.json`, it keeps your original as a `.broken` copy, and it keeps a `.bak` of the last good menu.
- New features with long names get shorter ids, so the C API can find them. Ids already in your files stay the same.
- Starting the dashboard while it is stopping no longer crashes the game.
- Unity (Mono) and Godot C# games no longer freeze for seconds when the game thread calls the C API, for example from a C# menu, while features are on.

Things that work differently now:

- A renamed Unity, .NET or Unreal member that is found only by a similar name waits for your approval in Offsets & Log, under either repair policy. Rescan keeps the approval, and Save makes it permanent.
- One pattern counts as one vote when Seer repairs a target. Some repairs that used to be applied on their own now ask you.
- IL2CPP: a saved method runs only the exact version it names. If the game changed it, pick it again in the Explorer.
- IL2CPP: skipping a method is refused when other methods share its code, and features can no longer write to constants.
- A feature whose value is out of reach can be turned off, edited and deleted. The log says when the original value was not put back.
- A damaged exported menu does nothing. It used to open the full dashboard.
- Feature values, on and off, and hotkeys are saved about a third of a second after you change them, on a background thread. Slider changes from a mod or menu no longer stall the game. If the save fails, the change stays on and the Features tab says it is not saved.
- `targets::get()` returns `std::optional<Target>` instead of a pointer. C++ mods that wrote `auto* t = targets::get(...)` need `auto t`. The C API is unchanged.
- Unreal names in UE4.23 and later show their number, such as `Rifle_3`. Saved features with the short name still work.
- Seer's DLL stays loaded until the game exits, so a `FreeLibrary` call can no longer unmap code that is still running.
- An approved match is remembered across restarts. Seer asks again only when that match is gone.
- Unreal functions run on the game's main thread. If the game does not answer within 8 seconds, the call reports an error.
- If a feature's own method turns that feature off, the switch happens after the method returns. Editing or removing it from there reports "This feature is busy, try again."

Crashes and hangs:

- The game keeps running after Seer catches a second stack overflow.
- A DirectX 12 setup that fails partway no longer blocks the game from resizing its window.
- Mouse and keyboard input can no longer collide with the in-game menu while it draws.
- Dumping a native game skips memory that cannot be read.
- The game's main thread can use the feature and target API while features or a rescan are running. This used to stall or hang the game.
- A slow or stuck dashboard tab no longer blocks the game.
- Deeply nested address expressions, garbled module exports and an oversized Unreal object table no longer crash the game.
- The ImGui overlay survives a game replacing its swap chain or Direct3D 9 device.

Features and saved files:

- Freezing or setting a 64-bit whole number keeps every digit.
- Overlapping byte patches can be turned off in any order.
- A saved patch that is still waiting for its target stays on and is applied when the target is ready.
- One bad entry in a settings file no longer discards the others, and a broken file never replaces a good backup or an earlier broken copy.
- Changing a hotkey in an exported menu saves the new key. It used to save the old one.

Engines:

- Unreal: Discover builds its list from the game's own classes, ranks health and movement first, and drops names that only look like game values.
- Unity Mono and C# games: Discover no longer lists concurrency settings under Money.
- Unreal: Seer no longer mistakes a class template for the live object.
- Godot: Discover finds the player's health in more C# games, and a write to a GDScript variable that does not exist reports an error.
- IL2CPP: dictionary and hash set lookups work in real games, objects are found again after the game replaces them, and skipped methods return a proper zero. Static reference fields can be written, and an object of the wrong type is refused.
- Unreal: functions are called only on objects that are still alive. Setting `UObject.ProcessEvent` no longer turns off layout detection, and live objects list all their functions in games that link only the first one.
- Godot: the scene tree is read once per node at any depth, and the in-game menu keeps decimals.
- .NET bridge: changes to structs are written back to their owner, overloads are picked by parameter types, and vectors and colors are written the same way in every system language.

Dashboard:

- Hover a shortened name, or focus it with the keyboard, to see all of it.
- 64-bit whole numbers are shown and sent exactly, and decimals show as numbers in the Explorer.
- Blank or invalid input is refused. It used to write zero to the game.
- Feature ranges accept decimals and negative numbers.
- Unsaved menu edits survive switching sections, and typing in the struct view survives a refresh.
- Memory scans find 64-bit whole numbers exactly, including values that cross the edge of a read block.

Building:

- The 32-bit DLL builds with Visual Studio 2022 setups that require SAFESEH.
- Visual Studio builds made with the presets no longer need the Visual C++ Redistributable. A project that adds Seer can do the same with `CMAKE_MSVC_RUNTIME_LIBRARY`.
- `loathe/engine.hpp` no longer causes unused parameter warnings.
- A menu project that adds Seer with FetchContent or a submodule builds as the docs describe. It used to stop at missing packages, the C++ version or an empty dashboard file.
- Every preset has a Visual Studio version, and they use the newest Visual Studio installed.

Security:

- The dashboard page only runs its own scripts.
- Connections that have not signed in get one deadline to do so, and the oldest is dropped when all slots are full.
- Requests nested more than 256 levels deep are refused.
- The whole .NET bridge file is checked before it is loaded.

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
