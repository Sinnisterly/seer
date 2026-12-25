// What the Unity and Godot menus share: which rows show, how values read, and what a
// player has folded, opened or typed. No engine types, so it runs in the tests.
using System;
using System.Collections.Generic;
using System.Globalization;
using Map = System.Collections.Generic.Dictionary<string, object>;

namespace Loathe.Bridge
{
    internal sealed class MenuRow
    {
        public Map Map;
        public string Key;   // the same across updates, so drafts and open lists stay with their row
    }

    internal sealed class MenuPage
    {
        public readonly List<Map> Subtabs = new List<Map>();
        public string Open = "";
        public readonly List<MenuRow> Rows = new List<MenuRow>();
    }

    internal sealed class MenuState
    {
        class Held
        {
            public object Sent;
            public readonly List<string> Stale = new List<string>();
            public int At;
        }

        public int Tab;
        public string Open = "", Armed = "";
        int armedAt, beat;
        bool typing;
        public readonly Dictionary<int, string> Subtabs = new Dictionary<int, string>();
        public readonly Dictionary<string, bool> Folds = new Dictionary<string, bool>();
        public readonly Dictionary<string, string> Drafts = new Dictionary<string, string>();
        readonly Dictionary<string, Held> held = new Dictionary<string, Held>();

        public bool Busy { get { return held.Count > 0 || Armed.Length > 0; } }

        public bool Folded(Map section)
        {
            bool folded;
            return Folds.TryGetValue(J.Str(section, "key"), out folded) ? folded : J.Bool(section, "folded");
        }

        // A value just sent shows until the game's answer arrives, so the control does not jump back.
        public void Hold(string key, object sent, object actual, int now)
        {
            Held h;
            if (!held.TryGetValue(key, out h)) held[key] = h = new Held();
            h.Stale.Add(MenuRows.Format(h.Sent ?? actual));
            h.Sent = sent;
            h.At = now;
        }

        public object Shown(string key, object actual, int now)
        {
            Held h;
            if (!held.TryGetValue(key, out h)) return actual;
            string value = MenuRows.Format(actual);
            if (value != MenuRows.Format(h.Sent) && h.Stale.Contains(value) && unchecked(now - h.At) < 1500) return h.Sent;
            held.Remove(key);
            return actual;
        }

        public bool Expired(int now)
        {
            if (Armed.Length > 0 && unchecked(now - armedAt) >= 3000) return true;
            foreach (var h in held.Values) if (unchecked(now - h.At) >= 1500) return true;
            return false;
        }

        public bool IsArmed(string key, int now)
        {
            if (Armed.Length > 0 && unchecked(now - armedAt) >= 3000) Armed = "";
            return Armed == key;
        }

        // True on the second click within 3 seconds.
        public bool ResetClick(string key, int now)
        {
            if (IsArmed(key, now))
            {
                Armed = "";
                held.Clear();
                Drafts.Clear();
                return true;
            }
            Armed = key;
            armedAt = now;
            return false;
        }

        // What to tell the runtime about typing: true repeats while a field has focus, false once after.
        public bool? Typing(bool focused, int now)
        {
            if (!focused)
            {
                if (!typing) return null;
                typing = false;
                return false;
            }
            if (typing && unchecked(now - beat) < 400) return null;
            typing = true;
            beat = now;
            return true;
        }
    }

    // The parts of a menu's look that Unity's and Godot's own controls can take on.
    internal sealed class MenuLook
    {
        public float[] Back, Text, Dim, Accent;  // red, green, blue, alpha
        public string AccentHex, DimHex;
        public int Size;                         // 0 keeps the game's

        public static MenuLook Of(Dictionary<string, object> menu)
        {
            var look = J.Sub(menu, "look");
            var colors = J.Sub(look, "colors");
            var back = J.Sub(look, "background");
            var made = new MenuLook
            {
                Back = Rgba(J.Str(back, "color"), J.Num(back, "opacity", 100) / 100f),
                Text = Rgba(J.Str(colors, "text"), 1f),
                Dim = Rgba(J.Str(colors, "dim"), 1f),
                Accent = Rgba(J.Str(menu, "accent"), 1f),
                Size = (int)J.Num(J.Sub(look, "font"), "size"),
            };
            if (made.Accent != null) made.AccentHex = J.Str(menu, "accent");
            if (made.Dim != null) made.DimHex = J.Str(colors, "dim");
            return made;
        }

        // "#RRGGBB", or null for anything else.
        static float[] Rgba(string s, float alpha)
        {
            int v;
            if (s == null || s.Length != 7 || s[0] != '#' || !int.TryParse(s.Substring(1), System.Globalization.NumberStyles.HexNumber, System.Globalization.CultureInfo.InvariantCulture, out v)) return null;
            return new[] { ((v >> 16) & 255) / 255f, ((v >> 8) & 255) / 255f, (v & 255) / 255f, alpha };
        }
    }

    internal static class MenuRows
    {
        public const int TextLimit = 256;
        static readonly CultureInfo Plain = CultureInfo.InvariantCulture;

        public static List<object> List(Map d, string key)
        {
            object v;
            return d != null && d.TryGetValue(key, out v) && v is List<object> ? (List<object>)v : new List<object>();
        }

        public static object Get(Map d, string key)
        {
            object v;
            return d != null && d.TryGetValue(key, out v) ? v : null;
        }

        // The rows showing on a tab: the open subtab's page, without what is inside folded sections.
        public static MenuPage Arrange(List<object> items, int tab, MenuState state)
        {
            var page = new MenuPage();
            foreach (var o in items)
            {
                var m = o as Map;
                if (m != null && J.Str(m, "type") == "subtab") page.Subtabs.Add(m);
            }
            if (page.Subtabs.Count > 0)
            {
                string open;
                state.Subtabs.TryGetValue(tab, out open);
                page.Open = J.Str(page.Subtabs[0], "key");
                foreach (var s in page.Subtabs) if (J.Str(s, "key") == open) page.Open = open;
            }
            var seen = new Dictionary<string, int>();
            bool here = true, folded = false;
            foreach (var o in items)
            {
                var m = o as Map;
                if (m == null) continue;
                string type = J.Str(m, "type"), name = J.Str(m, "id", J.Str(m, "key", type));
                int nth;
                seen.TryGetValue(name, out nth);
                seen[name] = nth + 1;
                if (type == "subtab")
                {
                    here = J.Str(m, "key") == page.Open;
                    folded = false;
                    continue;
                }
                if (!here || (folded && type != "section")) continue;
                if (type == "section") folded = state.Folded(m);
                page.Rows.Add(new MenuRow { Map = m, Key = name + "#" + nth.ToString(Plain) });
            }
            return page;
        }

        public static string Label(Map row)
        {
            string hotkey = J.Str(row, "hotkey");
            return J.Str(row, "text") + (hotkey.Length > 0 ? "  [" + hotkey + "]" : "");
        }

        static bool TryDecimal(object v, out decimal d)
        {
            d = 0;
            if (!(v is long || v is ulong || v is int || v is double || v is float)) return false;
            try { d = Convert.ToDecimal(v, Plain); return true; }
            catch (OverflowException) { return false; }
        }

        // Whole numbers go back as whole numbers, and 64-bit ones never pass through a float.
        static object Whole(decimal d)
        {
            if (d != decimal.Truncate(d)) return (double)d;
            if (d >= long.MinValue && d <= long.MaxValue) return (long)d;
            if (d >= 0 && d <= ulong.MaxValue) return (ulong)d;
            return (double)d;
        }

        public static object Number(object v)
        {
            decimal d;
            return TryDecimal(v, out d) ? Whole(d) : v;
        }

        public static string Format(object v)
        {
            if (v is bool) return (bool)v ? "true" : "false";
            decimal d;
            if (TryDecimal(v, out d)) return d.ToString("0.######", Plain);
            return Convert.ToString(v, Plain) ?? "";
        }

        public static object ParseNumber(string text)
        {
            text = (text ?? "").Trim();
            long l;
            if (long.TryParse(text, NumberStyles.AllowLeadingSign, Plain, out l)) return l;
            ulong u;
            if (ulong.TryParse(text, NumberStyles.None, Plain, out u)) return u;
            double d;
            if (!double.TryParse(text, NumberStyles.Float, Plain, out d) || double.IsNaN(d) || double.IsInfinity(d)) return null;
            return Number(d);
        }

        // value plus delta, held inside min and max.
        public static object Step(object value, object delta, object min, object max)
        {
            decimal v, step, low, high;
            if (!TryDecimal(value, out v)) return value;
            if (!TryDecimal(delta, out step)) step = 1;
            v += step;
            if (TryDecimal(min, out low) && v < low) v = low;
            if (TryDecimal(max, out high) && v > high) v = high;
            return Whole(v);
        }

        public static object StepBy(Map row, object value, int direction)
        {
            double step = J.Dbl(row, "step", 1);
            if (step <= 0) step = 1;
            return Step(value, step * direction, Get(row, "min"), Get(row, "max"));
        }

        // A slider position as a value: on the row's step, and whole when the row is.
        public static object Snap(Map row, double at)
        {
            double step = J.Dbl(row, "step"), min = J.Dbl(row, "min");
            if (step > 0) at = min + Math.Round((at - min) / step) * step;
            return Number(Math.Round(Math.Max(min, Math.Min(J.Dbl(row, "max", 100), at)), 6));
        }

        // The name of the current choice, or the number when it is not in the list.
        public static string ChoiceName(Map owner, object value)
        {
            string current = Format(value);
            foreach (var o in List(owner, "choices"))
            {
                var c = o as Map;
                if (c != null && Format(Get(c, "value")) == current) return J.Str(c, "name", current);
            }
            return current;
        }
    }
}
