# GDScript test

Runs a small GDScript game in a real Godot player with Seer loaded, and checks the Explorer, edits, calls, search, Discover, features and the dump.

1. Build the test copy of Seer: `cmake --build build/win64-universal-msvc --config Release --target seer_linked`. Configure with `-DLOATHE_BUILD_TESTS=ON` first.
2. Pack the project with the Godot editor you want to test: `godot --headless --path tests/godot/project --import`, then `godot --headless --path tests/godot/project --export-pack Windows game.pck`. Godot 4.1 has no `--import`, so use `--editor --quit` there.
3. Put `game.pck` next to that version's Windows release player (from the export templates), named `game.exe`.
4. Run `node tests/godot/run.mjs path/to/game.exe build/win64-universal-msvc/out/linked/Release/version.dll --rendering-driver vulkan`.

It writes into the game's folder, so use a copy. Tested with Godot 4.1.4, 4.3 and 4.8, and the 32-bit 4.8 player.
