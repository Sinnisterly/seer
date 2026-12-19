# Beginner review

A walk through the dashboard as someone who has never modded a game, done after the Valheim 1.0.32 test. Each point lists what got in the way and what changed.

## Pain points and fixes

| # | Pain point | Fix |
| --- | --- | --- |
| 1 | The dashboard opened on the Explorer. A new user sees a tree of hundreds of objects and no idea where to start. | New **Start here** page: what game this is, the engine and graphics API, and four steps from finding a value to putting it in a menu. |
| 2 | Clicking a scene like "Main" did nothing visible, and the empty state said "refresh this tree". | Clicking a node opens it and shows its children. The empty text points to Search. |
| 3 | Nothing helps you find *what* to change. You had to know class names. | **Discover** lists likely cheats by name (health, money, speed, debug) with the best match first. Values can be changed in place. |
| 4 | Games without names (native, stripped) had no way in except raw memory. | **Find a value**: the classic scan, written as three plain steps, with "It went down" and "It did not change" instead of scan jargon. |
| 5 | No search across the game. | Explorer **Search** (Ctrl+K) over objects, classes, fields and methods, with fields first since that is what features are made from. |
| 6 | Words like offset, RVA, heap, static, anchor, hook were never explained. | Dotted words show a one-line explanation on hover or focus. |
| 7 | Tab names described the tool, not the task ("Signature Health and Watches"). | Pages are grouped as Start, Find, Build and Advanced. "Health" became "Offsets & Log". |
| 8 | Features were made but there was no way to see them in game without writing code. | **Menu Builder** with a working preview and Send to game. Clear message when the game cannot draw it (Vulkan, DirectX 12) and a pop-out window instead. |
| 9 | In game there was no sign the mod loaded or how to open the dashboard. | Top-left text: "Ctrl+F8 opens the web dashboard - Ready". Ctrl+F7 or Settings hides it. |
| 10 | A new game needed a code change to be recognized. | The universal build detects engine, version and graphics API by itself. |
| 11 | Getting class lists into other tools (dnSpy, IDA, Ghidra) meant other dumpers. | **Dumper** page writes engine dumps, IL2CPP metadata and a native scan to `dump/`. |

## Still worth doing

- A first-run tour that points at each page once. Start here covers most of it for now.
- Discover is name based. Games with obfuscated names get little from it; Find a value is the fallback and the page says so.
- Find a value shows heap addresses as "This run". Turning one into a pointer chain that survives a restart is still a manual job in the Explorer.
- The pop-out menu needs the browser to stay open. Feature hotkeys work without it.
