# User guide: Seer

## Opening the dashboard

Start the game with `version.dll` next to the exe. Press **Ctrl+F8** to open the dashboard. Keep the link private. After a restart, use the hotkey again for a new session.

The server stops on its own when the game closes or crashes, or after 10 minutes with nothing happening. Ctrl+F8 starts it again.

If the connection drops, the dashboard says so and sends nothing until it reconnects.

Shortcuts: **Alt+1** to **Alt+9** switch pages. Hover a button whose label is not the whole story to see a tooltip, and dotted words like *offset* explain themselves.

In game, the top left shows "Ctrl+F8 opens the web dashboard - Ready". It says *Not ready* while the game is still loading and *Error* with a reason if the server could not start. **Ctrl+F7** hides it, or turn it off in Settings.

## Uninstalling

Close the game. In the game's folder, delete the DLL you added, under whatever name you gave it. Then delete the files Seer wrote: `seer.ini`, `seer.log`, `seer.prev.log`, `mod_offsets.json`, any `mod_offsets(date_time).json`, `mod_features.json`, `mod_menu.json`, `mod_scripts.json`, `seer_menu.json`, `trace_running.json`, the `mod_menu_files`, `dump` and `seer_helper` folders, and any `.bak` or `.broken.*` copies of these. The `seer_helper` folder holds the C# code reader. An exported menu DLL also writes `seer_player.json`. If you replaced a file that was already there, put your backup back.

If the game's folder was not writable, those files are in `%AppData%\Seer\` instead. Seer also keeps one small record per game in `%AppData%\Seer\games\`. Press **Forget this game** on Start here to delete it, or delete the folder. .NET and Godot C# games also leave a copy of the C# bridge in `%TEMP%\Seer\`.

## Which file to use

There is one file for every engine: Unity (Mono and IL2CPP), Unreal, Godot (GDScript and C#), .NET and custom engines. Seer works out the engine itself.

- **64-bit games** (almost all games since 2015): `version.dll`.
- **32-bit games** (older games, many Unreal Engine 3 titles): the `version.dll` from the `win32-universal` build. Windows can not load a 64-bit DLL into a 32-bit game. A wrong one stops the game from starting (error 0xc000007b), so try the other one if that happens.
- **The name matters.** The game has to load the file by that name. Most games load `version.dll`. If Seer never shows up (no `seer.log`), rename the file to one the game does load: `winmm.dll` or `dinput8.dll` (Godot games, including Slay the Spire 2), `dxgi.dll` or `d3d9.dll`. It works the same under any of these names.

### Using an existing mod loader

Keep the loader's files in place. Use an unused DLL name supported by the universal build and back up any files you replace. In separate Valheim tests, BepInEx used `winhttp.dll` alongside Seer's `version.dll`, and MelonLoader used `version.dll` alongside Seer's `winmm.dll`. The game must load both names. Verify both startup logs before testing plugins.

### GDScript games

Godot loads `winmm.dll` or `dinput8.dll`, so rename the file to one of those. Godot 4.1 and later need no setup. For Godot 4.0 and 3.x, see [the offsets format](offsets-format.md#godot): Seer then only reads values at the offsets you enter.

### Godot C# games (example: Slay the Spire 2)

1. Place the universal DLL next to the game executable under an unused supported name.
2. Start the game normally and leave **Draw with** on **Pick for me** to use Godot UI.
3. Press Ctrl+F8. The Explorer's C# tab shows the scene tree.

### IL2CPP games

Seer reads the game's classes from the running game. The game has already decrypted them, so an encrypted `global-metadata.dat` does not get in the way. Some limits stay:

- Names the developer obfuscated stay obfuscated.
- A few games hide or rename the `il2cpp_` functions. In 64-bit games Seer then gets them another way: from the list `UnityPlayer.dll` keeps for itself, or from the game's own data. `seer.log` says which way it used. If none of them can be trusted, the Explorer stays off and the log says what was missing. The native tools and the value scanner still work.
- Games with anti-cheat may block or ban any injected DLL. Only use Seer in single player games.

### Anti-cheat warning

If Seer finds the files of a well-known anti-cheat next to the game (Easy Anti-Cheat, BattlEye, EA AntiCheat, nProtect GameGuard, XIGNCODE3 or PunkBuster), the Home page and `seer.log` say which one. Playing online with Seer can get your account banned. It is your choice: Seer does not block anything and never touches the anti-cheat. Not finding one does not mean a game has none. Some games may also check for mods themselves. Phasmophobia, for example, stops working a few seconds after it starts with Seer, and works without it. We think that is a check of its own, but have not proven it. Seer does not try to get around such checks.

## Start here

Shows the game Seer found (name, engine, version, graphics API, exe) and the next steps. Start with **Find common cheats** if the game has class names (Unity, Unreal, Godot), or **Find a value** if it does not.

Seer remembers each game you use it with. The next time, Start here says when Seer first saw the game and what changed since your last launch, such as a new version or changed code files. After an update, it also says how many of your saved offsets moved. The record stays on your PC. **Forget this game** deletes it and keeps your features and offsets.

![Start here](screenshots/20-start-here.png)

## Discover

Seer looks through the game's classes for names like health, gold, speed, god mode and debug, and lists the best matches per category. Switches can be flipped and numbers changed right there, and values refresh every 2 seconds. Test in game, then **Save as feature**. Each row names the object it acts on. Actions (methods with no arguments) have a **Run** button. Methods that take up to six numbers, true or false values, text or named choices have a **Run...** button that asks for each value first. A feature saved from one sends the same values every time. Methods that take one true or false value, like `SetGodMode(bool)`, get **On** and **Off** buttons. Get and Set pairs such as `GetHealth()` and `SetHealth(float)` show as one value: some games keep the real value there, not in a field.

Every row in a category works right now. **Not usable right now**, at the bottom, lists what Seer found but cannot use, with the reason:

- *No live object*: load into the world and press **Look again**.
- *Read-only*: the game does not let the value be changed.
- *Needs a value Seer cannot supply*: the function takes something like a position or an object. The Explorer can fill in some of these.
- *Seer has not found how to call functions in this game*: see [the offsets format](offsets-format.md#unreal).

In Unity Mono and .NET games, Discover also checks stored player and world data, including up to 64 entries per array or list. The owner column shows which entry supplied the value. For example, `Players[1]` is the second slot. An index follows the slot if the game reorders its players. Open Discover again after a scene change to find new objects. The scan limits how many objects it visits, and each category shows up to ten matches.

![Discover](screenshots/21-discover.png)

### Find by doing

For a function you cannot name. Pick **Find by doing**, then where to listen: **One kind of object** or **Names with a word**.

1. Press **Start listening** and do nothing in the game.
2. Press **Next: I will do it now**, then do the thing once, such as a jump or a purchase.
3. Press **Stop**.

Seer lists what ran only while you did it, apart from what also ran while you did nothing. Each row has **Code**, **Used by** and **Feature**. It listens to up to 200 functions, with the same engines and limits as [Watch calls](#watch-calls).

## Find a value

**Where to look**, at the top of the page:

- **In the game's objects** is the default for Unity, Unreal, Godot C# and .NET games. Each result shows its class and field, such as *PlayerHealth current*, so you know what you found.
- **Everywhere in memory** works in any game, even with no names to go on. It is the only choice for GDScript games and games with no engine Seer knows.

The steps are the same for both.

1. Pick the kind of number. Whole numbers for counts like gold, decimals for health bars and speed.
2. Type the number you see and press **Search**.
3. Change it in game, then pick what happened (*It is now...*, *It went down*, *It did not change*) and press **Search again**.
4. When a few are left, change one in the table. If the game follows, you found it. **Save as a feature** or **Watch** it.

In the game's objects, each result has **Make a feature**, **Watch** and **Show in Explorer**. Results with the same class and field are shown as one line with *12 like this*; press it to see up to five of them. *This run only* means a feature made from that line works until you close the game. To search one kind of object only, open its class in the Explorer and press **Find a value in these objects**. In C# games, a class that runs its own setup code is left out of a full search until the game has made an object of it, so try this if a value is missing. Objects the game destroys are dropped from the results. In very large games only the first 50,000 objects are looked at, and the page says so.

In memory results, *Every run* means the address is inside the game's exe and stays the same each time you start it. *This run* means it is on the heap and moves every start: fine for testing, and a good hint of what to look for in the Explorer.

![Find a value](screenshots/22-find-a-value.png)

## Menu Builder

Lay out an in-game menu from tabs and rows. The preview on the right works for real.

Press **Add** under the list to put a row in. The list holds **Feature** and **All features**, the ready-made pieces, and the layout rows below. A feature that calls a function or sets a value once shows a **Run** button in the menu.

| Row | Does |
| --- | --- |
| Feature | One of your features, with its own control |
| All features | Every feature by group. New ones show up on their own |
| Section | A title the player can click to fold the rows under it, up to the next section or subtab. It can start folded |
| Subtab | A page inside a tab. Rows above the first subtab show on every page |
| Heading, Text, Line | Labels and spacing |
| Reset | A button that puts every value in the menu back to what it was when you saved the feature. It never turns a feature on or off. Players click it twice |

Each row in the list on the left is one line. Open it to change it or remove it, one row at a time. To move a row, drag it, or press Alt and an arrow key on it.

**Show as** picks the control for a feature. A value starts as a slider, or as a dropdown when it has named choices. You can also pick minus and plus buttons, a number box, or only the checkbox. **Help text** shows in small print under the row.

For a dropdown, add **Choices** to the feature: a name and a number for each. When the game itself has names for a value, Seer fills them in. A feature that calls a function can ask the player for its values: tick **Let the player change this** next to each one.

While a player types in the menu, Seer's hotkeys pause so that letters do not set them off.

- **Save** writes `mod_menu.json`. **Send to game** saves and turns the menu on. Its hotkey (Insert by default) shows or hides it.
- Once it is in the game, the button reads **Update in game**: press it after changing the look or **Draw with**, and the game switches over. **Remove from game** takes the menu out and keeps it saved.
- Seer draws the menu itself, so it looks the same in every game on DirectX 9, 11, 12, Vulkan and OpenGL. If that does not work in a Unity Mono or Godot C# game, the game's own UI draws a simpler menu in your colors. The status card says which one is in use, or that your own mod's menu claimed the layout.
- When Seer cannot draw inside a game, the same menu opens in its own window on top of the game. This happens by itself, for example in DirectX 8, DirectX 10 and older DirectDraw games. You can also pick it under **Draw with** as **Windows overlay**. No window can show over exclusive fullscreen. Switch the game to borderless or windowed, or use the browser pop-out or hotkeys.
- In a few Unity games, keys you type in the menu also reach the game.
- The browser asks before you close or reload the tab with unsaved menu changes.

![Menu Builder](screenshots/24-menu-builder.png)

### Ready-made pieces

Press **Add** under the list in Menu Builder. **Ready-made pieces** are bigger parts for a menu. Each one opens a short setup that asks what it needs. In the menu, a piece is one folded row. Click it, or press Enter on it, to open it.

ESP, Radar, Aim assist and saved spots need Seer to know where things are in the game. That works in Unity (Mono and IL2CPP), Unreal 4 and 5, Godot 4.1 or later with GDScript, and Godot C#. It does not work in Unreal 3, older Godot versions, native games or .NET games that are not Unity or Godot. A piece that cannot work says why.

Make at least one feature before you add **Items**.

#### Items

A list of items the player can pick from, such as every potion in the game. Picking one and pressing **Use** runs one of your features with that item.

1. Make a feature that calls a function and asks the player for its value (**Let the player change this**).
2. Press **Add**, then **Items**, and choose that feature.
3. Say where the list comes from: **Names I type** (one `Name = value` per line), **A list in the game**, **Every object of one kind** or **The choices of a setting**. Seer shows the first rows it finds. If they look wrong, type the names of the parts to use under **More options**.

Items with pictures show as tiles, others as a list with one item on each line. A list with more than 12 items has its own search box. Pictures come from the game in Unity and Godot. Seer cannot read item pictures in Unreal games, so those show as a plain list. Which lists Seer can read depends on the engine.

#### Teleport

The player presses **Save this spot** to keep the place where they stand, and **Go** to jump back to it. **Go back** returns to where they were before the last jump. The x removes a spot after asking. Spots are saved for each map, on the player's PC, up to 200. A spot from another map does not work.

#### ESP and Radar

ESP draws over things in the world, such as enemies or loot. Press **Add**, then **ESP**, then search for a kind of object and give it a name and a color. You can add up to 8 kinds. Choose what to show: a box, the name, the distance, a health bar, and a line from your screen to it. The health bar needs the name of the value that holds health on that kind of object.

**Radar** shows the same things as an ESP piece on a small round map, so add ESP first.

The list updates about 10 times a second and holds at most 200 objects. Only Seer's own menu draws ESP and radar. In a game where Seer uses the game's own UI, the menu says so instead.

#### Aim assist

Turns your view toward a kind of object near the middle of the screen. Press **Add**, then **Aim assist**, pick the kinds of object, and set:

- the key (the right mouse button by default), and whether you hold it or press it to turn aiming on and off
- where to aim: head, chest or middle
- the circle around the middle of the screen it works in, the smoothness and the distance

Some games, mostly in Unity, also need you to say which value turns the view. Try the next one if the view does not move.

Aim assist is for single player games only. It does not aim at a kind of object whose class, or a class it is built on, has "player" in its name. It turns itself off when Seer can tell that other players are connected. Seer cannot see every kind of networking, so do not rely on that. It does not aim while the menu is open.

#### Do it to every one

In **Make a feature**, open **More options** and tick **Every one of these**. The feature then works on every object of that kind, such as every enemy, up to 500. Tick **Leave the player out** to skip your own character. Native and byte patch features cannot do this.

The other boxes under **More options**:

- **Ask first**: the player has to confirm before it runs. On a hotkey, press it twice within 3 seconds.
- **Repeat every N seconds** (0.1 to 3600), for features that call a function or set a value once. It becomes a switch.
- **Turn off after N seconds** (1 to 3600).

### What players get in every menu

- **Search.** One box at the top finds features, pieces and items in item lists on every page.
- **Favorites.** A star appears on the row you point at. Starred features also show on a Favorites page.
- **Pins.** A pin appears next to the star. Pinned features stay on screen in a small panel when the menu is closed.
- **Profiles.** The Profiles page saves which features are on and their values under a name, and loads them again. Up to 20.
- **Notices.** Short messages show when a hotkey switches something or something fails. Switch them off on the Profiles page.
- **Keyboard.** Arrows move between rows, Enter or Space presses, Left and Right change a slider, and Escape closes the menu.

Favorites, pins, profiles and spots are stored on the player's PC. They are not part of the menu you share. The star, pin, search and notices need Seer's own menu. The simpler menu drawn by the game's own UI does not have all of them.

### Advanced: scripts

A script is a short [Lua](https://www.lua.org) program for things the pieces cannot do. In Menu Builder, open **Advanced: scripts** and add an empty one or an example:

| Example | What it does |
| --- | --- |
| Heal on a key | Press H to fill your health |
| Repeating refill | Every 2 seconds, tops your gold up to 500 |
| Text on the screen | Writes a line in the top left corner |
| Menu button | Adds a button to the menu that gives 100 gold |

The names in the examples are made up. Change them to the names in your game. Press **Run** to try a script and **Stop** to end it. The log shows errors with their line number. In the game, each script is a switch in the menu, with the controls it added under it.

> A script from someone else can still change or damage the game and its saves, using the game's own functions. Only turn on scripts from people you trust, and read them first. Back up your saves.

Scripts that arrive in a shared menu are off until you turn them on. An exported player DLL holds only the scripts you turned on, and they start on for the player.

Everything a script can use from Seer:

| Function | What it does |
| --- | --- |
| `seer.find("Class.value")` | Finds a class or one of its values by name. Returns nothing and the reason when it is not there |
| `seer.find(object, "value")` | The same, on an object you already have |
| `seer.all("Class", limit)` | A list of the live objects of a class, up to 500 |
| `seer.get(value)` or `seer.get(object, "value")` | Reads a value |
| `seer.set(value, new)` or `seer.set(object, "value", new)` | Changes a value |
| `seer.call(function, ...)` or `seer.call(object, "function", ...)` | Calls a function and returns its result |
| `seer.feature("name")` | One of your features, with `:on()`, `:off()` and `:set(number)` |
| `seer.every(seconds, fn)` | Runs `fn` again and again, at least 0.05 seconds apart |
| `seer.on_key("H", fn)` | Runs `fn` when the key is pressed, for example `"F5"` or `"Ctrl+H"` |
| `seer.notify("text")` | Shows a notice and writes it to the log |
| `seer.log(...)` | Writes to the script log. `print` does the same |
| `seer.draw(fn)` | Calls `fn(d)` about 30 times a second to draw on screen. `d.width` and `d.height` are the screen size |
| `d:text(x, y, text, color)` | Writes text. A color looks like `"#3ddc84"` and is white when left out |
| `d:box(x, y, width, height, color)` | Draws a box |
| `d:line(x1, y1, x2, y2, color)` | Draws a line |
| `d:circle(x, y, radius, color)` | Draws a circle |
| `seer.world.camera()` | The camera's `pos`, `forward`, `up` and `fov`, or nothing |
| `seer.world.player()` | Where the player is (`x`, `y`, `z`) and the `map`, or nothing |
| `seer.world.project(x, y, z)` | Where that point is on screen, or nothing when it cannot be seen |
| `seer.menu.button("title", fn)` | Adds a button |
| `seer.menu.toggle("title", fn)` | Adds a switch. `fn` gets true or false |
| `seer.menu.slider("title", min, max, start, fn)` | Adds a slider. `fn` gets the number |

Limits:

- Each run (the first run, a timer, a key or a draw) stops after 2 seconds.
- A script can use 32 MB of memory and be 200 KB long.
- At most 8 scripts run at once.
- A script can have 50 timers, 50 keys, 50 draw functions and 50 controls, and draw 500 shapes.
- A script that fails or takes too long is turned off.
- Stopping a script puts back the features it switched. Values it changed with `seer.set` stay changed.

Blocked: a script gets only Lua's basic, text, table, math, UTF-8 and coroutine functions. It cannot load other code. Seer also refuses the parts of a game it knows can reach files, the internet, other programs or any function by its name, such as .NET file and network classes, engine console commands and Unreal save slot functions. A game is large and that list may miss something.

### Change how it looks

Open **Look** next to **Pages and rows**. Pick a layout and a theme, then change anything you like. The preview follows along, and **Checkered**, **Light** and **Dark** behind it show how see-through the menu is.

| Layout | What you get |
| --- | --- |
| Sidebar | Pages down the left side |
| Top bar | Pages along the top, with a details panel |
| Dock | Two columns with pages along the bottom |
| Wide | Two columns with a details panel |
| Panels | Separate floating panels |
| Compact | A small, simple window. Menus from older versions open as this |

A layout never changes your colors, and a theme never moves anything. The themes are Slate, Orbit, Ember, Midnight and Paper.

- **Arrangement**: where the page list goes, one or two columns, the size, and the space between rows. **Details panel** shows the help for the row you point at. **Separate panels** splits the menu into pieces.
- **Background**: one color, a gradient, or your own picture. Add stripes, dots or a grid on top. **Opacity** goes from solid to fully clear, and the text and buttons stay solid.
- **Colors and shape**: every color, the corners and the border. Seer warns you when text would be hard to read.
- **Font**: one that comes with Windows, your own `.ttf` or `.otf` file, or one from the game's folder. A game font is read from the player's own copy of the game and is never put in your menu. Check that the license of a font you add lets you share it.
- **Logo**: a picture next to the title. For an icon on a page, open the page under **Pages and rows** and use **Page icon**: pick a built-in one or your own picture.

Pictures and fonts you add are kept in the `mod_menu_files` folder next to the DLL. An exported menu carries the ones it uses.

In the game, drag the top of the menu to move it and drag its bottom corner to make it bigger or smaller. Double-click the corner to undo both. Seer remembers the place and size in `seer_menu.json`.

### Share it with players

When the menu is how you want it, press **Share** and pick **For players**. Seer builds a `version.dll` that holds your menu, your features and the offsets they use, and your browser saves it where you choose.

- Drop it next to the game exe, the same as Seer. It opens your menu with its hotkey and nothing else: no dashboard, no explorer.
- Players can turn features on and off and change values and hotkeys. Their choices are kept in `seer_player.json`. Deleting that file resets them.
- It only loads for the game it was made for. Any other program just gets the normal `version.dll`.
- The menu shows "Made with Seer" at the bottom.
- If a game update moves something, the DLL tries the same repairs Seer does. Features that still cannot be found turn off with a reason in `seer.log`.
- An exported DLL cannot export again. Make changes in Seer and export a new one. Another menu maker can open your DLL in Seer and build on the menu inside.
- A value found as *This run* in **Find a value** has an address that means nothing on another PC. Features made from one are left out, and the Share window names them.

Seer is [GPL-3.0](../LICENSE). If you share an exported DLL, offer its source under the GPL too and include [THIRD_PARTY_NOTICES](../THIRD_PARTY_NOTICES.md).

### Share it with other menu makers

Press **Share** and pick **For menu makers**. You get a `.seermenu` file to send on Discord, Nexus Mods or anywhere else. It holds your pages, look, pictures, fonts and the features on your pages, with the offsets they use. You can add your name and a note. Your folders, your account name and which features you had on stay out of it.

To open one, press **Open a menu** in Menu Builder, or drop the file on the page. An exported DLL works too: Seer reads the menu inside and does not run the DLL.

1. Look at what is in it. Seer shows who made it, the game and version it was made for, and what each feature does. Names are not checked, so anyone can type any name.
2. Choose **Add its pages to my menu** or **Replace my menu**, with or without its look. Your own features stay either way.
3. Seer says how many features are ready. Many only work once you have loaded into the game.

![Open a menu](screenshots/26-open-a-menu.png)

- Every feature arrives turned off. If one of your features already uses a hotkey, yours keeps it.
- A menu made for another game can only give you its look.
- **Undo** at the top of Menu Builder puts everything back. It is there until you open another menu or close the game.
- Features that change the game's code or run its functions are marked. Only open menus from people you trust.

### Target a nested managed object

For Unity Mono and .NET games, including Godot C#, you can set a feature's `target.instance` in `mod_features.json` to a path such as `static:Game.RunManager::Instance.State.Players[0].Combat`. Use the actual names from your game. Set the target class to the class of the final object and specify the field or property on that object.

The first member must be static. Each following step reads an instance field or property. Use `[0]` for the first list entry, `[1]` for the second, and so on. An index follows the slot, so a different player can occupy it after a reorder. Use `[only]` if you want the feature to wait unless the list has exactly one entry. Paths support up to 12 steps and indexed collections that implement `IList`. Missing entries resolve to no target.

Discover follows objects inside managed dictionaries and hash sets. Dictionary paths use a typed key, so inserting or removing other entries does not change the target. String, integral, Boolean, character, enum, and GUID keys are supported. Hash set paths identify an object for the current session only. After a restart, run Discover again. A removed set member cannot redirect a saved feature to another member.

Discovery checks up to 64 entries per collection and 4,096 steps overall. A keyed lookup checks up to 4,096 entries. These paths target fields on objects inside the collection. They do not replace keys or set members.


### Native feature paths

In an IL2CPP feature, an `instance` such as `static:Game.World::Instance.Players[0].Stats` follows reference fields and properties. An index selects an object from a one-dimensional reference array or an integer indexer. The target class must match the final object. You can also use `named:Hero` for a Unity object with a unique name.

IL2CPP discovery follows relevant static game state into fields, reference arrays, lists, dictionaries, and hash sets. For example, `static:Game.Roster::Players[key:7]` selects an object by integer key. `static:Game.Roster::Party[id:19]` selects a set member by a unique ID field. String keys use `s` followed by UTF-8 hex. Use the path Discover generates. Only recognized signed-hash entry layouts with at most 4,096 slots are supported. Seer skips duplicate IDs and cannot resolve a set member without a supported ID. Primitive array fields such as `Scores[2]` are read-only.

In an Unreal feature, use a property path such as `Stats.Health` for an embedded struct, `Scores[2]` for a fixed array, or `Players[1].Health` for a reflected array of object references. These examples use placeholder names. Seer can also read numeric elements of dynamic arrays. These reads copy the value and leave the array unchanged.

On 64-bit UE4 and UE5, Seer can read an integer map value with `Scores[key:7]` or check membership with `Unlocked[key:7]`. Both use reflected 32-bit integers and the default 80-byte container with an inline allocation mask. Missing map keys return no value. Set membership returns true or false. Seer skips unknown layouts and does not write to sparse storage.

Unreal functions can be called from the Explorer, or on a hotkey as a feature. Type vectors and other plain structs as `1, 2, 3`, objects as their `uobj:` id, and names as a name the game already uses. The return value is shown. Functions of a static library need no live object. If Seer reports that it could not find ProcessEvent, see [the offsets format](offsets-format.md#unreal).

Unreal discovery starts at the local player list and checks the first controller, its pawn, and related gameplay objects. It only suggests live nested fields when the full path resolves to the same object and field. Other class suggestions can still appear by name.

In a GDScript game (Godot 4.1 or later), a feature names the node, its script and a property path such as `stats:health` or `party:#0:hp`. `#0` is a list index or a whole number key. If the node has moved, Seer uses the first node with the same script. Dictionary keys that contain a colon can be read but not edited.

## Dumper

Saves what the game knows about itself to the `dump` folder next to the DLL. Pick what you want to do, press **Dump now**, and keep playing. After a dump, the page lists each file with what to open it with. **Open the dump folder** shows the files.

| What you want | Files |
| --- | --- |
| Write C++ (Unreal) | `unreal/sdk/`, `example.cpp`, `offsets.hpp`, `offsets.json`, `functions.csv` |
| Read the game's code | `dump.cs` for C# games, `types.jsonl` for every engine, `unreal/objects.txt` and `enums.txt`, `godot/scripts.gd`, `scene_tree.txt` and `classes.txt` |
| Open it in IDA or Ghidra | IL2CPP: `il2cpp.h`, `script.json` and `stringliteral.json`, for Il2CppDumper's scripts. Unreal: `names.idc` for IDA (IDA Free too), `names.py` for Ghidra, and `script.json` |
| View Unreal assets | `unreal/mappings.usmap`, for FModel and UAssetGUI |
| Find things in any program | `native/modules.txt`, `exports/`, `rtti_classes.txt`, `classes.hpp`, `strings.txt`, `offsets_scaffold.json` |

`README.txt` in the folder lists what was left out and why. Offsets and addresses are for this version of the game only, so dump again after an update.

`types.jsonl` has one type on each line, in the same form for every engine: its members, their types and offsets, functions with their inputs, and enum values. It is easy to read from your own scripts.

An Unreal game with `.pak` files also gets `paks.txt`: each file's size, pak version and mount point, and whether its file list is locked. The mount point is the folder inside the game where the pak's content goes, so give your mod pak the same one as the game's pak. A locked list is encrypted, and Seer does not show what is inside it. For `.utoc` files it lists only the version.

### What changed since the last version

Seer keeps a small list of the game's types for each version you dump or search. After an update, dump again and the page shows what was added, removed, moved or changed type, with anything your features use at the top. The full list is in `changes.txt`. Seer keeps the last five versions, and [Patch Diff](#game-versions) compares any two of them. **Forget this game** on Start here deletes them all, and exported menus keep none.

### Unity IL2CPP

Class names, offsets, functions and text come from the running game, so most of the dump works even when the metadata file is encrypted. `stringliteral.json` holds all of the game's text and needs a metadata file Seer can read. In `script.json`, text and class addresses cover what the game had loaded, so play a little before you dump.

To use `il2cpp.h` in your own C project, build with `/std:c11` or later. C++ projects need nothing extra.

### Using an Unreal SDK dump

Add `unreal/sdk/SDK.hpp` to a C++17 project built for the game's architecture (x64 or x86, MSVC or clang-cl). Call `seer_sdk::Init()` once, then use the game's classes, fields and functions by name. `unreal/example.cpp` shows how to find the player's pawn, read a field and call a function.

Game functions must run on the game thread, for example from a hook on a function the game calls every frame. The SDK only reads the game's memory structures: it never frees or grows the game's strings and arrays, so strings and arrays that a function returns are never freed.

Fields whose type Seer could not verify are left as padding with a comment, and functions it could not build are listed as comments with the reason. `sdk/Facts.hpp` lists anything Seer could not find in the game. Dump again after a game update.

![Dumper](screenshots/25-dumper.png)

## Explorer

Unreal games can start before the object and name tables are available. Seer retries twice during startup. Explicit layout settings take precedence. For automatic detection, Seer checks compatible layout variants against reflected fields. If those checks fail, you can still browse declarations when the tables are available, but property editing stays disabled. Class declarations alone do not establish valid instance values.

Pick the engine at the top: Unity, C# (.NET and Godot C#), Unreal, Godot or Native (always there).

In Unity games the tree starts with **Objects in the scene** (GameObjects and their children), then the assemblies and their classes. A class page lists its live instances. In Unreal games, a class page lists its live objects, properties and functions.

- **Search** (the search bar, the Search button at the top, Ctrl+K or /) finds values, functions, classes and objects by name across the whole game, with the game's own code first. The first search makes a list of everything in the game. That takes a few seconds in most games and about a minute in a big Unreal game, and you can keep playing. Later searches use that list until the game updates. Pick **Values**, **Functions**, **Classes** or **Things in the game** to narrow it down, or write `type: float` to find values of one type. Clicking a field or method opens the live object (the local player when there is one) and highlights that row. Press **Refresh list** if the game has loaded more since, which Unreal games often do.
- **Find by shape** (a button in Search) finds a class by what is inside it, which helps when a game's names are scrambled. Say what it is **Built on** (for example `MonoBehaviour`), add the kinds of values it **Contains** and how many of each, or give a range for the number of fields. **More options** adds values in an exact order, what a function takes and gives back, and the game file. Fill in one thing or several. Click a result to open the class.
- Two switches sit under the search box of **Classes** and at the top of **Find by shape**. **Hide empty classes** (on by default) leaves out classes with no values and no functions of their own. **Only classes in use right now** keeps those that have an object in the game at this moment. In games where Seer cannot tell, that switch is off and says why.
- **Tree** on the left. Click a node to open it and show its children. Type to filter, arrow keys to move.
- **Inspector** on the right. Edit a value and press Enter. **Live** is on by default and refreshes every second. Turn it off to freeze the view.
- Row actions:
  - **Watch** adds it to Offsets & Log with a sparkline.
  - **Pin** adds it to `mod_offsets.json` (after Save).
  - **Feature** (on every row you can change) makes it a feature with an optional hotkey. **Test once** in that dialog writes the value or calls the method without saving, so you can see it work first.

![Explorer](screenshots/1-explorer-unity.png)

### Used by

Press **Used by** on a value, a function or a class to see which parts of the game use it. For health, look at **Changes it** first: those functions deal damage or heal, so they are good ones to turn into a feature. Press **Used by** on a result to follow the trail, and **Back** to return.

| Game | Values | Functions |
| --- | --- | --- |
| Unity Mono, .NET, Godot C# | What changes them and what reads them | What calls them and what they use |
| Unity IL2CPP | Not possible, the compiled code does not keep the names | What calls them and what they call |
| Unreal | Blueprints that use them, not the game's C++ | Blueprints and C++ that call them |
| Godot scripts | Not yet | Not yet |

A class also shows its child classes, where it is used as a type, and which of your features use it. The window says what Seer could not see, so an empty list does not always mean that nothing uses it.

![Used by](screenshots/27-used-by.png)

### View code

Press **Code** on a function in the Explorer or in a search result, or the code button in Discover, to see what it does. **Used by** results have it too. Names in the code are links: press one to open it, and **Back** to return. **Copy** takes the text, and **Make a feature** works from there.

| Game | What you see |
| --- | --- |
| Unity Mono, .NET, Godot C# | C#, or the IL it was compiled to |
| Unity IL2CPP | Assembly, with calls named where Seer knows them. Calls through virtual methods or delegates have no name |
| Unreal 4 and 5 | The Blueprint's steps as a readable list. For a C++ function, its assembly |
| Unreal 3 | An UnrealScript listing. In some games, such as Dishonored, it can stop early, and a note says why |
| Godot GDScript | The script's source when the game has it. Otherwise it is rebuilt from the compiled script, without comments or the original spacing. Encrypted scripts show names only |
| Native | Assembly |

C# code is read by a small helper program that Seer starts the first time you ask for it. See [What Seer does on your PC](../README.md#what-seer-does-on-your-pc-and-why-antivirus-tools-flag-it). If Windows or your antivirus blocks it, you see only the function's signature, and everything else keeps working.

### Watch calls

Shows when a function runs. Press **Watch calls** on a function, or the eye button in Discover. Then play. The window counts the calls, the rate per second, the last values passed in and who called it.

- It works in C# games (Mono, IL2CPP, .NET), Unreal and native code. It does not work in GDScript.
- It shows what goes into a function, not what comes back. In 32-bit games some values may be missing.
- In .NET and Godot C# games, Seer cannot watch some functions (about a third in the games we tested), and it does not show who called.
- You can watch up to 20 functions, one watch at a time, for up to 60 seconds.
- A function that runs more than 5,000 times a second is only counted. Over 200,000 times a second, Seer stops watching it.
- Seer refuses some functions, such as very short ones or ones something else already changed. The window lists them with the reason.

Watching puts a hook into the game's code, and that can crash some games. If the game crashes while Seer is watching, Start here says so next time. Save your game first.

### Native tools

| Tool | Use |
| --- | --- |
| Memory | Hex view with typed values. Type an address or chain like `[[Game.exe+0xC030]+0x8]` |
| Pointer chain | Follows a chain live and shows every step |
| Code | Disassembly. Any line can become a NOP patch feature |
| Struct | Reads memory as a struct from `structs` |
| Call | Calls a function with arguments. Bad calls are caught and the game keeps running |

![Native](screenshots/4-explorer-native.png)

## Offsets & Log

- Every target with its status: **ok**, **healed**, **pending** (needs you) or **broken**.
- **Rescan** runs the anchors again. **Pending** targets list their candidates; click **Use this** on the right one.
- **Repair policy:** *One strong match* applies a repair when the match is clearly right. *Always ask* waits for you. A renamed Unity, .NET or Unreal member is only a guess from its name, so it always waits for you.
- **Dump** downloads the current offsets. **Save** writes `mod_offsets.json`.
- Watches, hooks (turn any hook on or off) and the live log are below.

Repairs are live right away but are lost on restart until you press **Save**. A banner reminds you.

![Health](screenshots/6-health.png)

## Patch Diff and Codegen

### Game versions

See what a game update changed. Seer saves a list of the game's types the first time you search or dump each version, and keeps the last five. Pick two versions and press **Compare**. Changes to anything your features use come first. Use the filters and the search box to go through the rest.

### Offsets files

Compare two offsets files: the saved file, this session, or any file you upload or drop. Each side can have its own file. Changes are marked moved, renamed, broken, added or removed. Export the result as `mod_offsets.json`, `offsets.hpp` or `Offsets.cs`.

Try it with `examples/offsets/mod_offsets_v1.0.json` and `mod_offsets_v1.1.json`.

![Patch Diff](screenshots/7-diff.png)

## Features

Everything you saved from the Explorer, Discover or Find a value. **Add custom** makes one by hand: type a Unity class and member (for example `Player` and `m_maxFoods`), or a memory address or pointer chain, press **Check it reads**, then **Next**.

- Turn features on or off.
- Change values with the slider, the - and + buttons, or by typing the number.
- Set hotkeys, edit, or delete. A hotkey can be a letter, a number, F1 to F24, a numpad number, Space, Enter, Insert, Home, End, Page Up, Page Down or an arrow key, with Ctrl, Shift or Alt. Tab moves to the next control and is not captured.

> Changing values the game does not expect can crash it or break a save. Try new features on a spare save, and keep a backup of your saves.

| Kind | Does |
| --- | --- |
| toggle | On / off. On writes the on value (or calls a method with `true`), off writes the off value (or calls it with `false`). **Keep it on** writes the on value again every 50 ms |
| freeze | Keeps writing a value |
| set | Writes a value once (a button) |
| scale | Multiplies the value. Turning it off puts back the last value the game set. Use it for stats such as speed or damage, not for amounts that go up and down such as health or money |
| clamp | Keeps a value between min and max |
| patch | Writes bytes, puts the original back when turned off |
| call | Calls a function or method (a button) |

If a feature's target breaks after an update, the runtime tries to heal it. If that fails, only that feature turns off and shows why. If it asks for your approval, open Offsets & Log and pick the match.

The same features show up in your in-game menu's Self-found tab. See [menu-integration.md](menu-integration.md).

![Features](screenshots/8-features.png)

## Settings

The gear button sets the accent color. The sun/moon button switches light and dark. Both are saved in `seer.ini`.

## seer.ini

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
toggle_hint=Ctrl+F7

[overlay]
hint=on            ; status text in the top left of the game

[log]
level=info         ; debug, info, warn or error
console=off
```

A bad value logs a warning and uses the default. Delete the file to reset everything.
