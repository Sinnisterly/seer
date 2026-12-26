// In-game menu drawn with Unity's own IMGUI (OnGUI). Used when Seer's own overlay
// cannot draw in a Unity Mono game. The native side sends
// the menu with menu.update and collects clicks with menu.poll, so this file
// never calls back into native code.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;

namespace Loathe.Bridge
{
    // Unity calls OnGUI by name. The base class comes from the game's real UnityEngine.CoreModule.
    public sealed class LoatheOverlayBehaviour : UnityEngine.MonoBehaviour
    {
        void OnGUI() { Overlay.Draw(); }
    }

    public static class Overlay
    {
        static readonly object Lock = new object();
        static Dictionary<string, object> menu;          // latest menu from native
        static Dictionary<string, object> hint;          // status text for the top left corner
        static readonly List<object> Actions = new List<object>();
        static readonly MenuState State = new MenuState();
        static readonly Dictionary<string, float> Sliders = new Dictionary<string, float>();
        // IMGUI draws each frame several times and needs the same controls each time, so the menu
        // and anything that adds or removes controls only change at the start of a frame.
        static readonly List<Action> Later = new List<Action>();
        static readonly Dictionary<string, bool> Broken = new Dictionary<string, bool>();
        static Dictionary<string, object> drawing;
        static object host, rect, scroll;
        static string error, tip = "";
        static float contentHeight;
        static int depth;
        static bool fieldFocused;
        static MenuLook look = new MenuLook();

        // ---- native side ----------------------------------------------------

        public static object Update(Dictionary<string, object> a)
        {
            var m = J.Sub(a, "menu");
            var h = J.Sub(a, "hint");
            lock (Lock) { menu = m; hint = h; }
            if ((J.Bool(m, "enabled") || J.Bool(h, "visible")) && host == null && error == null)
            {
                // The bridge can start before Unity sends its first frame.
                if (!Pump.HasFrame) return J.Obj("installed", false, "waitingForFrame", true);
                try { Pump.Run(Install); }
                catch (Exception e) { error = e.GetBaseException().Message; }
            }
            return J.Obj("installed", host != null, "error", error);
        }

        public static object Poll()
        {
            lock (Lock)
            {
                var list = new List<object>(Actions);
                Actions.Clear();
                // A failure after a good update reaches the runtime here: it only sends updates on changes.
                return error == null ? J.Obj("actions", list) : J.Obj("actions", list, "error", error);
            }
        }

        static object Install()
        {
            G.Init();   // a game without IMGUI is reported on the first update
            var goType = Unity.GameObject;
            if (goType == null) throw new InvalidOperationException("UnityEngine.GameObject not found");
            var go = Activator.CreateInstance(goType, "LoatheMenu");
            Unity.CallStatic(Unity.UObject, "DontDestroyOnLoad", go);
            Unity.Call(go, "AddComponent", typeof(LoatheOverlayBehaviour));
            host = go;
            return null;
        }

        static void Act(params object[] kv)
        {
            lock (Lock) Actions.Add(J.Obj(kv));
        }

        // ---- drawing (main thread, inside OnGUI) ------------------------------

        static class G
        {
            public static bool Ok;
            public static Type Rect, Opt, OptArr, WinFn;
            public static object NoOpts;
            public static MethodInfo Window, Label, Toggle, Button, Slider, Toolbar, BeginH, EndH, Space, DragWindow, FlexSpace;
            public static MethodInfo RectLabel, RectBox, Texture;
            public static object White;
            public static PropertyInfo Color;
            public static Type ColorType;
            public static PropertyInfo Enabled, ContentColor;
            public static Delegate WindowFn;
            public static MethodInfo BeginV, EndV, BeginScroll, EndScroll, TextField, Height, Width, LastRect, SetName, FocusedName, Contains;
            public static PropertyInfo Current, EventType, KeyCode, Mouse, KeyboardControl, ScreenHeight, Skin;
            public static Type Vector2;

            public static void Init()
            {
                if (Ok) return;
                var gui = Unity.T("UnityEngine.GUI");
                var gl = Unity.T("UnityEngine.GUILayout");
                Rect = Unity.T("UnityEngine.Rect");
                Opt = Unity.T("UnityEngine.GUILayoutOption");
                if (gui == null || gl == null || Rect == null || Opt == null) throw new InvalidOperationException("Unity IMGUI is not available in this game");
                OptArr = Opt.MakeArrayType();
                NoOpts = Array.CreateInstance(Opt, 0);
                WinFn = gui.GetNestedType("WindowFunction");
                var s = typeof(string);
                Window = gl.GetMethod("Window", new[] { typeof(int), Rect, WinFn, s, OptArr });
                Label = gl.GetMethod("Label", new[] { s, OptArr });
                Toggle = gl.GetMethod("Toggle", new[] { typeof(bool), s, OptArr });
                Button = gl.GetMethod("Button", new[] { s, OptArr });
                Slider = gl.GetMethod("HorizontalSlider", new[] { typeof(float), typeof(float), typeof(float), OptArr });
                Toolbar = gl.GetMethod("Toolbar", new[] { typeof(int), typeof(string[]), OptArr });
                BeginH = gl.GetMethod("BeginHorizontal", new[] { OptArr });
                EndH = gl.GetMethod("EndHorizontal", Type.EmptyTypes);
                Space = gl.GetMethod("Space", new[] { typeof(float) });
                FlexSpace = gl.GetMethod("FlexibleSpace", Type.EmptyTypes);
                DragWindow = gui.GetMethod("DragWindow", Type.EmptyTypes);
                RectLabel = gui.GetMethod("Label", new[] { Rect, s });
                RectBox = gui.GetMethod("Box", new[] { Rect, s });
                var texture = Unity.T("UnityEngine.Texture");
                var white = Unity.T("UnityEngine.Texture2D")?.GetProperty("whiteTexture");
                if (texture != null) Texture = gui.GetMethod("DrawTexture", new[] { Rect, texture });
                White = white != null ? white.GetValue(null, null) : null;
                Color = gui.GetProperty("color");
                ColorType = Unity.T("UnityEngine.Color");
                Enabled = gui.GetProperty("enabled");
                ContentColor = gui.GetProperty("contentColor");
                WindowFn = Delegate.CreateDelegate(WinFn, typeof(Overlay).GetMethod("DrawWindow", BindingFlags.Static | BindingFlags.Public));
                if (Window == null || Label == null || Toggle == null || Button == null || Slider == null) throw new InvalidOperationException("Unity IMGUI is missing expected calls");
                BeginV = gl.GetMethod("BeginVertical", new[] { OptArr });
                EndV = gl.GetMethod("EndVertical", Type.EmptyTypes);
                Vector2 = Unity.T("UnityEngine.Vector2");
                if (Vector2 != null) BeginScroll = gl.GetMethod("BeginScrollView", new[] { Vector2, OptArr });
                EndScroll = gl.GetMethod("EndScrollView", Type.EmptyTypes);
                TextField = gl.GetMethod("TextField", new[] { s, typeof(int), OptArr }) ?? gl.GetMethod("TextField", new[] { s, OptArr });
                Height = gl.GetMethod("Height", new[] { typeof(float) });
                Width = gl.GetMethod("Width", new[] { typeof(float) });
                var util = Unity.T("UnityEngine.GUILayoutUtility");
                LastRect = util != null ? util.GetMethod("GetLastRect", Type.EmptyTypes) : null;
                if (Vector2 != null) Contains = Rect.GetMethod("Contains", new[] { Vector2 });
                Skin = gui.GetProperty("skin");
                SetName = gui.GetMethod("SetNextControlName", new[] { s });
                FocusedName = gui.GetMethod("GetNameOfFocusedControl", Type.EmptyTypes);
                var keys = Unity.T("UnityEngine.GUIUtility");
                KeyboardControl = keys != null ? keys.GetProperty("keyboardControl") : null;
                var screen = Unity.T("UnityEngine.Screen");
                ScreenHeight = screen != null ? screen.GetProperty("height") : null;
                var ev = Unity.T("UnityEngine.Event");
                if (ev != null)
                {
                    Current = ev.GetProperty("current");
                    EventType = ev.GetProperty("type");
                    KeyCode = ev.GetProperty("keyCode");
                    Mouse = ev.GetProperty("mousePosition");
                }
                Ok = true;
            }
        }

        public static void Draw()
        {
            Dictionary<string, object> m, h;
            lock (Lock) { m = menu; h = hint; }
            try
            {
                if (h != null && J.Bool(h, "visible")) { G.Init(); DrawHint(h); }
            }
            catch (Exception e)
            {
                lock (Lock) { error = (e.InnerException ?? e).Message; hint = null; }
            }
            try
            {
                if (m != null && J.Bool(m, "enabled") && J.Bool(m, "visible")) G.Init();
                if (G.Ok && (EventName() == "Layout" || G.Current == null))
                {
                    if (!ReferenceEquals(m, drawing)) Broken.Clear();
                    drawing = m;
                    foreach (var change in Later) change();
                    Later.Clear();
                }
                if (drawing == null || !J.Bool(drawing, "enabled") || !J.Bool(drawing, "visible"))
                {
                    StopTyping();
                    return;
                }
                // The game may lock the mouse again every frame. The runtime gives it back on close,
                // so this follows the newest menu, not the one still being drawn.
                if (m != null && J.Bool(m, "visible")) GameCursor.Set(true);
                float width = (float)Math.Max(260, Math.Min(640, J.Num(drawing, "width", 380)));
                if (rect == null) rect = Activator.CreateInstance(G.Rect, 40f, 40f, width, 10f);
                else
                {
                    // Keep the Menu Builder's width after a drag or an update. Rect is a boxed struct, so this edits our copy.
                    var wp = G.Rect.GetProperty("width");
                    if (wp != null && Math.Abs((float)wp.GetValue(rect, null) - width) > 0.5f) wp.SetValue(rect, width, null);
                    // A window grows to fit its rows but never shrinks by itself.
                    var hp = G.Rect.GetProperty("height");
                    if (hp != null && EventName() == "Layout") hp.SetValue(rect, 10f, null);
                }
                rect = G.Window.Invoke(null, new object[] { 0x10AE, rect, G.WindowFn, Safe(J.Str(drawing, "title", "Menu")), G.NoOpts });
            }
            catch (Exception e)
            {
                if (IsExit(e)) throw;
                Fail(e);
            }
        }

        static void Fail(Exception e)
        {
            lock (Lock) { error = "Unity could not draw the menu: " + e.GetBaseException().Message; menu = null; }
        }

        // Unity ends a frame early by throwing this. It is not a failure.
        static bool IsExit(Exception e) { return e.GetBaseException().GetType().Name == "ExitGUIException"; }

        static void StopTyping()
        {
            if (State.Typing(false, 0) != false) return;
            if (G.KeyboardControl != null) G.KeyboardControl.SetValue(null, 0, null);
            Act("op", "typing", "on", false);
        }

        static object Ev() { return G.Current != null ? G.Current.GetValue(null, null) : null; }

        static string EventName()
        {
            var e = Ev();
            string name = e != null && G.EventType != null ? G.EventType.GetValue(e, null).ToString() : "";
            // Unity keeps old lowercase names beside the new ones, and .NET may give either.
            return name.Length > 0 ? char.ToUpperInvariant(name[0]) + name.Substring(1) : name;
        }

        static string Focus()
        {
            return G.FocusedName != null ? (string)G.FocusedName.Invoke(null, null) ?? "" : "";
        }

        // Names and values come from the game and the player, so their tags must not count as rich text.
        static string Safe(string text) { return text.Replace("<", "<\u200B"); }

        // "Ctrl+F8 opens the web dashboard - Ready" in the top left, with a colored dot for the state.
        static void DrawHint(Dictionary<string, object> h)
        {
            if (G.RectLabel == null) return;
            string text = J.Str(h, "text"), tip = J.Str(h, "tip");
            string line = Safe(text + (tip.Length > 0 ? "   (" + tip + ")" : ""));
            float w = 30f + line.Length * 7.2f;
            if (G.RectBox != null) Call(G.RectBox, Activator.CreateInstance(G.Rect, 8f, 8f, w, 26f), "");
            object old = G.Color != null ? G.Color.GetValue(null, null) : null;
            if (G.Color != null && G.ColorType != null)
            {
                var c = Hex(J.Str(h, "color", "#3FB950"));
                G.Color.SetValue(null, Activator.CreateInstance(G.ColorType, c[0], c[1], c[2], 1f), null);
            }
            Call(G.RectLabel, Activator.CreateInstance(G.Rect, 16f, 11f, 20f, 22f), "\u25CF");
            if (old != null) G.Color.SetValue(null, old, null);
            Call(G.RectLabel, Activator.CreateInstance(G.Rect, 32f, 11f, w, 22f), line);
        }

        // Unity's own window lets the game show through, which makes small text hard to read.
        static void Backdrop()
        {
            if (EventName() != "Repaint" || G.Texture == null || G.White == null || G.Color == null || G.ColorType == null) return;
            float width = (float)G.Rect.GetProperty("width").GetValue(rect, null), height = (float)G.Rect.GetProperty("height").GetValue(rect, null);
            object old = G.Color.GetValue(null, null);
            G.Color.SetValue(null, Color(look.Back ?? new[] { 0.08f, 0.09f, 0.11f, 0.94f }), null);
            Call(G.Texture, Activator.CreateInstance(G.Rect, 2f, 18f, width - 4f, height - 20f), G.White);
            G.Color.SetValue(null, old, null);
        }

        static float[] Hex(string s)
        {
            try
            {
                int v = Convert.ToInt32(s.TrimStart('#'), 16);
                return new[] { ((v >> 16) & 255) / 255f, ((v >> 8) & 255) / 255f, (v & 255) / 255f };
            }
            catch { return new[] { 0.25f, 0.73f, 0.31f }; }
        }

        static object Color(float[] c) { return Activator.CreateInstance(G.ColorType, c[0], c[1], c[2], c[3]); }

        // Text color and size, on the game's own skin. The result puts back what was there.
        static Action Dress()
        {
            var back = new List<Action>();
            try
            {
                if (look.Text != null && G.ContentColor != null && G.ColorType != null)
                {
                    var was = G.ContentColor.GetValue(null, null);
                    G.ContentColor.SetValue(null, Color(look.Text), null);
                    back.Add(() => G.ContentColor.SetValue(null, was, null));
                }
                var skin = look.Size > 0 && G.Skin != null ? G.Skin.GetValue(null, null) : null;
                foreach (var name in new[] { "label", "button", "toggle", "textField" })
                {
                    var style = Unity.Get(skin, name);
                    var size = style != null ? style.GetType().GetProperty("fontSize") : null;
                    if (size == null) continue;
                    var had = size.GetValue(style, null);
                    size.SetValue(style, look.Size, null);
                    back.Add(() => size.SetValue(style, had, null));
                }
            }
            catch { }
            return () => { foreach (var undo in back) undo(); };
        }

        static void Call(MethodInfo mi, params object[] args) { mi.Invoke(null, args); }
        static T Call<T>(MethodInfo mi, params object[] args) { return (T)mi.Invoke(null, args); }

        public static void DrawWindow(int id)
        {
            look = MenuLook.Of(drawing);
            var undress = Dress();
            try { Window(); }
            catch (Exception e)
            {
                if (IsExit(e)) throw;
                Fail(e);
            }
            finally { undress(); }
        }

        static void Window()
        {
            var m = drawing;
            if (m == null) return;
            Backdrop();
            var tabs = MenuRows.List(m, "tabs");
            if (tabs.Count == 0)
            {
                Label("Nothing here yet. Build the menu in the dashboard.");
                Call(G.DragWindow);
                return;
            }
            int at = Math.Max(0, Math.Min(State.Tab, tabs.Count - 1));
            if (tabs.Count > 1) Pick(tabs.ConvertAll(t => Safe(J.Str(t as Dictionary<string, object>, "name", "Tab"))), at, i => State.Tab = i);
            var page = MenuRows.Arrange(MenuRows.List(tabs[at] as Dictionary<string, object>, "items"), at, State);
            if (page.Subtabs.Count > 0)
            {
                int open = Math.Max(0, page.Subtabs.FindIndex(t => J.Str(t, "key") == page.Open));
                Pick(page.Subtabs.ConvertAll(t => Safe(J.Str(t, "text"))), open, i => State.Subtabs[at] = J.Str(page.Subtabs[i], "key"));
            }
            Gap(6f);

            bool scrolls = G.BeginScroll != null && G.EndScroll != null && G.Height != null;
            if (scrolls)
            {
                float screen = G.ScreenHeight != null ? Convert.ToSingle(G.ScreenHeight.GetValue(null, null)) : 720f;
                float max = Math.Max(200f, screen - 220f);
                if (scroll == null) scroll = Activator.CreateInstance(G.Vector2);
                // Sized to the rows until they would not fit the screen.
                var height = Option(G.Height, contentHeight > 0 ? Math.Min(max, contentHeight + 8f) : max);
                scroll = G.BeginScroll.Invoke(null, new[] { scroll, height });
            }
            bool column = Begin(G.BeginV);
            var hover = "";
            foreach (var row in page.Rows)
            {
                if (Broken.ContainsKey(row.Key)) { Label("This row could not be drawn."); continue; }
                int before = depth;
                bool boxed = false;
                try
                {
                    boxed = Begin(G.BeginV);
                    Item(row);
                }
                catch (Exception e)
                {
                    if (IsExit(e)) throw;
                    var key = row.Key;
                    Later.Add(() => Broken[key] = true);
                }
                finally
                {
                    while (depth > before + (boxed ? 1 : 0)) End(G.EndH);
                    if (boxed) End(G.EndV);
                    if (G.Enabled != null) G.Enabled.SetValue(null, true, null);
                }
                if (boxed && J.Str(row.Map, "tip").Length > 0 && Hovered()) hover = J.Str(row.Map, "tip");
            }
            // The last row's bottom edge. The column itself stretches to fill the scroll area.
            if (column && EventName() == "Repaint" && G.LastRect != null)
            {
                var bottom = G.Rect.GetProperty("yMax");
                if (bottom != null) contentHeight = (float)bottom.GetValue(G.LastRect.Invoke(null, null), null);
            }
            if (column) End(G.EndV);
            if (scrolls) Call(G.EndScroll);
            if (EventName() == "Repaint" && hover != tip) { var next = hover; Later.Add(() => tip = next); }
            if (tip.Length > 0) Small(tip);
            string credit = J.Str(m, "credit");
            if (credit.Length > 0)
            {
                Gap(6f);
                Small(credit);
            }
            // Here rather than in Draw: Unity runs this after OnGUI, and only now are the fields' names known.
            if (EventName() != "Layout")
            {
                bool typing = G.FocusedName != null ? Focus().StartsWith("seer:", StringComparison.Ordinal)
                    : G.KeyboardControl != null && fieldFocused && (int)G.KeyboardControl.GetValue(null, null) != 0;
                var beat = State.Typing(typing, Environment.TickCount);
                if (beat.HasValue) Act("op", "typing", "on", beat.Value);
            }
            Call(G.DragWindow);
        }

        static void Label(string text) { Call(G.Label, text, G.NoOpts); }
        // Section titles take the accent color.
        static bool Accented(Func<bool> draw)
        {
            if (look.Accent == null || G.ContentColor == null || G.ColorType == null) return draw();
            var was = G.ContentColor.GetValue(null, null);
            G.ContentColor.SetValue(null, Color(look.Accent), null);
            try { return draw(); }
            finally { G.ContentColor.SetValue(null, was, null); }
        }
        static void Small(string text) { Label("<size=" + (look.Size > 0 ? (int)(look.Size * 0.85f + 0.5f) : 11) + "><color=" + (look.DimHex ?? "#d0d7de") + ">" + Safe(text) + "</color></size>"); }
        static bool Button(string text) { return Call<bool>(G.Button, text, G.NoOpts); }
        static void Gap(float size) { if (G.Space != null) Call(G.Space, size); }

        static object Option(MethodInfo make, float size)
        {
            var options = Array.CreateInstance(G.Opt, 1);
            options.SetValue(make.Invoke(null, new object[] { size }), 0);
            return options;
        }

        static bool Begin(MethodInfo begin)
        {
            var end = begin == G.BeginH ? G.EndH : G.EndV;
            if (begin == null || end == null) return false;
            Call(begin, G.NoOpts);
            depth++;
            return true;
        }

        static void End(MethodInfo end)
        {
            depth--;
            Call(end);
        }

        static bool Hovered()
        {
            if (G.LastRect == null || G.Contains == null || G.Mouse == null || EventName() != "Repaint") return false;
            return (bool)G.Contains.Invoke(G.LastRect.Invoke(null, null), new[] { G.Mouse.GetValue(Ev(), null) });
        }

        // Tabs and subtabs. Without a toolbar, a row of buttons does the job.
        static void Pick(List<string> names, int current, Action<int> choose)
        {
            int now = current;
            if (G.Toolbar != null) now = Call<int>(G.Toolbar, current, names.ToArray(), G.NoOpts);
            else
            {
                bool line = Begin(G.BeginH);
                for (int i = 0; i < names.Count; i++)
                    if (Button(i == current ? "\u25CF " + names[i] : names[i])) now = i;
                if (line) End(G.EndH);
            }
            if (now != current) Later.Add(() => choose(now));
        }

        static void Item(MenuRow row)
        {
            var it = row.Map;
            string type = J.Str(it, "type"), text = Safe(J.Str(it, "text")), key = row.Key;
            switch (type)
            {
                case "header": Gap(4f); Accented(() => { Label("<b>" + text + "</b>"); return false; }); return;
                case "text": Label(text); return;
                case "separator": Gap(8f); return;
                case "section":
                    bool folded = State.Folded(it);
                    Gap(4f);
                    if (Accented(() => Button((folded ? "\u25BA " : "\u25BC ") + text)))
                        Later.Add(() => State.Folds[J.Str(it, "key")] = !folded);
                    return;
                case "reset":
                    bool armed = State.IsArmed(key, Environment.TickCount);
                    if (Button(armed ? "Click again to reset" : text.Length > 0 ? text : "Reset")
                        && State.ResetClick(key, Environment.TickCount))
                    {
                        Sliders.Clear();
                        Act("op", "reset");
                    }
                    return;
                case "feature": break;
                default: return;
            }

            string id = J.Str(it, "id"), label = Safe(MenuRows.Label(it)), help = J.Str(it, "help");
            if (!J.Bool(it, "available", true))
            {
                if (G.Enabled != null) G.Enabled.SetValue(null, false, null);
                Label(label);
                Small(J.Str(it, "reason", "Not available."));
                return;
            }
            if (J.Bool(it, "button"))
            {
                if (Button(label)) Act("op", "trigger", "id", id);
            }
            else if (J.Bool(it, "bare")) Label(label);  // a script's slider: only its value
            else
            {
                bool on = true.Equals(State.Shown(key + ":on", J.Bool(it, "enabled"), Environment.TickCount));
                bool now = Call<bool>(G.Toggle, on, label, G.NoOpts);
                if (now != on)
                {
                    State.Hold(key + ":on", now, J.Bool(it, "enabled"), Environment.TickCount);
                    Act("op", "enabled", "id", id, "on", now);
                }
            }

            object actual = MenuRows.Number(MenuRows.Get(it, "value"));
            object value = State.Shown(key + ":value", actual, Environment.TickCount);
            Action<object> send = v =>
            {
                if (MenuRows.Format(v) == MenuRows.Format(value)) return;
                State.Hold(key + ":value", v, actual, Environment.TickCount);
                value = v;
                Act("op", "value", "id", id, "value", v);
            };
            switch (J.Str(it, "control"))
            {
                case "slider": Slider(it, key, value, send); break;
                case "stepper": Stepper(it, value, send); break;
                case "number":
                    if (G.TextField != null) NumberBox(key + ":value", "seer:" + key, value, send);
                    else Stepper(it, value, send);
                    break;
                case "dropdown": Dropdown(it, key, value, send); break;
            }

            var inputs = MenuRows.List(it, "inputs");
            for (int i = 0; i < inputs.Count; i++) Input((Dictionary<string, object>)inputs[i], id, key, i);
            if (help.Length > 0) Small(help);
        }

        static void Slider(Dictionary<string, object> it, string key, object value, Action<object> send)
        {
            // Shows the local position while dragging and sends it on release, so a drag
            // does not write mod_features.json every frame.
            float min = (float)J.Dbl(it, "min"), max = (float)J.Dbl(it, "max", 100), dragged;
            float v = 0;
            try { v = Convert.ToSingle(value, CultureInfo.InvariantCulture); } catch { }
            float shown = Sliders.TryGetValue(key, out dragged) ? dragged : v;
            // The slider clamps what it is given, which would look like a drag.
            shown = Math.Max(min, Math.Min(max, shown));
            bool line = Begin(G.BeginH);
            float nv = Call<float>(G.Slider, shown, min, max, G.NoOpts);
            Label(MenuRows.Format(Sliders.ContainsKey(key) ? MenuRows.Snap(it, dragged) : value));
            if (line) End(G.EndH);
            if (Math.Abs(nv - shown) > 1e-6f) Sliders[key] = nv;
            if (!Unity.MouseHeld() && Sliders.TryGetValue(key, out dragged))
            {
                Sliders.Remove(key);
                send(MenuRows.Snap(it, dragged));
            }
        }

        static void Stepper(Dictionary<string, object> it, object value, Action<object> send)
        {
            bool line = Begin(G.BeginH);
            if (Button("-")) send(MenuRows.StepBy(it, value, -1));
            Label(MenuRows.Format(value));
            if (Button("+")) send(MenuRows.StepBy(it, value, 1));
            if (line) End(G.EndH);
        }

        // Sent with Enter, the Set button or by moving to another field, so half a number is never applied.
        static void NumberBox(string draft, string name, object value, Action<object> send)
        {
            bool line = Begin(G.BeginH);
            var e = Ev();
            bool enter = false;
            if (e != null && G.KeyCode != null && EventName() == "KeyDown" && Focus() == name)
            {
                var code = G.KeyCode.GetValue(e, null);
                enter = code != null && (code.ToString() == "Return" || code.ToString() == "KeypadEnter");
            }
            Field(draft, name, MenuRows.Format(value), 32);
            bool set = Button("Set");
            if (line) End(G.EndH);
            bool left = G.FocusedName != null && EventName() == "Repaint" && Focus() != name;
            string typed;
            if ((enter || set || left) && State.Drafts.TryGetValue(draft, out typed))
            {
                State.Drafts.Remove(draft);
                var v = MenuRows.ParseNumber(typed);
                if (v != null) send(v);
            }
        }

        // Returns true when the player changed the text.
        static bool Field(string draft, string name, string current, int limit)
        {
            string shown;
            if (!State.Drafts.TryGetValue(draft, out shown)) shown = current;
            if (G.SetName != null) Call(G.SetName, name);
            var args = G.TextField.GetParameters().Length == 3 ? new object[] { shown, limit, G.NoOpts } : new object[] { shown, G.NoOpts };
            // The text field style renders tags too unless told not to.
            object style = G.Skin != null ? Unity.Get(G.Skin.GetValue(null, null), "textField") : null;
            var rich = style != null ? style.GetType().GetProperty("richText") : null;
            object was = rich != null ? rich.GetValue(style, null) : null;
            if (rich != null) rich.SetValue(style, false, null);
            string now = (string)G.TextField.Invoke(null, args);
            if (rich != null) rich.SetValue(style, was, null);
            fieldFocused = true;
            if (now == shown) return false;
            State.Drafts[draft] = now;
            return true;
        }

        // IMGUI has no dropdown, so the list opens under the row.
        static void Dropdown(Dictionary<string, object> owner, string key, object value, Action<object> send)
        {
            bool open = State.Open == key;
            if (Button(Safe(MenuRows.ChoiceName(owner, value)) + " \u25BC"))
                Later.Add(() => State.Open = open ? "" : key);
            if (!open) return;
            foreach (var o in MenuRows.List(owner, "choices"))
            {
                var choice = (Dictionary<string, object>)o;
                if (!Button(Safe(J.Str(choice, "name")))) continue;
                send(MenuRows.Number(MenuRows.Get(choice, "value")));
                Later.Add(() => State.Open = "");
            }
        }

        static void Input(Dictionary<string, object> input, string id, string row, int index)
        {
            string kind = J.Str(input, "kind"), key = row + ":in" + index.ToString(CultureInfo.InvariantCulture);
            object actual = MenuRows.Number(MenuRows.Get(input, "value"));
            object value = State.Shown(key, actual, Environment.TickCount);
            Action<object> put = v =>
            {
                if (MenuRows.Format(v) == MenuRows.Format(value)) return;
                State.Hold(key, v, actual, Environment.TickCount);
                value = v;
                Act("op", "input", "id", id, "index", (long)index, "value", v);
            };
            string name = Safe(J.Str(input, "name"));
            if (kind == "bool")
            {
                bool on = true.Equals(value);
                bool now = Call<bool>(G.Toggle, on, name, G.NoOpts);
                if (now != on) put(now);
                return;
            }
            Label(name);
            if (kind == "enum") Dropdown(input, key, value, put);
            else if (G.TextField == null) Label(Safe(MenuRows.Format(value)));
            else
            {
                string control = "seer:" + key;
                // A button click does not take focus from a field, so inputs are saved as they are typed.
                if (Field(key, control, MenuRows.Format(value), kind == "string" ? MenuRows.TextLimit : 32))
                {
                    var typed = State.Drafts[key];
                    object v = kind == "number" ? MenuRows.ParseNumber(typed) : typed;
                    if (v != null) put(v);
                }
                else if (G.FocusedName != null && EventName() == "Repaint" && Focus() != control) State.Drafts.Remove(key);
            }
        }
    }
}
