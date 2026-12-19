# User guide

## Opening the dashboard

Start the game with `version.dll` next to the exe. Press **Ctrl+F8**, or open the address from `loathe.log`. It looks like `http://127.0.0.1:7777/?t=<key>`. The key changes every run, so an old link will not work.

The server stops on its own when the game closes or crashes, or after 10 minutes with nothing happening. Ctrl+F8 starts it again.

Shortcuts: **Alt+1** to **Alt+5** switch tabs. Every button has a tooltip on hover.

## Explorer

Pick the engine at the top: Unity, Unreal, Godot or Native (always there).

- **Tree** on the left. Type to filter, arrow keys to move.
- **Inspector** on the right. Edit a value and press Enter. Turn on **Live** to refresh every second.
- Row actions:
  - **Watch** adds it to the Health tab with a sparkline.
  - **Pin** adds it to `mod_offsets.json` (after Save).
  - **Save as feature** makes it a feature with an optional hotkey.

![Explorer](screenshots/1-explorer-unity.png)

### Native tools

| Tool | Use |
| --- | --- |
| Memory | Hex view with typed values. Type an address or chain like `[[Game.exe+0xC030]+0x8]` |
| Pointer chain | Follows a chain live and shows every step |
| Code | Disassembly. Any line can become a NOP patch feature |
| Struct | Reads memory as a struct from `structs` |
| Call | Calls a function with arguments. Bad calls are caught and the game keeps running |

![Native](screenshots/4-explorer-native.png)

## Signature Health and Watches

- Every target with its status: **ok**, **healed**, **pending** (needs you) or **broken**.
- **Rescan** runs the anchors again. **Pending** targets list their candidates; click **Approve** on the right one.
- **Repair policy:** *One strong match* applies a repair when the match is clearly right. *Always ask* waits for you.
- **Dump** downloads the current offsets. **Save** writes `mod_offsets.json`.
- Watches, hooks (turn any hook on or off) and the live log are below.

Repairs are live right away but are lost on restart until you press **Save**. A banner reminds you.

![Health](screenshots/6-health.png)

## Patch Diff and Codegen

Compare two offsets files: the saved file, this session, or any file you upload or drop. Changes are marked moved, renamed, broken, added or removed. Export the result as `mod_offsets.json`, `offsets.hpp` or `Offsets.cs`.

Try it with `examples/offsets/mod_offsets_v1.0.json` and `mod_offsets_v1.1.json`.

![Patch Diff](screenshots/7-diff.png)

## Features

Everything you saved with **Save as feature**:

- Turn features on or off.
- Drag value sliders.
- Set hotkeys, edit, or delete.

| Kind | Does |
| --- | --- |
| freeze | Keeps writing a value |
| set | Writes a value once (a button) |
| scale | Multiplies the value, puts the original back when turned off |
| clamp | Keeps a value between min and max |
| patch | Writes bytes, puts the original back when turned off |
| call | Calls a function or method (a button) |

If a feature's target breaks after an update, the runtime tries to heal it. If that fails, only that feature turns off and shows why.

The same features show up in your in-game menu's Self-found tab. See [menu-integration.md](menu-integration.md).

![Features](screenshots/8-features.png)

## Settings

The gear button sets the accent color. The sun/moon button switches light and dark. Both are saved in `loathe.ini`.

## loathe.ini

```ini
[dashboard]
accent=#FE0F24
theme=dark
enabled=on
port=7777          ; tries 7778 to 7786 if taken
idle_minutes=10

[offsets]
repair_policy=auto ; auto or ask

[keys]
open_dashboard=Ctrl+F8
repair_dump=Ctrl+F9

[log]
level=info         ; debug, info, warn or error
console=off
```

A bad value logs a warning and uses the default. Delete the file to reset everything.
