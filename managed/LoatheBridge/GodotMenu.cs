#if SEER_DOTNET
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using Map = System.Collections.Generic.Dictionary<string, object>;

namespace Loathe.Bridge
{
    // Use the root viewport so scene changes and rendering drivers are independent of the UI.
    internal static class GodotMenu
    {
        static object layer, hint, panel, title;
        static GodotView view;
        static string themed;
        static readonly MenuState State = new MenuState();
        static readonly List<object> Actions = new List<object>();

        public static object Poll()
        {
            // Focus, and values the game never answered, are only visible from the main thread.
            var v = view;
            if (v != null && v.NeedsTick)
                try { Pump.Run(() => { v.Tick(); return null; }); }
                catch { }
            lock (Actions)
            {
                var batch = Actions.ToArray();
                Actions.Clear();
                return J.Obj("actions", new List<object>(batch));
            }
        }

        internal static void Act(params object[] kv)
        {
            lock (Actions) Actions.Add(J.Obj(kv));
        }

        internal static void Set(object node, string key, object value)
        {
            var p = node.GetType().GetProperty(key);
            p.SetValue(node, p.PropertyType.IsEnum ? Enum.ToObject(p.PropertyType, value) : value, null);
        }

        internal static object Vector(float x, float y)
        {
            return Activator.CreateInstance(Unity.T("Godot.Vector2"), x, y);
        }

        internal static object Add(object parent, string type, string text = null)
        {
            var node = Activator.CreateInstance(Unity.T("Godot." + type));
            if (text != null) Set(node, "Text", text);
            parent.GetType().GetMethod("AddChild").Invoke(parent, new object[] { node, false, Type.Missing });
            return node;
        }

        static void Close()
        {
            if (panel != null && GodotApi.Alive(panel))
            {
                Set(panel, "Visible", false);
                Unity.Call(panel, "QueueFree");
            }
            panel = null;
            view = null;
            themed = null;
            if (State.Typing(false, 0) == false) Act("op", "typing", "on", false);
        }

        // The look's colors and text size. A game whose Godot lacks one of these keeps its own theme.
        static void Dress(object panel, Map menu)
        {
            var look = MenuLook.Of(menu);
            var key = Json.Write(J.Obj("look", MenuRows.Get(menu, "look"), "accent", J.Str(menu, "accent")));
            if (key == themed) return;
            themed = key;
            try
            {
                Func<string, object> name = s => Activator.CreateInstance(Unity.T("Godot.StringName"), s);
                Func<float[], object> color = c => Activator.CreateInstance(Unity.T("Godot.Color"), c[0], c[1], c[2], c[3]);
                if (look.Back != null)
                {
                    var box = Activator.CreateInstance(Unity.T("Godot.StyleBoxFlat"));
                    Set(box, "BgColor", color(look.Back));
                    GodotView.Do(panel, "AddThemeStyleboxOverride", name("panel"), box);
                }
                var theme = Activator.CreateInstance(Unity.T("Godot.Theme"));
                if (look.Size > 0) Set(theme, "DefaultFontSize", look.Size);
                if (look.Text != null)
                    foreach (var type in new[] { "Label", "Button", "CheckBox", "LineEdit" })
                        GodotView.Do(theme, "SetColor", name("font_color"), name(type), color(look.Text));
                if (look.Text != null) GodotView.Do(theme, "SetColor", name("font_unselected_color"), name("TabBar"), color(look.Text));
                if (look.Accent != null)
                {
                    GodotView.Do(theme, "SetColor", name("font_selected_color"), name("TabBar"), color(look.Accent));
                    GodotView.Do(theme, "SetColor", name("font_pressed_color"), name("CheckBox"), color(look.Accent));
                }
                Set(panel, "Theme", theme);
            }
            catch { }
        }

        public static object Update(Map args)
        {
            Pump.Install();
            if (!Pump.HasFrame) return J.Obj("waitingForFrame", true);
            try { return Pump.Run(() => Draw(J.Sub(args, "menu"), J.Sub(args, "hint"))); }
            catch (Exception e) { return J.Obj("error", e.GetBaseException().Message); }
        }

        static string Driver()
        {
            try
            {
                var method = Unity.T("Godot.RenderingServer")?.GetMethod("GetCurrentRenderingDriverName");
                return (method?.Invoke(null, null) as string ?? "").ToLowerInvariant();
            }
            catch { return ""; }
        }

        static object Draw(Map menu, Map status)
        {
            var root = GodotApi.Root();
            if (root == null) return J.Obj("waitingForFrame", true);
            bool show = J.Bool(status, "visible"), open = J.Bool(menu, "enabled") && J.Bool(menu, "visible");
            if (layer == null || !GodotApi.Alive(layer))
            {
                if (!show && !open) return J.Obj("driver", Driver(), "installed", false);
                panel = null;
                view = null;
                layer = Add(root, "CanvasLayer");
                // Keep status above launcher canvases at 1000 and below embedded windows.
                Set(layer, "Layer", 1023);
                // The menu has to keep working while the game is paused.
                GodotView.TrySet(layer, "ProcessMode", 3);
                hint = Add(layer, "PanelContainer");
                Set(hint, "Position", Vector(10, 10));
                Set(hint, "MouseFilter", 2);
                Set(Add(hint, "Label", ""), "MouseFilter", 2);
            }
            Set(hint, "Visible", show);
            if (show) Set(Unity.Call(hint, "GetChild", 0, false), "Text", "  " + J.Str(status, "text") + "   " + J.Str(status, "tip") + "  ");
            if (!open) Close();
            else
            {
                try
                {
                    if (panel == null || !GodotApi.Alive(panel))
                    {
                        panel = Add(layer, "PanelContainer");
                        Set(panel, "Position", Vector(12, 60));
                        var outer = Add(panel, "VBoxContainer");
                        title = Add(outer, "Button", "");
                        GodotView.On(title, "Pressed", () => Act("op", "close"));
                        view = new GodotView(outer, State);
                    }
                    Set(title, "Text", J.Str(menu, "title", "Seer") + "   [Close]");
                    Dress(panel, menu);
                    view.Render(menu);
                }
                catch
                {
                    Close();
                    throw;
                }
            }
            return J.Obj("driver", Driver(), "installed", true, "hintVisible", Unity.Call(hint, "IsVisibleInTree"),
                         "menuVisible", open && (bool)Unity.Call(panel, "IsVisibleInTree"));
        }
    }

    // The tabs and rows. Controls are updated in place and only rebuilt when the rows
    // themselves change, so typing, a drag and an open list survive an update.
    internal sealed class GodotView
    {
        readonly MenuState state;
        readonly object tabs, subtabs, scroll, box, credit;
        readonly List<object> drawn = new List<object>();
        readonly List<Action<Map>> updates = new List<Action<Map>>();
        readonly Dictionary<string, object> fields = new Dictionary<string, object>();
        List<Map> subtabRows = new List<Map>();
        Map last;
        string shape, tabNames, subtabNames;
        bool setting, rebuilding, dragging, typing;

        public bool NeedsTick { get { return typing || state.Busy || fields.Count > 0; } }

        public GodotView(object outer, MenuState state)
        {
            this.state = state;
            tabs = GodotMenu.Add(outer, "TabBar");
            subtabs = GodotMenu.Add(outer, "TabBar");
            scroll = GodotMenu.Add(outer, "ScrollContainer");
            GodotMenu.Set(scroll, "HorizontalScrollMode", 0);
            box = GodotMenu.Add(scroll, "VBoxContainer");
            GodotMenu.Set(box, "SizeFlagsHorizontal", 3);
            credit = GodotMenu.Add(outer, "Label", "");
            On<long>(tabs, "TabChanged", i => { if (setting) return; state.Tab = (int)i; Again(); });
            On<long>(subtabs, "TabChanged", i =>
            {
                if (setting || i < 0 || i >= subtabRows.Count) return;
                state.Subtabs[state.Tab] = J.Str(subtabRows[(int)i], "key");
                Again();
            });
        }

        internal static void TrySet(object node, string key, object value)
        {
            if (node.GetType().GetProperty(key) != null) GodotMenu.Set(node, key, value);
        }

        internal static void On(object node, string name, Action handler) { Hook(node, name, handler); }
        static void On<T>(object node, string name, Action<T> handler) { Hook(node, name, handler); }

        static void Hook(object node, string name, Delegate handler)
        {
            var e = node.GetType().GetEvent(name);
            e.AddEventHandler(node, Delegate.CreateDelegate(e.EventHandlerType, handler.Target, handler.Method));
        }

        // Godot adds optional parameters between versions.
        internal static object Do(object node, string name, params object[] args)
        {
            foreach (var m in node.GetType().GetMethods(BindingFlags.Public | BindingFlags.Instance))
            {
                if (m.Name != name || m.IsGenericMethod) continue;
                var ps = m.GetParameters();
                if (ps.Length < args.Length) continue;
                var all = new object[ps.Length];
                bool fits = true;
                for (int i = 0; i < ps.Length; i++)
                {
                    all[i] = i < args.Length ? args[i] : Type.Missing;
                    fits &= i < args.Length || ps[i].IsOptional;
                }
                if (fits) return m.Invoke(node, all);
            }
            return null;
        }

        static bool Focused(object node) { return true.Equals(Do(node, "HasFocus")); }

        void Again() { if (last != null) Render(last); }

        public void Render(Map menu)
        {
            last = menu;
            // Redrawing now could free the slider under the player's mouse.
            if (dragging) return;
            var list = MenuRows.List(menu, "tabs");
            state.Tab = Math.Max(0, Math.Min(state.Tab, list.Count - 1));
            var names = list.ConvertAll(t => J.Str(t as Map, "name", "Tab"));
            SetTabs(tabs, ref tabNames, names, state.Tab, names.Count > 1);
            var page = MenuRows.Arrange(list.Count > 0 ? MenuRows.List(list[state.Tab] as Map, "items") : list, state.Tab, state);
            subtabRows = page.Subtabs;
            int open = Math.Max(0, subtabRows.FindIndex(s => J.Str(s, "key") == page.Open));
            SetTabs(subtabs, ref subtabNames, subtabRows.ConvertAll(s => J.Str(s, "text")), open, subtabRows.Count > 0);
            GodotMenu.Set(scroll, "CustomMinimumSize", GodotMenu.Vector((float)J.Num(menu, "width", 380), 350));
            GodotMenu.Set(credit, "Text", J.Str(menu, "credit"));

            string focus = null;
            object caret = null;
            string next = Shape(state.Tab, page);
            if (next != shape)
            {
                foreach (var f in fields)
                    if (Focused(f.Value)) { focus = f.Key; caret = f.Value.GetType().GetProperty("CaretColumn").GetValue(f.Value, null); }
                rebuilding = true;
                Build(page);
                shape = next;
            }
            for (int i = 0; i < updates.Count; i++)
            {
                if (updates[i] == null) continue;
                try { updates[i](page.Rows[i].Map); }
                catch { }
            }
            object field;
            if (focus != null && fields.TryGetValue(focus, out field))
            {
                Do(field, "GrabFocus");
                GodotMenu.Set(field, "CaretColumn", caret);
            }
            rebuilding = false;
        }

        void SetTabs(object bar, ref string had, List<string> names, int current, bool show)
        {
            setting = true;
            GodotMenu.Set(bar, "Visible", show);
            string wanted = Json.Write(names.ConvertAll(n => (object)n));
            if (wanted != had)
            {
                Do(bar, "ClearTabs");
                foreach (var n in names) Do(bar, "AddTab", n);
                had = wanted;
            }
            if (names.Count > 0) GodotMenu.Set(bar, "CurrentTab", current);
            setting = false;
        }

        // Everything that decides which controls exist. Values and labels are left out.
        string Shape(int tab, MenuPage page)
        {
            var all = new List<object> { (long)tab };
            foreach (var row in page.Rows)
            {
                var m = row.Map;
                var inputs = MenuRows.List(m, "inputs").ConvertAll(o =>
                {
                    var input = o as Map;
                    if (input == null) return o;
                    var copy = new Map(input);
                    copy.Remove("value");
                    return copy;
                });
                all.Add(J.Obj("key", row.Key, "type", J.Str(m, "type"), "control", J.Str(m, "control"), "button", J.Bool(m, "button"),
                    "available", J.Bool(m, "available", true), "help", J.Str(m, "help").Length > 0, "choices", MenuRows.Get(m, "choices"),
                    "inputs", inputs, "open", state.Open == row.Key || state.Open.StartsWith(row.Key + ":") ? state.Open : ""));
            }
            return Json.Write(all);
        }

        void Build(MenuPage page)
        {
            foreach (var node in drawn) Free(box, node);
            drawn.Clear();
            updates.Clear();
            fields.Clear();
            foreach (var row in page.Rows)
            {
                var node = GodotMenu.Add(box, "VBoxContainer");
                try { updates.Add(BuildRow(node, row)); drawn.Add(node); }
                catch
                {
                    Free(box, node);
                    foreach (var key in new List<string>(fields.Keys))
                        if (key.StartsWith(row.Key + ":")) fields.Remove(key);
                    drawn.Add(GodotMenu.Add(box, "Label", "This row could not be drawn."));
                    updates.Add(null);
                }
            }
        }

        static void Free(object parent, object node)
        {
            Do(parent, "RemoveChild", node);
            Do(node, "QueueFree");
        }

        static void Text(object node, string text) { GodotMenu.Set(node, "Text", text); }

        static object Button(object parent, string text, Action pressed)
        {
            var button = GodotMenu.Add(parent, "Button", text);
            On(button, "Pressed", pressed);
            return button;
        }

        static object Small(object parent)
        {
            var label = GodotMenu.Add(parent, "Label", "");
            GodotMenu.Set(label, "AutowrapMode", 3);
            Dim(label);
            try { Do(label, "AddThemeFontSizeOverride", Activator.CreateInstance(Unity.T("Godot.StringName"), "font_size"), 12); }
            catch { }
            return label;
        }

        static void Dim(object node)
        {
            GodotMenu.Set(node, "Modulate", Activator.CreateInstance(Unity.T("Godot.Color"), 1f, 1f, 1f, 0.6f));
        }

        static void Tip(object node, string tip)
        {
            GodotMenu.Set(node, "TooltipText", tip);
            // Labels ignore the mouse by default, which also hides their tooltip.
            GodotMenu.Set(node, "MouseFilter", 1);
        }

        // Makes one row's controls and returns what brings them up to date.
        Action<Map> BuildRow(object node, MenuRow row)
        {
            var now = row.Map;
            string type = J.Str(now, "type"), key = row.Key;
            switch (type)
            {
                case "separator": GodotMenu.Add(node, "HSeparator"); return null;
                case "header":
                case "text":
                    var words = GodotMenu.Add(node, "Label", "");
                    GodotMenu.Set(words, "AutowrapMode", 3);
                    return m => Text(words, J.Str(m, "text"));
                case "section":
                    var fold = Button(node, "", () => { state.Folds[J.Str(now, "key")] = !state.Folded(now); Again(); });
                    return m => { now = m; Text(fold, (state.Folded(m) ? "\u25BA " : "\u25BC ") + J.Str(m, "text")); };
                case "reset":
                    var reset = Button(node, "", () =>
                    {
                        if (state.ResetClick(key, Environment.TickCount)) GodotMenu.Act("op", "reset");
                        Again();
                    });
                    return m => Text(reset, state.IsArmed(key, Environment.TickCount) ? "Click again to reset" : J.Str(m, "text", "Reset"));
                case "feature": break;
                default: return null;
            }

            string id = J.Str(now, "id");
            var line = GodotMenu.Add(node, "HBoxContainer");
            var parts = new List<Action<Map>>();
            if (!J.Bool(now, "available", true))
            {
                var name = GodotMenu.Add(line, "Label", "");
                Dim(name);
                var why = Small(node);
                return m =>
                {
                    Text(name, MenuRows.Label(m));
                    Text(why, J.Str(m, "reason", "Not available."));
                    Tip(name, J.Str(m, "tip"));
                };
            }

            object main;
            if (J.Bool(now, "button"))
            {
                main = Button(line, "", () => GodotMenu.Act("op", "trigger", "id", id));
                parts.Add(m => Text(main, MenuRows.Label(m)));
            }
            else if (J.Bool(now, "bare"))  // a script's slider: only its value
            {
                main = GodotMenu.Add(line, "Label", "");
                parts.Add(m => Text(main, MenuRows.Label(m)));
            }
            else
            {
                object check = null;
                check = main = GodotMenu.Add(line, "CheckBox", "");
                On(check, "Pressed", () =>
                {
                    bool on = (bool)check.GetType().GetProperty("ButtonPressed").GetValue(check, null);
                    state.Hold(key + ":on", on, J.Bool(now, "enabled"), Environment.TickCount);
                    GodotMenu.Act("op", "enabled", "id", id, "on", on);
                });
                parts.Add(m =>
                {
                    Text(check, MenuRows.Label(m));
                    GodotMenu.Set(check, "ButtonPressed", true.Equals(state.Shown(key + ":on", J.Bool(m, "enabled"), Environment.TickCount)));
                });
            }

            Func<object> value = () => state.Shown(key + ":value", MenuRows.Number(MenuRows.Get(now, "value")), Environment.TickCount);
            Action<object> send = v =>
            {
                var had = value();
                if (MenuRows.Format(v) == MenuRows.Format(had)) return;
                state.Hold(key + ":value", v, MenuRows.Get(now, "value"), Environment.TickCount);
                GodotMenu.Act("op", "value", "id", id, "value", v);
            };
            switch (J.Str(now, "control"))
            {
                case "slider":
                    var slider = GodotMenu.Add(line, "HSlider");
                    GodotMenu.Set(slider, "SizeFlagsHorizontal", 3);
                    GodotMenu.Set(slider, "SizeFlagsVertical", 4);   // centered on its label
                    GodotMenu.Set(slider, "CustomMinimumSize", GodotMenu.Vector(120, 16));
                    GodotMenu.Set(slider, "Scrollable", false);   // the wheel scrolls the menu
                    var reading = GodotMenu.Add(line, "Label", "");
                    Func<double> at = () => Convert.ToDouble(slider.GetType().GetProperty("Value").GetValue(slider, null), CultureInfo.InvariantCulture);
                    On<double>(slider, "ValueChanged", d =>
                    {
                        if (setting) return;
                        var v = MenuRows.Snap(now, d);
                        Text(reading, MenuRows.Format(v));
                        if (!dragging) send(v);
                    });
                    On(slider, "DragStarted", () => dragging = true);
                    On<bool>(slider, "DragEnded", changed =>
                    {
                        dragging = false;
                        if (changed) send(MenuRows.Snap(now, at()));
                        Again();
                    });
                    parts.Add(m =>
                    {
                        var v = value();
                        setting = true;
                        GodotMenu.Set(slider, "MinValue", J.Dbl(m, "min"));
                        GodotMenu.Set(slider, "MaxValue", J.Dbl(m, "max", 100));
                        GodotMenu.Set(slider, "Step", J.Dbl(m, "step"));
                        GodotMenu.Set(slider, "Value", Convert.ToDouble(v, CultureInfo.InvariantCulture));
                        setting = false;
                        Text(reading, MenuRows.Format(v));
                    });
                    break;
                case "stepper":
                    Button(line, "-", () => { send(MenuRows.StepBy(now, value(), -1)); Again(); });
                    var count = GodotMenu.Add(line, "Label", "");
                    Button(line, "+", () => { send(MenuRows.StepBy(now, value(), 1)); Again(); });
                    parts.Add(m => Text(count, MenuRows.Format(value())));
                    break;
                case "number":
                    string typed = key + ":value";
                    var number = Field(line, typed);
                    Action commit = () =>
                    {
                        string draft;
                        if (rebuilding || !state.Drafts.TryGetValue(typed, out draft)) return;
                        state.Drafts.Remove(typed);
                        var v = MenuRows.ParseNumber(draft);
                        if (v != null) send(v);
                    };
                    On<string>(number, "TextSubmitted", t => { commit(); Again(); });
                    On(number, "FocusExited", () => { commit(); if (!rebuilding) Again(); });
                    parts.Add(m => Fill(number, typed, value()));
                    break;
                case "dropdown":
                    parts.Add(Dropdown(line, node, key, () => now, value, send));
                    break;
            }

            var inputs = MenuRows.List(now, "inputs");
            for (int i = 0; i < inputs.Count; i++)
            {
                int index = i;
                var spec = (Map)inputs[i];
                Func<Map> input = () => (Map)MenuRows.List(now, "inputs")[index];
                string kind = J.Str(spec, "kind"), at = key + ":in" + index;
                var entry = GodotMenu.Add(node, "HBoxContainer");
                var label = GodotMenu.Add(entry, "Label", J.Str(spec, "name"));
                Func<object> held = () => state.Shown(at, MenuRows.Number(MenuRows.Get(input(), "value")), Environment.TickCount);
                Action<object> put = v =>
                {
                    if (MenuRows.Format(v) == MenuRows.Format(held())) return;
                    state.Hold(at, v, MenuRows.Get(input(), "value"), Environment.TickCount);
                    GodotMenu.Act("op", "input", "id", id, "index", (long)index, "value", v);
                };
                if (kind == "bool")
                {
                    var tick = GodotMenu.Add(entry, "CheckBox", "");
                    On(tick, "Pressed", () => put((bool)tick.GetType().GetProperty("ButtonPressed").GetValue(tick, null)));
                    parts.Add(m => GodotMenu.Set(tick, "ButtonPressed", true.Equals(held())));
                }
                else if (kind == "enum") parts.Add(Dropdown(entry, node, at, input, held, put));
                else
                {
                    var text = Field(entry, at);
                    if (kind == "string") GodotMenu.Set(text, "MaxLength", MenuRows.TextLimit);
                    On<string>(text, "TextChanged", t =>
                    {
                        if (setting) return;
                        object v = kind == "number" ? MenuRows.ParseNumber(t) : t;
                        if (v != null) put(v);
                    });
                    On(text, "FocusExited", () => { if (rebuilding) return; state.Drafts.Remove(at); Again(); });
                    parts.Add(m => Fill(text, at, held()));
                }
            }

            object help = J.Str(now, "help").Length > 0 ? Small(node) : null;
            return m =>
            {
                now = m;
                Tip(main, J.Str(m, "tip"));
                if (help != null) Text(help, J.Str(m, "help"));
                foreach (var part in parts) part(m);
            };
        }

        object Field(object parent, string key)
        {
            var field = GodotMenu.Add(parent, "LineEdit");
            GodotMenu.Set(field, "SizeFlagsHorizontal", 3);
            On<string>(field, "TextChanged", t => { if (!setting) state.Drafts[key] = t; });
            fields[key] = field;
            return field;
        }

        // A field being typed in keeps its own text.
        void Fill(object field, string key, object value)
        {
            if (Focused(field)) return;
            string draft;
            string text = state.Drafts.TryGetValue(key, out draft) ? draft : MenuRows.Format(value);
            if (text == (string)field.GetType().GetProperty("Text").GetValue(field, null)) return;
            setting = true;
            Text(field, text);
            setting = false;
        }

        // Drawn as a button with its list under the row, so an open list is just state.
        Action<Map> Dropdown(object line, object node, string key, Func<Map> owner, Func<object> value, Action<object> send)
        {
            var current = Button(line, "", () => { state.Open = state.Open == key ? "" : key; Again(); });
            if (state.Open == key)
                foreach (Map choice in MenuRows.List(owner(), "choices"))
                {
                    var picked = MenuRows.Number(MenuRows.Get(choice, "value"));
                    Button(node, J.Str(choice, "name"), () => { send(picked); state.Open = ""; Again(); });
                }
            return m => Text(current, MenuRows.ChoiceName(owner(), value()) + " \u25BC");
        }

        public void Tick()
        {
            bool focused = false;
            foreach (var f in fields.Values) focused |= Focused(f);
            var beat = state.Typing(focused, Environment.TickCount);
            if (beat.HasValue) GodotMenu.Act("op", "typing", "on", beat.Value);
            typing = focused;
            if (state.Expired(Environment.TickCount)) Again();
        }
    }
}
#endif
