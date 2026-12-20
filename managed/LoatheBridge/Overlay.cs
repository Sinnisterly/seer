// In-game menu drawn with Unity's own IMGUI (OnGUI). Used when the native ImGui
// overlay cannot draw (Vulkan, DX12) in a Unity Mono game. The native side sends
// the menu with menu.update and collects clicks with menu.poll, so this file
// never calls back into native code.
using System;
using System.Collections.Generic;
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
        static readonly Dictionary<string, float> Sliders = new Dictionary<string, float>();
        static object host;
        static string error;
        static int tab;
        static object rect;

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
                catch (Exception e) { error = e.Message; }
            }
            return J.Obj("installed", host != null, "error", error);
        }

        public static object Poll()
        {
            lock (Lock)
            {
                var list = new List<object>(Actions);
                Actions.Clear();
                return J.Obj("actions", list);
            }
        }

        static object Install()
        {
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
            public static MethodInfo RectLabel, RectBox;
            public static PropertyInfo Color;
            public static Type ColorType;
            public static PropertyInfo Enabled, LockState, CursorVisible;
            public static Type LockMode;
            public static Delegate WindowFn;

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
                Color = gui.GetProperty("color");
                ColorType = Unity.T("UnityEngine.Color");
                Enabled = gui.GetProperty("enabled");
                var cursor = Unity.T("UnityEngine.Cursor");
                LockMode = Unity.T("UnityEngine.CursorLockMode");
                LockState = cursor != null ? cursor.GetProperty("lockState") : null;
                CursorVisible = cursor != null ? cursor.GetProperty("visible") : null;
                WindowFn = Delegate.CreateDelegate(WinFn, typeof(Overlay).GetMethod("DrawWindow", BindingFlags.Static | BindingFlags.Public));
                if (Window == null || Label == null || Toggle == null || Button == null || Slider == null) throw new InvalidOperationException("Unity IMGUI is missing expected calls");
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
            if (m == null || !J.Bool(m, "enabled") || !J.Bool(m, "visible")) return;
            try
            {
                G.Init();
                // Free the mouse while the menu is open. The game may lock it again next frame.
                if (G.LockState != null && G.LockMode != null) G.LockState.SetValue(null, Enum.ToObject(G.LockMode, 0), null);
                if (G.CursorVisible != null) G.CursorVisible.SetValue(null, true, null);
                float width = (float)Math.Max(260, Math.Min(640, J.Num(m, "width", 380)));
                if (rect == null) rect = Activator.CreateInstance(G.Rect, 40f, 40f, width, 10f);
                else
                {
                    // Keep the Menu Builder's width after a drag or an update. Rect is a boxed struct, so this edits our copy.
                    var wp = G.Rect.GetProperty("width");
                    if (wp != null && Math.Abs((float)wp.GetValue(rect, null) - width) > 0.5f) wp.SetValue(rect, width, null);
                }
                rect = G.Window.Invoke(null, new object[] { 0x10AE, rect, G.WindowFn, J.Str(m, "title", "Menu"), G.NoOpts });
            }
            catch (Exception e)
            {
                lock (Lock) { error = (e.InnerException ?? e).Message; menu = null; }
            }
        }

        // "Ctrl+F8 opens the web dashboard - Ready" in the top left, with a colored dot for the state.
        static void DrawHint(Dictionary<string, object> h)
        {
            if (G.RectLabel == null) return;
            string text = J.Str(h, "text"), tip = J.Str(h, "tip");
            string line = text + (tip.Length > 0 ? "   (" + tip + ")" : "");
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

        static float[] Hex(string s)
        {
            try
            {
                int v = Convert.ToInt32(s.TrimStart('#'), 16);
                return new[] { ((v >> 16) & 255) / 255f, ((v >> 8) & 255) / 255f, (v & 255) / 255f };
            }
            catch { return new[] { 0.25f, 0.73f, 0.31f }; }
        }

        static void Call(MethodInfo mi, params object[] args) { mi.Invoke(null, args); }
        static T Call<T>(MethodInfo mi, params object[] args) { return (T)mi.Invoke(null, args); }

        public static void DrawWindow(int id)
        {
            Dictionary<string, object> m;
            lock (Lock) m = menu;
            if (m == null) return;
            var tabs = m.ContainsKey("tabs") ? m["tabs"] as List<object> : null;
            if (tabs == null || tabs.Count == 0)
            {
                Call(G.Label, "Nothing here yet. Build the menu in the dashboard.", G.NoOpts);
                Call(G.DragWindow);
                return;
            }
            if (tabs.Count > 1 && G.Toolbar != null)
            {
                var names = new string[tabs.Count];
                for (int i = 0; i < tabs.Count; i++) names[i] = J.Str(tabs[i] as Dictionary<string, object>, "name", "Tab");
                tab = Call<int>(G.Toolbar, Math.Min(tab, tabs.Count - 1), names, G.NoOpts);
                Call(G.Space, 6f);
            }
            var cur = tabs[Math.Min(tab, tabs.Count - 1)] as Dictionary<string, object>;
            var items = cur != null && cur.ContainsKey("items") ? cur["items"] as List<object> : null;
            if (items != null) foreach (var o in items) Item(o as Dictionary<string, object>);
            string credit = J.Str(m, "credit");
            if (credit.Length > 0)
            {
                Call(G.Space, 6f);
                Call(G.Label, "<size=11><color=#8b949e>" + credit + "</color></size>", G.NoOpts);
            }
            Call(G.DragWindow);
        }

        static void Item(Dictionary<string, object> it)
        {
            if (it == null) return;
            string type = J.Str(it, "type"), text = J.Str(it, "text"), id = J.Str(it, "id");
            switch (type)
            {
                case "header": Call(G.Space, 4f); Call(G.Label, "<b>" + text + "</b>", G.NoOpts); return;
                case "text": Call(G.Label, text, G.NoOpts); return;
                case "separator": Call(G.Space, 8f); return;
            }
            string label = text + (J.Str(it, "hotkey").Length > 0 ? "  [" + J.Str(it, "hotkey") + "]" : "");
            if (!J.Bool(it, "available", true))
            {
                if (G.Enabled != null) G.Enabled.SetValue(null, false, null);
                Call(G.Label, label + " (" + J.Str(it, "reason", "unavailable") + ")", G.NoOpts);
                if (G.Enabled != null) G.Enabled.SetValue(null, true, null);
                return;
            }
            string style = J.Str(it, "style", "toggle");
            if (J.Bool(it, "isAction") || style == "button")
            {
                if (Call<bool>(G.Button, label, G.NoOpts)) Act("op", "trigger", "id", id);
            }
            else
            {
                bool on = J.Bool(it, "enabled");
                bool now = Call<bool>(G.Toggle, on, label, G.NoOpts);
                if (now != on) Act("op", "enabled", "id", id, "on", now);
            }
            if (J.Bool(it, "hasValue") && style != "toggle-only")
            {
                // Shows the local value while dragging. Sends it when the mouse is released, so a drag
                // does not write mod_features.json every frame.
                float v = Number(it, "value", 0), min = Number(it, "min", 0), max = Number(it, "max", 100);
                float shown;
                if (!Sliders.TryGetValue(id, out shown)) shown = v;
                Call(G.BeginH, G.NoOpts);
                float nv = Call<float>(G.Slider, shown, min, max, G.NoOpts);
                Call(G.Label, nv.ToString("0.##"), G.NoOpts);
                Call(G.EndH);
                if (Math.Abs(nv - shown) > 1e-6f) Sliders[id] = nv;
                bool mouseDown = Unity.MouseHeld();
                if (!mouseDown && Sliders.TryGetValue(id, out shown))
                {
                    Sliders.Remove(id);
                    if (Math.Abs(shown - v) > 1e-6f) Act("op", "value", "id", id, "value", (double)shown);
                }
            }
        }

        static float Number(Dictionary<string, object> d, string key, float fallback)
        {
            object v;
            if (!d.TryGetValue(key, out v) || v == null) return fallback;
            try { return Convert.ToSingle(v); } catch { return fallback; }
        }
    }
}
