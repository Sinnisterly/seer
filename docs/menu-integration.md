# Menu integration: the Self-found tab

Features made in the dashboard show up live in your in-game menu, and changes made in game show up in the dashboard. In game you can toggle, change values, run actions and set hotkeys. Creating and editing features stays in the dashboard.

Every option below reads a revision counter. Rebuild your list only when it changes, so calling it every frame is cheap.

## Dear ImGui (DX11, DX12, Vulkan, OpenGL menus)

```cpp
#include "imgui.h"                       // your menu's own ImGui, first
#include <loathe/imgui_self_found.hpp>

if (ImGui::BeginTabItem("Self-found")) {
    loathe::imgui::DrawSelfFoundTab();   // plain ImGui widgets
    ImGui::EndTabItem();
}
```

To match your menu's look, swap any widget for your own:

```cpp
auto w = loathe::imgui::DefaultWidgets();
w.toggle = [](const char* label, bool* on, const char* tip) { return MyUi::Toggle(label, on, tip); };
w.slider = [](const char* label, double* v, double lo, double hi, double step) { return MyUi::Slider(label, v, lo, hi, step); };
w.header = [](const char* text) { MyUi::Section(text); };
loathe::imgui::DrawSelfFoundTab(w);
```

The header is header-only and does not link ImGui itself, so it always uses your copy.

If your mod brings its own ImGui, add `NO_OVERLAY` to `loathe_add_mod()` so the two copies do not clash. Seer's built-in ImGui overlay is then left out. For a menu that should work in any game, add `ANY_GAME` as well. See [Use it in your menu](use-in-your-menu.md#build-your-dll).

## Other native menus (C++)

In a render hook, use this. It never waits for the game: `features::snapshot()` and the `features::set_` functions can, and calling them there can freeze a game that draws on its own thread.

```cpp
#include <loathe/features.hpp>
#include <loathe/menu.hpp>

static uint64_t seen = 0;
static std::vector<loathe::features::View> rows;

void draw_self_found()
{
    if (loathe::menu::revision() != seen) {
        seen = loathe::menu::revision();
        rows = loathe::features::latest();
    }
    for (auto& f : rows) {
        if (!f.available) { MyUi::Disabled(f.name, f.reason); continue; }
        if (f.is_action) { if (MyUi::Button(f.name)) loathe::menu::act({ { "op", "trigger" }, { "id", f.id } }); continue; }
        bool on = f.enabled;
        if (MyUi::Toggle(f.name, &on)) loathe::menu::act({ { "op", "enabled" }, { "id", f.id }, { "on", on } });
        if (f.has_value && MyUi::Slider(f.name, &f.value, f.min, f.max)) loathe::menu::act({ { "op", "value" }, { "id", f.id }, { "value", f.value } });
    }
}
```

## Plain C exports

For menus in another DLL, C, Lua FFI and so on. See `runtime/include/loathe/c_api.h`.

```c
uint64_t Loathe_FeaturesRevision(void);
int  Loathe_FeatureCount(void);
int  Loathe_GetFeature(int index, LoatheFeature* out);
int  Loathe_ToggleFeature(const char* id);
int  Loathe_SetFeatureEnabled(const char* id, int on);
int  Loathe_SetFeatureValue(const char* id, double value);
int  Loathe_SetFeatureHotkey(const char* id, const char* hotkey);
int  Loathe_TriggerFeature(const char* id);
int  Loathe_OpenDashboard(void);
uintptr_t Loathe_GetTarget(const char* name);
int  Loathe_TargetStatus(const char* name);  // 0 ok, 1 healed, 2 pending, 3 broken, -1 unknown
```

Get them with `GetProcAddress(GetModuleHandleW(L"version.dll"), "Loathe_FeatureCount")`.

## Unity C# menus

Copy `managed/LoatheFeatures.cs` and `managed/SelfFoundPage.cs` into your menu. They need no extra references. Both are GPL-3.0, so if you share a menu that includes them, you must offer its source under the GPL too.

```csharp
void OnGUI()
{
    // inside your window
    Loathe.SelfFoundPage.Draw();
}
```

Or build your own page with the wrapper:

```csharp
if (LoatheFeatures.Available && LoatheFeatures.Changed())
    rows = LoatheFeatures.Snapshot();

foreach (var f in rows)
    if (f.IsAvailable && GUILayout.Toggle(f.Enabled, f.Name) != f.Enabled)
        LoatheFeatures.Toggle(f.Id);
```

## Hotkeys

Format: `F5`, `Ctrl+Shift+G`, `Alt+Num1`. Hotkeys only fire while the game window is focused.

## Menus from the Menu Builder

The Menu Builder saves a layout to `mod_menu.json`. With no mod menu, Seer draws it itself (ImGui on DirectX 9, 11, 12, Vulkan or OpenGL, Unity IMGUI in Unity Mono games, Godot UI in Godot C# games, or a window over the game). If your mod has its own menu, take the layout over so there is only one window:

```cpp
#include <loathe/menu.hpp>

loathe::menu::claim("My menu");        // stops Seer's own window
// each frame:
static uint64_t seen = 0;
static loathe::json menu;
if (loathe::menu::revision() != seen) { seen = loathe::menu::revision(); menu = loathe::menu::resolved(); }
// draw menu["tabs"][i]["items"]: see the rows below.
loathe::menu::act({ { "op", "enabled" }, { "id", id }, { "on", true } });   // see the actions below
```

| Row type | Fields |
| --- | --- |
| `feature` | `id`, `text`, `help`, `enabled`, `available`, `reason`, `button`, `control`, `value`, `min`, `max`, `step`, `choices`, `inputs` |
| `section` | `text`, `key`, `folded`. It holds the rows up to the next `section` or `subtab` |
| `subtab` | `text`, `key`. It holds the rows up to the next `subtab`. Rows before the first one show on every page |
| `header`, `text`, `reset` | `text` |
| `separator` | none |

Draw a button when `button` is true, otherwise a switch. `control` is `none`, `slider`, `stepper`, `number` or `dropdown`. `choices` lists `{name, value}`. `inputs` are the values a call asks for. `reason` is a finished sentence, ready to show. Skip row types you do not know, since later versions may add some.

| Action (`op`) | Fields |
| --- | --- |
| `enabled` | `id`, `on` |
| `value` | `id`, `value` |
| `input` | `id`, `index`, `value` |
| `trigger` | `id` |
| `hotkey` | `id`, `hotkey` |
| `close` | none. Hides the menu |
| `reset` | none. Puts back every value in the menu |
| `typing` | `on`. Send it at least every 500 ms while a text box has the keyboard. Seer's hotkeys pause until a second after the last one |

`resolved()` is a copy made a moment after each change, and `act()` is queued, so both are safe to call while drawing.

From C or C#, use `Loathe_MenuClaim`, `Loathe_MenuRevision`, `Loathe_MenuJson` and `Loathe_MenuAct` from `c_api.h`. The dashboard then shows "Inside My menu" as the renderer.
