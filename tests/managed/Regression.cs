using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Text.Json;
using Loathe.Bridge;

// Unity's text forms: components in the player's culture, and a prefix on colors.
namespace UnityEngine
{
    public struct Vector3
    {
        public float x, y, z;
        public Vector3(float x, float y, float z) { this.x = x; this.y = y; this.z = z; }
        public override string ToString() => $"({x}, {y}, {z})";
    }
    public struct Color
    {
        public float r, g, b, a;
        public Color(float r, float g, float b, float a) { this.r = r; this.g = g; this.b = b; this.a = a; }
        public override string ToString() => $"RGBA({r}, {g}, {b}, {a})";
    }
}

// Just enough of Godot's controls for GodotMenu to draw the menu.
namespace Godot
{
    public class StyleBoxFlat { public Color BgColor { get; set; } }
    public class Theme
    {
        public readonly System.Collections.Generic.Dictionary<string, Color> Colors = new();
        public int DefaultFontSize { get; set; }
        public void SetColor(StringName name, StringName type, Color color) => Colors[type + "." + name] = color;
    }
    public static class Input
    {
        public enum MouseModeEnum { Visible, Hidden, Captured }
        public static MouseModeEnum MouseMode { get; set; }
    }
    public class Node
    {
        public readonly System.Collections.Generic.List<object> Children = new();
        public Node Parent;
        public bool Freed, Focused;
        public void AddChild(object node, bool force = false, int mode = 0) { Children.Add(node); ((Node)node).Parent = this; }
        public void RemoveChild(object node) { Children.Remove(node); ((Node)node).Parent = null; }
        public void QueueFree() => Freed = true;
        public bool Visible { get; set; } = true;
        public string TooltipText { get; set; }
        public int MouseFilter { get; set; }
        public int SizeFlagsHorizontal { get; set; }
        public int SizeFlagsVertical { get; set; }
        public Color Modulate { get; set; }
        public Vector2 CustomMinimumSize { get; set; }
        public bool HasFocus(bool ignoreHidden = false) => Focused;
        public void GrabFocus(bool hide = false) => Focused = true;
        public Theme Theme { get; set; }
        public StyleBoxFlat Panel;
        public void AddThemeStyleboxOverride(StringName name, StyleBoxFlat box) => Panel = box;
    }
    public struct Vector2 { public float X, Y; public Vector2(float x, float y) { X = x; Y = y; } }
    public struct Color { public float R, G, A; public Color(float r, float g, float b, float a) { R = r; G = g; A = a; } }
    public class StringName { readonly string s; public StringName(string s) { this.s = s; } public override string ToString() => s; }
    public class VBoxContainer : Node { }
    public class HBoxContainer : Node { }
    public class HSeparator : Node { }
    public class ScrollContainer : Node { public int HorizontalScrollMode { get; set; } }
    public class Label : Node { public string Text { get; set; } public int AutowrapMode { get; set; } }
    public class Button : Label
    {
        public event Action Pressed;
        public bool ButtonPressed { get; set; }
        public void Press() => Pressed();
    }
    public class CheckBox : Button { }
    public class TabBar : Node
    {
        public delegate void TabChangedEventHandler(long tab);
        public event TabChangedEventHandler TabChanged;
        public readonly System.Collections.Generic.List<string> Titles = new();
        int current;
        public int CurrentTab { get => current; set { if (value == current) return; current = value; TabChanged?.Invoke(value); } }
        public void AddTab(string title = "", object icon = null) => Titles.Add(title);
        public void ClearTabs() { Titles.Clear(); current = 0; }
    }
    public class HSlider : Node
    {
        public delegate void ValueChangedEventHandler(double value);
        public delegate void DragEndedEventHandler(bool changed);
        public event ValueChangedEventHandler ValueChanged;
        public event Action DragStarted;
        public event DragEndedEventHandler DragEnded;
        double value;
        public double MinValue { get; set; }
        public double MaxValue { get; set; } = 100;
        public double Step { get; set; }
        public bool Scrollable { get; set; } = true;
        public double Value { get => value; set { if (value == this.value) return; this.value = value; ValueChanged?.Invoke(value); } }
        public void Drag(double to) { DragStarted(); Value = to; }
        public void Release() => DragEnded(true);
    }
    public class LineEdit : Node
    {
        public delegate void TextEventHandler(string text);
        public event TextEventHandler TextChanged;
        public event TextEventHandler TextSubmitted;
        public event Action FocusExited;
        public string Text { get; set; }
        public int CaretColumn { get; set; }
        public int MaxLength { get; set; }
        public void Type(string text) { Focused = true; Text = text; CaretColumn = text.Length; TextChanged(text); }
        public void Enter() => TextSubmitted(Text);
        public void Blur() { Focused = false; FocusExited(); }
    }
}

// Just enough of Unity's IMGUI, found by name the way Overlay.cs finds the real one.
namespace UnityEngine
{
    public class Object
    {
        public static System.Collections.Generic.List<Object> All = new System.Collections.Generic.List<Object>();
        public static Object[] FindObjectsOfType(System.Type type) => All.FindAll(type.IsInstanceOfType).ToArray();
        static int ids;
        readonly int id = ++ids;
        public string name => "Fake " + id;
        public int GetInstanceID() => id;
    }
    public class Transform
    {
        public Vector3 position { get; set; }
        public Vector3 right => new Vector3(1, 0, 0);
        public Vector3 up => new Vector3(0, 1, 0);
        public Vector3 forward => new Vector3(0, 0, 1);
    }
    public class GameObject : Object { public Transform transform { get; } = new Transform(); }
    public class Component : Object
    {
        public GameObject gameObject { get; } = new GameObject();
        public Transform transform => gameObject.transform;
    }
    public struct Rectangle { public float width, height; }
    public class Camera : Component
    {
        public static Camera main;
        public static Camera[] allCameras = new Camera[0];
        public string label;
        public new string name => label;
        public int cullingMask;
        public float depth, fieldOfView = 60, orthographicSize = 5;
        public bool orthographic;
        public object targetTexture;
        public Rectangle rect = new Rectangle { width = 1, height = 1 };
        public bool isActiveAndEnabled = true;
    }
    public class Behaviour : Component { }
    public class MonoBehaviour : Behaviour { }
    public struct Vector2 { public float x, y; }
    public struct Rect
    {
        public float x, y; public float width { get; set; } public float height { get; set; } public float yMax => y + height;
        public Rect(float x, float y, float width, float height) : this() { this.x = x; this.y = y; this.width = width; this.height = height; }
        public bool Contains(Vector2 p) => p.x == 1;
    }
    public class GUILayoutOption { }
    public class Event { public static Event current { get; } = new Event(); public string type { get; set; } public string keyCode { get; set; } public Vector2 mousePosition { get; set; } }
    public static class GUI
    {
        public delegate void WindowFunction(int id);
        public static bool enabled { get; set; } = true;
        public static string Next, Focus = "";
        public static Color contentColor { get; set; } = new Color(1, 1, 1, 1);
        public static void SetNextControlName(string name) => Next = name;
        public static string GetNameOfFocusedControl() => Focus;
        public static void DragWindow() { }
    }
    public static class GUIUtility { public static int keyboardControl { get; set; } }
    public enum CursorLockMode { None, Locked, Confined }
    public static class Cursor { public static CursorLockMode lockState { get; set; } public static bool visible { get; set; } }
    public static class GUILayoutUtility { public static Rect GetLastRect() => new Rect(0, 120, 10, 10); }
    public static class GUILayout
    {
        public static readonly System.Collections.Generic.List<string> Shown = new();
        public static string Click, TypeInto, Typed;
        public static int Depth;
        static void Add(string kind, string text) => Shown.Add((GUI.enabled ? "" : "off ") + kind + " " + text);
        static bool Press(string text) { if (Click != text || Event.current.type != "MouseUp") return false; Click = null; return true; }
        public static Rect Window(int id, Rect r, GUI.WindowFunction f, string title, GUILayoutOption[] o) { Add("window", title); f(id); return r; }
        public static Color LabelColor, TitleColor;
        public static void Label(string s, GUILayoutOption[] o) { LabelColor = GUI.contentColor; Add("label", s); }
        public static bool Toggle(bool on, string s, GUILayoutOption[] o) { Add(on ? "toggle+" : "toggle", s); return Press(s) ? !on : on; }
        public static bool Button(string s, GUILayoutOption[] o) { if (s.StartsWith("\u25BA") || s.StartsWith("\u25BC ")) TitleColor = GUI.contentColor; Add("button", s); return Press(s); }
        public static float HorizontalSlider(float v, float min, float max, GUILayoutOption[] o) { Add("slider", v.ToString(System.Globalization.CultureInfo.InvariantCulture)); return Math.Max(min, Math.Min(max, v)); }
        public static int Toolbar(int at, string[] names, GUILayoutOption[] o) { Add("toolbar", string.Join("|", names)); for (int i = 0; i < names.Length; i++) if (Press(names[i])) return i; return at; }
        public static string TextField(string s, int max, GUILayoutOption[] o)
        {
            Add("field", s);
            if (TypeInto != GUI.Next || Event.current.type != "KeyDown") return s;
            TypeInto = null; GUI.Focus = GUI.Next; return Typed;
        }
        public static Vector2 BeginScrollView(Vector2 at, GUILayoutOption[] o) { Depth++; return at; }
        public static void EndScrollView() => Depth--;
        public static void BeginHorizontal(GUILayoutOption[] o) => Depth++;
        public static void EndHorizontal() => Depth--;
        public static void BeginVertical(GUILayoutOption[] o) => Depth++;
        public static void EndVertical() => Depth--;
        public static void Space(float s) { }
        public static float Tall;
        public static GUILayoutOption Height(float h) { Tall = h; return new GUILayoutOption(); }
    }
}

class Regression
{
    static void UsedBySteps()
    {
        Func<Type, string> idOf = t => "t:" + t.AssemblyQualifiedName;
        Func<Type, string, string, System.Collections.Generic.Dictionary<string, object>> ask = (t, member, dir) =>
            (System.Collections.Generic.Dictionary<string, object>)UsedBy.Find(J.Obj("id", idOf(t), "member", member, "dir", dir));
        Func<Type, string, string, string[]> rows = (t, member, dir) =>
            ((System.Collections.Generic.List<object>)ask(t, member, dir)["rows"]).Cast<System.Collections.Generic.Dictionary<string, object>>()
                .Select(r => r["how"] + " " + r["title"] + (r.ContainsKey("via") ? " via " + r["via"] : "")).ToArray();
        Action<string[], string> has = (found, row) => Expect(found.Contains(row), "used by: no \"" + row + "\" in " + string.Join("; ", found));

        // A slice at a time: not ready at first, then ready.
        UsedBy.SliceMs = 0;
        var first = ask(typeof(UsedBody), "Hp", "");
        Expect(!(bool)first["ready"] && Convert.ToInt64(first["done"]) < Convert.ToInt64(first["total"]), "used by: the first slice was not partial");
        UsedBy.SliceMs = 100;
        var reply = ask(typeof(UsedBody), "Hp", "");
        for (int i = 0; i < 1000 && !(bool)reply["ready"]; i++) reply = ask(typeof(UsedBody), "Hp", "");
        Expect((bool)reply["ready"] && (bool)reply["code"], "used by: never ready");

        var hp = rows(typeof(UsedBody), "Hp", "");
        foreach (var row in new[] { "writes UsedBody.Hurt", "reads UsedBody.Hurt", "reads UsedBody.Look", "writes UsedBody.Later",
                                    "writes UsedBody.Regen", "writes UsedBody.Wait" }) has(hp, row);
        var gold = rows(typeof(UsedBody), "Gold", "");
        has(gold, "writes UsedBody.Spend");
        has(gold, "reads UsedBody.Spend");
        has(rows(typeof(UsedChild), "Die", ""), "calls UsedCaller.Kill via UsedBody.Die");
        has(rows(typeof(UsedBody), "", ""), "creates UsedBody.Make");
        var from = rows(typeof(UsedBody), "Hurt", "from");
        has(from, "writes UsedBody.Hp");
        has(from, "reads UsedBody.Hp");
        has(rows(typeof(UsedBox<int>), "Item", ""), "writes UsedBox`1.Put");
        has(rows(typeof(UsedBox<>), "Put", ""), "calls UsedCaller.Fill");
        try { ask(typeof(UsedBody), "Nope", ""); Expect(false, "used by: an unknown member was accepted"); }
        catch (ArgumentException) { }
        var empty = ask(typeof(UsedChild), "Unused", "");
        Expect(((System.Collections.Generic.List<object>)empty["rows"]).Count == 0 && empty.ContainsKey("note"), "used by: an empty list has no note");

        Func<string, string, string, string> find = (module, ns, name) =>
            (string)((System.Collections.Generic.Dictionary<string, object>)Dumper.ClassId(J.Obj("module", module, "ns", ns, "name", name)))["id"];
        string here = typeof(UsedBody).Assembly.GetName().Name;
        Expect(find(here, "", "UsedBox<T>") == idOf(typeof(UsedBox<>)), "class id of a generic type");
        Expect(find(here, "", "DumpOuter<T>.Pair<U>") == idOf(typeof(DumpOuter<>.Pair<>)), "class id of a nested type");
        Expect(find(here, "", "NoSuchType") == "", "class id of a missing type");
        var byName = (System.Collections.Generic.Dictionary<string, object>)Dumper.ClassId(J.Obj("full", "UsedBody"));
        Expect((string)byName["id"] == idOf(typeof(UsedBody)), "class id from a full name");
        var shared = (System.Collections.Generic.Dictionary<string, object>)Dumper.ClassId(J.Obj("full", "System.Net.Cookie"));
        Expect((string)shared["id"] == idOf(typeof(System.Net.Cookie)) && typeof(System.Net.Cookie).Assembly == typeof(UsedBody).Assembly,
               "class id did not prefer game code");
        Console.WriteLine("Passed used by tests.");
    }

    static System.Collections.Generic.Dictionary<string, object> MenuFixture()
    {
        return (System.Collections.Generic.Dictionary<string, object>)Json.Parse(System.IO.File.ReadAllText(
            System.IO.Path.Combine(AppContext.BaseDirectory, "menu_rows_fixture.json")));
    }

    static void Expect(bool ok, string what)
    {
        if (!ok) throw new Exception(what);
    }

    static System.Collections.Generic.List<object> Items(System.Collections.Generic.Dictionary<string, object> menu)
    {
        return (System.Collections.Generic.List<object>)((System.Collections.Generic.Dictionary<string, object>)((System.Collections.Generic.List<object>)menu["tabs"])[0])["items"];
    }

    static System.Collections.Generic.Dictionary<string, object> Row(System.Collections.Generic.Dictionary<string, object> menu, string id)
    {
        foreach (System.Collections.Generic.Dictionary<string, object> it in Items(menu)) if (J.Str(it, "id") == id) return it;
        throw new Exception("no row " + id);
    }

    static void MenuRowRules()
    {
        var state = new MenuState();
        var menu = MenuFixture();
        var page = MenuRows.Arrange(Items(menu), 0, state);
        var names = string.Join(",", page.Rows.ConvertAll(r => J.Str(r.Map, "id", J.Str(r.Map, "type"))));
        Expect(page.Subtabs.Count == 2 && page.Open == "s1" && names == "header,section,speed,gold,level,mode,rank,section", "page 1: " + names);
        state.Folds["c2"] = false;
        Expect(MenuRows.Arrange(Items(menu), 0, state).Rows.Count == 9, "unfolding did not show the row");
        state.Subtabs[0] = "s2";
        names = string.Join(",", MenuRows.Arrange(Items(menu), 0, state).Rows.ConvertAll(r => J.Str(r.Map, "id", J.Str(r.Map, "type"))));
        Expect(names == "header,give,locked,separator,text,reset", "page 2: " + names);

        Expect(MenuRows.Format(7.0) == "7" && MenuRows.Format(2.5) == "2.5" && MenuRows.Format(9007199254740993L) == "9007199254740993", "format");
        Expect(Json.Write(MenuRows.Step(9007199254740993L, 1L, 0L, long.MaxValue)) == "9007199254740994", "64-bit step");
        Expect(Json.Write(MenuRows.Step(0.2, 0.1, 0.0, 1.0)) == "0.3" && Json.Write(MenuRows.Step(9.5, 1.0, 0.0, 10.0)) == "10", "step and clamp");
        Expect(Json.Write(MenuRows.ParseNumber(" 12 ")) == "12" && Json.Write(MenuRows.ParseNumber("1.5")) == "1.5"
            && MenuRows.ParseNumber("1,5") == null && MenuRows.ParseNumber("NaN") == null && MenuRows.ParseNumber("") == null, "parse");
        Expect(MenuRows.ChoiceName(Row(menu, "rank"), 5.0) == "5" && MenuRows.ChoiceName(Row(menu, "mode"), 2.0) == "Hard <i>", "choice name");

        Expect(!state.ResetClick("r", 1000) && state.ResetClick("r", 3900) && !state.ResetClick("r", 4000) && !state.ResetClick("r", 7100), "reset needs two clicks within 3 seconds");
        state.Hold("v", 8L, 7.0, 0);
        Expect(MenuRows.Format(state.Shown("v", 7.0, 10)) == "8", "old value flickered back");
        state.Hold("v", 9L, 7.0, 20);
        Expect(MenuRows.Format(state.Shown("v", 8.0, 30)) == "9", "earlier value flickered back");
        Expect(MenuRows.Format(state.Shown("v", 6.0, 40)) == "6" && MenuRows.Format(state.Shown("v", 7.0, 50)) == "7", "clamped value not shown");
        state.Hold("v", 8L, 7.0, 0);
        Expect(MenuRows.Format(state.Shown("v", 7.0, 5000)) == "7", "refused value stayed");

        Expect(state.Typing(true, 0) == true && state.Typing(true, 100) == null && state.Typing(true, 450) == true
            && state.Typing(false, 500) == false && state.Typing(false, 600) == null, "typing beat");
    }

    static System.Collections.Generic.List<Godot.Node> All(Godot.Node root)
    {
        var all = new System.Collections.Generic.List<Godot.Node>();
        foreach (Godot.Node child in root.Children) { all.Add(child); all.AddRange(All(child)); }
        return all;
    }

    static T Find<T>(Godot.Node root, Func<T, bool> match = null) where T : Godot.Node
    {
        foreach (var n in All(root)) if (n is T t && (match == null || match(t))) return t;
        throw new Exception("no " + typeof(T).Name);
    }

    static Godot.Button ByText(Godot.Node root, string text) => Find<Godot.Button>(root, b => b.Text == text);

    static string Texts(Godot.Node root) => string.Join("\n", All(root).ConvertAll(n => n is Godot.Label l ? l.Text : ""));

    // The game's cursor is free while a menu is open, and afterwards as the game last wanted it.
    static void CursorSteps()
    {
        var set = typeof(Entry).Assembly.GetType("Loathe.Bridge.GameCursor").GetMethod("Set");
        Action<bool> free = on => set.Invoke(null, new object[] { on });
        Func<string> now = () => UnityEngine.Cursor.lockState + " " + UnityEngine.Cursor.visible + " " + Godot.Input.MouseMode;
        UnityEngine.Cursor.lockState = UnityEngine.CursorLockMode.Locked;
        UnityEngine.Cursor.visible = false;
        Godot.Input.MouseMode = Godot.Input.MouseModeEnum.Captured;
        free(false);
        Expect(now() == "Locked False Captured", "closing a menu that never opened changed the cursor: " + now());
        free(true);
        Expect(now() == "None True Visible", "the cursor was not freed: " + now());
        UnityEngine.Cursor.lockState = UnityEngine.CursorLockMode.Locked;  // the game locks it each frame
        free(true);
        free(false);
        Expect(now() == "Locked False Captured", "the game's cursor did not come back: " + now());
        free(true);
        UnityEngine.Cursor.lockState = UnityEngine.CursorLockMode.Confined;  // a newer wish, not yet overridden
        free(false);
        Expect(now() == "Confined False Captured", "the game's newest wish lost: " + now());
    }

    static System.Collections.Generic.Dictionary<string, object> Look() => (System.Collections.Generic.Dictionary<string, object>)Json.Parse(
        "{\"colors\":{\"text\":\"#00FF00\"},\"background\":{\"color\":\"#FF0000\",\"opacity\":50},\"font\":{\"size\":20}}");

    static void GodotMenuSteps()
    {
        var assembly = typeof(Entry).Assembly;
        var menuType = assembly.GetType("Loathe.Bridge.GodotMenu");
        Func<string> sent = () => Json.Write(menuType.GetMethod("Poll").Invoke(null, null));
        sent();
        var outer = new Godot.VBoxContainer();
        var view = new GodotView(outer, new MenuState());
        var menu = MenuFixture();
        view.Render(menu);
        var texts = Texts(outer);
        Expect(Find<Godot.TabBar>(outer).Titles.Count == 2, "no tabs");
        Expect(texts.Contains("Speed <size=90>  [F5]") || texts.Contains("Speed <size=90>"), "missing row: " + texts);
        Expect(texts.Contains("Higher is faster") && texts.Contains("9007199254740993") && texts.Contains("Hard <i>") && texts.Contains("Made with Seer") && !texts.Contains("Hidden row"), "page 1: " + texts);
        Expect(All(outer).Exists(n => n.TooltipText == "How fast you run"), "no hover text");

        // A dragged slider sends on release, survives an update and does not jump back.
        var slider = Find<Godot.HSlider>(outer);
        Expect(!slider.Scrollable && slider.Value == 2.5, "slider");
        slider.Drag(4);
        Row(menu, "speed")["hotkey"] = "F6";
        view.Render(menu);
        Expect(slider.Value == 4 && !sent().Contains("\"op\""), "drag sent early or moved");
        slider.Release();
        view.Render(menu);
        var actions = sent();
        Expect(slider.Value == 4 && actions.Contains("\"op\":\"value\",\"id\":\"speed\",\"value\":4}"), "release: " + actions);

        ByText(outer, "+").Press();
        actions = sent();
        Expect(actions.Contains("\"value\":9007199254740994}"), "stepper: " + actions);

        // Typing survives an update, and a rebuild.
        var field = Find<Godot.LineEdit>(outer);
        Expect(field.Text == "7", "number box shows " + field.Text);
        field.Type("1");
        field.Type("12");
        view.Tick();
        view.Render(menu);
        Expect(field.Text == "12" && Find<Godot.LineEdit>(outer) == field, "text lost on update");
        ByText(outer, "\u25BA Items").Press();
        var rebuilt = Find<Godot.LineEdit>(outer);
        Expect(rebuilt.Text == "12" && rebuilt.Focused && rebuilt.CaretColumn == 2 && Texts(outer).Contains("Hidden row"), "text or focus lost on rebuild");
        actions = sent();
        Expect(actions.Contains("\"op\":\"typing\",\"on\":true") && !actions.Contains("\"level\""), "typing: " + actions);
        rebuilt.Enter();
        rebuilt.Blur();
        view.Tick();
        actions = sent();
        Expect(actions == "{\"actions\":[{\"op\":\"value\",\"id\":\"level\",\"value\":12},{\"op\":\"typing\",\"on\":false}]}", "commit: " + actions);

        // An open dropdown survives an update.
        ByText(outer, "Hard <i> \u25BC").Press();
        view.Render(menu);
        ByText(outer, "Easy").Press();
        actions = sent();
        Expect(actions.Contains("\"id\":\"mode\",\"value\":1}") && Texts(outer).Contains("Easy \u25BC"), "dropdown: " + actions);

        Find<Godot.TabBar>(outer, t => t.Titles.Contains("World")).CurrentTab = 1;
        texts = Texts(outer);
        Expect(texts.Contains("Not available: load into the world first.") && texts.Contains("Plain note"), "page 2: " + texts);
        Find<Godot.CheckBox>(outer).ButtonPressed = true;
        Find<Godot.CheckBox>(outer).Press();
        Find<Godot.LineEdit>(outer, l => l.Text == "3").Type("40");
        var name = Find<Godot.LineEdit>(outer, l => l.Text == "Sword");
        Expect(name.MaxLength == 256, "no limit");
        name.Type("<b>Axe");
        ByText(outer, "Iron \u25BC").Press();
        ByText(outer, "Gold bar").Press();
        ByText(outer, "Give item").Press();
        actions = sent();
        foreach (var part in new[] { "\"index\":1,\"value\":true", "\"index\":0,\"value\":40", "\"index\":2,\"value\":\"<b>Axe\"", "\"index\":3,\"value\":2", "\"op\":\"trigger\",\"id\":\"give\"" })
            Expect(actions.Contains(part), "inputs: " + actions);
        ByText(outer, "Reset to defaults").Press();
        Expect(!sent().Contains("reset"), "reset on one click");
        ByText(outer, "Click again to reset").Press();
        Expect(sent().Contains("\"op\":\"reset\""), "no reset");

        // One bad row costs only that row.
        Row(menu, "give")["inputs"] = new System.Collections.Generic.List<object> { "junk" };
        view.Render(menu);
        texts = Texts(outer);
        Expect(texts.Contains("This row could not be drawn.") && texts.Contains("Plain note"), "bad row: " + texts);
    }

    static void UnityMenuSteps()
    {
        var menu = MenuFixture();
        Overlay.Update(J.Obj("menu", J.Obj("enabled", false), "hint", J.Obj()));
        menu["enabled"] = true;
        menu["visible"] = true;
        Overlay.Update(J.Obj("menu", menu, "hint", J.Obj()));
        Func<string> sent = () => Json.Write(Overlay.Poll());
        var shown = UnityEngine.GUILayout.Shown;
        sent();
        // One frame of Unity's events. Layout and the event after it must draw the same controls.
        Func<string, string> frame = input =>
        {
            UnityEngine.Event.current.type = "Layout";
            shown.Clear();
            Overlay.Draw();
            var layout = shown.Count;
            UnityEngine.Event.current.type = input == "Repaint" ? "repaint" : input;  // as Unity 6 spells it
            shown.Clear();
            Overlay.Draw();
            var after = string.Join("\n", shown);
            Expect(shown.Count == layout, input + " drew " + shown.Count + " controls, layout " + layout + "\n" + after);
            Expect(UnityEngine.GUILayout.Depth == 0, "unbalanced groups");
            return after;
        };
        Func<string, string> click = label => { UnityEngine.GUILayout.Click = label; frame("MouseUp"); Expect(UnityEngine.GUILayout.Click == null, "no control " + label); return frame("Repaint"); };

        var text = frame("Repaint");
        Expect(text.Contains("toolbar Player|Other") && text.Contains("toolbar Combat|World") && text.Contains("Speed <\u200Bsize=90>  [F5]")
            && text.Contains("Higher is faster") && text.Contains("field 7") && text.Contains("9007199254740993") && text.Contains("Hard <\u200Bi> \u25BC")
            && text.Contains("button 5 \u25BC") && !text.Contains("Hidden row") && !text.Contains("<b>menu"), "page 1:\n" + text);
        UnityEngine.Event.current.mousePosition = new UnityEngine.Vector2 { x = 1 };
        frame("Repaint");
        Expect(UnityEngine.GUILayout.Tall == 138, "the menu is not as tall as its rows: " + UnityEngine.GUILayout.Tall);
        var hovered = frame("Repaint"); Expect(hovered.Contains("How fast you run"), "no hover text\n" + hovered);
        UnityEngine.Event.current.mousePosition = default;

        // A value outside the slider's range is not rewritten just by showing it.
        Row(menu, "speed")["value"] = 25.0;
        frame("Repaint");
        Expect(!sent().Contains("speed"), "slider clamped the game's value");
        Row(menu, "speed")["value"] = 2.5;
        click("+");
        var actions = sent();
        Expect(actions.Contains("\"value\":9007199254740994}"), "stepper: " + actions);
        Expect(click("\u25BA Items").Contains("Hidden row"), "fold");
        click("Hard <\u200Bi> \u25BC");
        click("Easy");
        actions = sent();
        Expect(actions == "{\"actions\":[{\"op\":\"value\",\"id\":\"mode\",\"value\":1}]}", "dropdown: " + actions);

        // The fallback menus take the look's text color, and give the game's own color back.
        menu["look"] = Look();
        menu["accent"] = "#FF8800";
        Overlay.Update(J.Obj("menu", menu, "hint", J.Obj()));
        var drawn = frame("Repaint");
        Expect(UnityEngine.GUILayout.LabelColor.r == 0f && UnityEngine.GUILayout.LabelColor.g == 1f, "the look's text color was not used");
        Expect(UnityEngine.GUI.contentColor.r == 1f, "the game's GUI color was not restored");
        Expect(UnityEngine.GUILayout.TitleColor.r == 1f && UnityEngine.GUILayout.TitleColor.b == 0f, "section titles lack the accent");

        // A menu that breaks after a good update says so in the next poll: no update goes out while nothing changes.
        var broke = typeof(Overlay).GetField("error", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static);
        broke.SetValue(null, "boom");
        Expect(sent().Contains("\"error\":\"boom\""), "a later failure is not in the poll reply");
        broke.SetValue(null, null);

        UnityEngine.GUILayout.TypeInto = "seer:level#0";
        UnityEngine.GUILayout.Typed = "12";
        frame("KeyDown");
        frame("Repaint");
        actions = sent();
        Expect(actions == "{\"actions\":[{\"op\":\"typing\",\"on\":true}]}", "typing: " + actions);
        UnityEngine.Event.current.keyCode = "Return";
        frame("KeyDown");
        UnityEngine.Event.current.keyCode = null;
        UnityEngine.GUI.Focus = "";
        frame("Repaint");
        actions = sent();
        Expect(actions.Contains("\"id\":\"level\",\"value\":12}") && actions.Contains("\"op\":\"typing\",\"on\":false"), "commit: " + actions);

        text = click("World");
        Expect(text.Contains("off label Fly") && text.Contains("Not available: load into the world first.") && text.Contains("Plain note"), "page 2:\n" + text);
        click("Give item");
        click("Reset to defaults");
        click("Click again to reset");
        actions = sent();
        Expect(actions == "{\"actions\":[{\"op\":\"trigger\",\"id\":\"give\"},{\"op\":\"reset\"}]}", "buttons: " + actions);

        Row(menu, "give")["inputs"] = new System.Collections.Generic.List<object> { "junk" };
        Overlay.Update(J.Obj("menu", new System.Collections.Generic.Dictionary<string, object>(menu), "hint", J.Obj()));
        frame("Repaint");
        text = frame("Repaint");
        Expect(text.Contains("This row could not be drawn.") && text.Contains("Plain note"), "bad row:\n" + text);
    }

    static void Check(string member, string expected)
    {
        var request = "{\"op\":\"bindings\",\"args\":{\"bindings\":{\"test\":{\"ns\":\"DotnetGame\",\"class\":\"Player\"," + member + "}}}}";
        using var reply = JsonDocument.Parse(Entry.Handle(request));
        var status = reply.RootElement.GetProperty("result").GetProperty("targets")[0].GetProperty("status").GetString();
        if (status != expected) throw new Exception(member + " returned " + status);
    }

    public static System.Collections.Generic.Dictionary<string, DotnetGame.Player> Heroes = new();
    public static System.Collections.Generic.HashSet<DotnetGame.Player> Party = new();
    public static System.Collections.Generic.Dictionary<int, System.Collections.Generic.List<DotnetGame.Player>> Teams = new();
    static Regression Root { get; } = new Regression();
    public static object Run = new TestRun();
    readonly System.Collections.Generic.List<DotnetGame.Player> Players = new System.Collections.Generic.List<DotnetGame.Player>();

    static JsonElement Inspect(string id)
    {
        return JsonSerializer.SerializeToElement(Explorer.Inspect(J.Obj("id", id)));
    }

    // ---- values that live inside structs ----
    public struct Inner { public int Armor; }
    public struct Stats { public int Health; public Inner Inner; public void Heal() { Health = 100; } }
    public class Holder
    {
        public Stats Field;
        public Stats Property { get; set; }
        public Stats Auto { get; }
        public Stats Computed { get { return new Stats { Health = 1 }; } }
        public System.Collections.Generic.List<Stats> List = new() { new Stats(), new Stats() };
        public Stats[] Array = new Stats[2];
        public System.Collections.Generic.Dictionary<string, Stats> Map = new() { { "a.b>\u96ea", new Stats() } };
    }
    public static Holder Box = new();
    public static Stats Shared;

    static System.Collections.Generic.Dictionary<string, object> Page(string id) =>
        (System.Collections.Generic.Dictionary<string, object>)Explorer.Inspect(J.Obj("id", id));

    static System.Collections.Generic.Dictionary<string, object> Row(string id, string name)
    {
        foreach (System.Collections.Generic.Dictionary<string, object> s in (System.Collections.Generic.List<object>)Page(id)["sections"])
            foreach (System.Collections.Generic.Dictionary<string, object> m in (System.Collections.Generic.List<object>)s["members"])
                if ((string)m["name"] == name || name == "#0" && (string)s["name"] == "Items") return m;
        throw new Exception("No row " + name);
    }

    static string Open(string id, params string[] path)
    {
        foreach (var name in path) id = (string)Row(id, name)["link"];
        return id;
    }

    static void Structs()
    {
        var statics = "t:" + typeof(Regression).AssemblyQualifiedName;
        var box = Open(statics, "Box");
        var routes = new (string[] path, Func<int> health, Func<int> armor)[] {
            (new[] { "Field" }, () => Box.Field.Health, () => Box.Field.Inner.Armor),
            (new[] { "Property" }, () => Box.Property.Health, () => Box.Property.Inner.Armor),
            (new[] { "Auto" }, () => Box.Auto.Health, () => Box.Auto.Inner.Armor),
            (new[] { "List", "[1]" }, () => Box.List[1].Health, () => Box.List[1].Inner.Armor),
            (new[] { "Array", "[1]" }, () => Box.Array[1].Health, () => Box.Array[1].Inner.Armor),
            (new[] { "Map", "#0" }, () => Box.Map["a.b>\u96ea"].Health, () => Box.Map["a.b>\u96ea"].Inner.Armor),
        };
        foreach (var route in routes)
        {
            var name = string.Join(" ", route.path);
            var id = Open(box, route.path);
            if (id != Open(box, route.path)) throw new Exception("Link id changed on refresh: " + name);
            Explorer.Set(J.Obj("id", id, "member", "Health", "value", 7L));
            if (route.health() != 7) throw new Exception("Explorer lost a struct write: " + name);
            if ((int)Row(id, "Health")["value"] != 7) throw new Exception("Struct page is stale: " + name);
            Explorer.Set(J.Obj("id", Open(id, "Inner"), "member", "Armor", "value", 8L));
            if (route.armor() != 8 || route.health() != 7) throw new Exception("Nested struct write lost: " + name);
            Explorer.Invoke(J.Obj("id", id, "member", "Heal"));
            if (route.health() != 100) throw new Exception("Struct method result lost: " + name);

            // The same value through a saved feature's path.
            var segments = string.Join(".", route.path).Replace(".[", "[");
            if (route.path[0] == "Map") foreach (var entry in Refs.Entries(Box.Map, 1)) segments = "Map" + entry.Key;
            var target = J.Obj("ns", "", "class", "Regression+Stats", "field", "Health", "instance", "static:Regression::Box." + segments);
            var owner = Refs.Owner(target);
            if (owner == "" || owner != Refs.Owner(target)) throw new Exception("Unstable struct owner: " + name);
            target["_seerOwner"] = owner;
            if (!Refs.Write(target, 9) || route.health() != 9) throw new Exception("Feature lost a struct write: " + name);
            Refs.Call(J.Obj("ns", "", "class", "Regression+Stats", "method", "Heal", "instance", target["instance"]), null);
            if (route.health() != 100) throw new Exception("Feature call lost: " + name);
        }
        var shared = Open(statics, "Shared");
        Explorer.Set(J.Obj("id", shared, "member", "Health", "value", 5L));
        if (Shared.Health != 5 || shared != Open(statics, "Shared")) throw new Exception("Static struct write lost");
        try
        {
            Explorer.Set(J.Obj("id", Open(box, "Computed"), "member", "Health", "value", 5L));
            throw new Exception("A computed struct reported success");
        }
        catch (InvalidOperationException) { }
    }

    public static ulong Big;
    public static decimal Money = 12.5m;
    public static UnityEngine.Vector3 Spot = new UnityEngine.Vector3(1.5f, 2, 3);
    public static UnityEngine.Color Tint = new UnityEngine.Color(1, 0.5f, 0, 1);
    public static string Hit(int amount) => "int";
    public static string Hit(float amount) => "float";

    static void Overloads()
    {
        foreach (var type in new[] { "Single", "Int32" })
        {
            var want = type == "Int32" ? "int" : "float";
            var signature = new System.Collections.Generic.List<object> { type + " renamed" };
            var r = (System.Collections.Generic.Dictionary<string, object>)Explorer.Invoke(J.Obj("id", "t:" + typeof(Regression).AssemblyQualifiedName,
                "member", "Hit", "args", new System.Collections.Generic.List<object> { 2L }, "signature", signature));
            if ((string)r["result"] != want) throw new Exception("Explorer called the wrong overload for " + type);
            var called = Refs.Call(J.Obj("ns", "", "class", "Regression", "method", "Hit", "params", 1L, "signature", signature, "instance", "static"),
                new System.Collections.Generic.List<object> { 2L });
            if ((string)called != want) throw new Exception("A saved method called the wrong overload for " + type);
        }
    }

    // The game thread waits for a lock in native code (as main_thread::Mutex does)
    // while the lock's holder waits for a job only that thread can run.
    static void GameThreadCallsBack()
    {
        var events = new System.Collections.Generic.List<string>();
        Pump.Hook native = (what, request) => events.Add(what + ":" + request);
        Entry.Handle("{\"op\":\"gamethread\",\"args\":{\"hook\":\"" + Marshal.GetFunctionPointerForDelegate(native) + "\"}}");
        Pump.Tick();
        var features = new SemaphoreSlim(1);
        var queued = new ManualResetEventSlim();
        var holder = Task.Run(() => {
            features.Wait();
            queued.Set();
            try { return Entry.Handle("{\"op\":\"ping\",\"call\":7}"); }
            finally { features.Release(); }
        });
        queued.Wait();
        Thread.Sleep(100);
        // Only the game thread may run the queue.
        Task.Run(() => Entry.Handle("drain")).Wait();
        if (holder.IsCompleted) throw new Exception("The queue ran off the game thread");
        var clock = System.Diagnostics.Stopwatch.StartNew();
        while (!features.Wait(1)) Entry.Handle("drain");
        features.Release();
        if (clock.ElapsedMilliseconds > 1000 || !holder.Result.Contains("pong"))
            throw new Exception("The game thread stalled " + clock.ElapsedMilliseconds + " ms: " + holder.Result);
        if (string.Join(" ", events) != "0:0 1:7 2:7") throw new Exception("Wrong reports: " + string.Join(" ", events));

        // The sender gives up on a job that is running: it ends once, and later jobs still run.
        int runs = 0, later = 0;
        var slow = Task.Run(() => {
            try { Pump.Run(() => { Thread.Sleep(5500); return ++runs; }); return ""; }
            catch (TimeoutException e) { return e.Message; }
        });
        Thread.Sleep(100);
        Pump.Tick();
        var next = Task.Run(() => Pump.Run(() => ++later));
        while (!next.IsCompleted) Pump.Drain();
        Pump.Tick();
        if (!slow.Result.StartsWith("Operation already started") || runs != 1 || later != 1)
            throw new Exception("Give up failed: " + slow.Result + ", " + runs + ", " + later);
        GC.KeepAlive(native);
    }

    // ---- what Discover may offer, and what it says about the rest ----
    static void Require(bool ok, string what) { if (!ok) throw new Exception(what); }

    static void DiscoverRows()
    {
        var reply = JsonSerializer.SerializeToElement(Discover.Run(J.Obj()));
        var rows = new System.Collections.Generic.Dictionary<string, JsonElement>();
        int unusable = 0;
        foreach (var cat in reply.GetProperty("categories").EnumerateArray())
        {
            int good = 0;
            foreach (var row in cat.GetProperty("items").EnumerateArray())
            {
                if (row.GetProperty("usable").GetBoolean()) good++; else unusable++;
                rows[row.GetProperty("ref").GetProperty("class").GetString() + "." + row.GetProperty("member").GetString()] = row.Clone();
            }
            Require(good <= 10, "More than 10 usable rows in " + cat.GetProperty("id").GetString());
        }
        Require(unusable <= 40, unusable + " unusable rows");
        string Why(string name)
        {
            Require(rows.ContainsKey(name), "Discover lost " + name);
            var row = rows[name];
            var reason = row.GetProperty("reason").GetString();
            Require(row.GetProperty("usable").GetBoolean() == (reason == ""), name + " usable does not match its reason");
            return reason;
        }
        const string NoObject = "No live object. Load into the world and press Look again.";

        // Twelve read-only rows outrank these, and must not take their place.
        Require(Why("PlayerGravityLocked.GravityA") == "Read-only.", "A read-only field reads " + Why("PlayerGravityLocked.GravityA"));
        Require(Why("Gravity.GravityScale") == "", "A usable row was crowded out");

        // "Run" alone is a play session, a skill or a key. A run speed is found by "speed".
        Require(!rows.ContainsKey("RunManager.HasRunEnded"), "HasRunEnded is not a movement speed");
        Require(Why("RunManager.RunSpeed") == "", "RunSpeed is missing");

        // Forty-five rows of one dead object are one lookup, and must not hide a live one.
        Require(Why("JumpLive.JumpExtraTallBoost") == "", "A live row was not reached: " + Why("JumpLive.JumpExtraTallBoost"));

        Require(Why("DiscoverHero.Health") == "" && rows["DiscoverHero.Health"].GetProperty("target").GetString() == "DiscoverHero", "Health row");
        Require(Why("DiscoverHero.MaxHealth") == "Read-only.", "readonly field");
        Require(Why("DiscoverHero.Mana") == "Read-only.", "get-only property");
        Require(!rows.ContainsKey("DiscoverHero.BaseHealth"), "A constant was listed");
        Require(Why("DiscoverHero.Noclip") == "", "An action with a live object");
        Require(Why("DiscoverGhost.Fly") == NoObject, "An action with no object is offered");
        Require(Why("DiscoverHero.Cheat") == "Needs a value Seer cannot supply: Object.", Why("DiscoverHero.Cheat"));
        Require(Why("DiscoverHero.Debug") == "Needs a value Seer cannot supply: Int32.", Why("DiscoverHero.Debug"));

        Require(Why("DiscoverHero.GodMode") == "", "A function with simple values: " + Why("DiscoverHero.GodMode"));
        var god = rows["DiscoverHero.GodMode"];
        var shape = string.Join(" ", System.Linq.Enumerable.Select(god.GetProperty("params").EnumerateArray(),
            p => p.GetProperty("name").GetString() + ":" + p.GetProperty("type").GetString() + ":" + p.GetProperty("kind").GetString()));
        Require(shape == "on:Boolean:bool who:String:string mood:DiscoverMood:enum power:Single:number", "params " + shape);
        var choices = god.GetProperty("params")[2].GetProperty("choices").GetRawText();
        Require(choices == "[{\"name\":\"Calm\",\"value\":0},{\"name\":\"Angry\",\"value\":7}]", "choices " + choices);
        Require(god.GetProperty("score").GetInt64() < rows["DiscoverHero.Invincible"].GetProperty("score").GetInt64(),
            "A function with values ranks above one without");

        var call = (System.Collections.Generic.Dictionary<string, object>)Json.Parse(god.GetProperty("ref").GetRawText());
        Refs.Call(call, new System.Collections.Generic.List<object> { "true", "me", 7L, 2.5 });
        Require(DiscoverHero.Instance.Said == "True me Angry 2.5", "The call got " + DiscoverHero.Instance.Said);
        // Gone before the click: a message, not a crash.
        var hero = DiscoverHero.Instance;
        DiscoverHero.Instance = null;
        try { Refs.Call(call, new System.Collections.Generic.List<object> { true, "", 0L, 0L }); Require(false, "Called a missing object"); }
        catch (InvalidOperationException e) { Require(e.Message.Contains("no live"), e.Message); }
        DiscoverHero.Instance = hero;
    }

    // Named values of the game's own become dropdown choices.
    public static class EnumBox
    {
        public static DiscoverMood Mood;
        public static DiscoverMood Current { get; set; }
        public static EnumBits Bits;
        public static EnumMany Many;
        public static EnumFull Full;
        public static EnumWide Wide;
        public static int Plain;
    }

    static void EnumChoices()
    {
        var id = "t:" + typeof(EnumBox).AssemblyQualifiedName;
        string Choices(string name) => Row(id, name).TryGetValue("choices", out var c) ? Json.Write(c) : null;
        const string Mood = "[{\"name\":\"Calm\",\"value\":0},{\"name\":\"Angry\",\"value\":7}]";
        Require(Choices("Mood") == Mood, "field choices " + Choices("Mood"));
        Require(Choices("Current") == Mood, "property choices " + Choices("Current"));
        Require(Choices("Wide") == "[{\"name\":\"Huge\",\"value\":1099511627776}]", "long choices " + Choices("Wide"));
        Require(Choices("Full") != null, "64 names are still a list");
        Require(Choices("Bits") == null, "Flags are not a list of choices");
        Require(Choices("Many") == null, "65 names do not fit a dropdown");
        Require(Choices("Plain") == null, "A number has no choices");
        Explorer.Set(J.Obj("id", id, "member", "Mood", "value", 7.0));
        Require(EnumBox.Mood == DiscoverMood.Angry, "A number did not set the enum: " + EnumBox.Mood);
    }

    // Every page of the "types" op, through the same JSON the runtime reads.
    static List<System.Text.Json.JsonElement> TypePages(out int pages)
    {
        var all = new List<System.Text.Json.JsonElement>();
        pages = 0;
        for (long from = 0; from >= 0; pages++)
        {
            var reply = System.Text.Json.JsonDocument.Parse(Entry.Handle("{\"op\":\"types\",\"args\":{\"from\":" + from + "}}")).RootElement.GetProperty("result");
            all.AddRange(reply.GetProperty("types").EnumerateArray());
            long next = reply.GetProperty("next").GetInt64();
            Require(next < 0 || next > from, "The page did not advance: " + next);
            Require(next >= 0 || all.Count == reply.GetProperty("total").GetInt32(), "Pages lost types: " + all.Count);
            from = next;
        }
        return all;
    }

    // One type as the lines the old text dump wrote for it.
    static List<string> OldLines(System.Text.Json.JsonElement t)
    {
        IEnumerable<System.Text.Json.JsonElement> List(System.Text.Json.JsonElement of, string key) =>
            of.TryGetProperty(key, out var v) ? v.EnumerateArray() : Enumerable.Empty<System.Text.Json.JsonElement>();
        string Text(System.Text.Json.JsonElement of, string key) => of.TryGetProperty(key, out var v) ? v.ToString() : "";
        bool Is(System.Text.Json.JsonElement of, string key) => of.TryGetProperty(key, out var v) && v.ValueKind == System.Text.Json.JsonValueKind.True;
        string Args(System.Text.Json.JsonElement m) => "(" + string.Join(", ", List(m, "params").Select(p =>
        {
            var type = System.Text.RegularExpressions.Regex.Match(Text(p, "type"), "^(ref |out |in )?(.*)$");
            return type.Groups[2].Value + (type.Groups[1].Success ? "&" : "") + " " + Text(p, "name");
        })) + ");";
        var lines = new List<string>();
        var statics = t.TryGetProperty("extra", out var extra) ? List(extra, "static_events").Select(x => x.GetString()).ToList() : new List<string>();
        foreach (var v in List(t, "values")) lines.Add(Text(v, "name") + " = " + v.GetProperty("value").GetRawText() + ",");
        foreach (var e in List(t, "events")) lines.Add((statics.Contains(Text(e, "name")) ? "static " : "") + "event " + Text(e, "type") + " " + Text(e, "name") + ";");
        foreach (var f in List(t, "fields"))
            lines.Add((Is(f, "const") ? "const " : Is(f, "static") ? "static " : "") + Text(f, "type") + " " + Text(f, "name") +
                      (Is(f, "const") ? " = " + Text(f, "value") : "") + ";");
        foreach (var p in List(t, "properties")) lines.Add(Text(p, "type") + " " + Text(p, "name") + " {" + (Is(p, "get") ? " get;" : "") + (Is(p, "set") ? " set;" : "") + " }");
        foreach (var m in List(t, "methods"))
            lines.Add(Is(m, "constructor") ? Regex(Text(t, "name").Split('.').Last()) + Args(m)
                                           : (Is(m, "static") ? "static " : "") + Text(m, "returns") + " " + Text(m, "name") + Args(m));
        return lines;
    }

    static string Regex(string name) => System.Text.RegularExpressions.Regex.Replace(name, "<.*>|`\\d+", "");

    class NoFields : System.Reflection.TypeDelegator
    {
        public NoFields(Type t) : base(t) { }
        public override System.Reflection.FieldInfo[] GetFields(System.Reflection.BindingFlags f) => throw new TypeLoadException("missing DLL");
    }

    static void DumpTypes()
    {
        Dumper.PageTypes = 3;
        var types = TypePages(out int pages);
        Dumper.PageTypes = 200;
        Require(pages > 3, "The dump was not paged");

        // "DumpOuter`1+Pair`1" in the old text and "DumpOuter<T>.Pair<U>" now are one type.
        var byName = types.ToLookup(t => System.Text.RegularExpressions.Regex.Replace(t.GetProperty("name").GetString(), "<[^<>]*>", ""));
        System.Text.Json.JsonElement Type(string name)
        {
            Require(byName[name].Count() == 1, "Types named " + name + ": " + byName[name].Count());
            return byName[name].Single();
        }
        foreach (var block in System.IO.File.ReadAllText(System.IO.Path.Combine(AppContext.BaseDirectory, "dump_old_fixture.txt")).Replace("\r", "").Split("\n\n", StringSplitOptions.RemoveEmptyEntries))
        {
            var rows = block.Split('\n');
            if (rows.Length < 4) continue;
            var header = rows[1].Split(' ');
            var t = Type(System.Text.RegularExpressions.Regex.Replace(header[1], "`\\d+", "").Replace('+', '.'));
            Require(t.GetProperty("kind").GetString() == header[0] || t.GetProperty("kind").GetString() == "delegate", rows[1] + " became " + t);
            Require(t.GetProperty("module").GetString() == rows[0].Substring(3), "Module of " + rows[1]);
            if (header.Length == 4 && header[0] == "enum") Require(t.GetProperty("underlying").GetString() == header[3], rows[1] + " " + t);
            else if (header.Length == 4) Require(t.GetProperty("base").GetString() == header[3], rows[1] + " " + t);
            var now = OldLines(t);
            foreach (var row in rows.Skip(3).Where(r => r != "}"))
                Require(now.Contains(row.Trim()), "Dump misses \"" + row.Trim() + "\" in " + rows[1] + ": " + string.Join(" | ", now));
        }

        Require(Type("DumpWide").GetProperty("values")[0].GetProperty("value").GetInt64() == long.MinValue, "Long enum");
        Require(Type("DumpHuge").GetProperty("values")[0].GetProperty("value").GetUInt64() == ulong.MaxValue, "Ulong enum");
        var thing = Type("DumpThing").ToString();
        foreach (var junk in new[] { "k__BackingField", "add_Changed", "get_Auto", "<" + "Auto" }) Require(!thing.Contains(junk), "Dump lists " + junk + thing);
        Require(thing.Split("\"Changed\"").Length == 2, "The event's backing field is listed " + thing);
        var pair = Type("DumpOuter.Pair");
        Require(pair.GetProperty("name").GetString() == "DumpOuter<T>.Pair<U>", "Nested generic name " + pair);
        var swap = pair.GetProperty("methods").EnumerateArray().Single(m => m.GetProperty("name").GetString() == "Swap");
        Require(swap.GetProperty("access").GetString() == "internal" && swap.GetProperty("params")[1].GetProperty("type").GetString() == "out U" &&
                swap.GetProperty("params")[1].GetProperty("out").GetBoolean(), "out parameter " + swap);
        Require(Type("DumpPoint").GetProperty("interfaces")[0].GetString() == "IDumpThing<Int32>", "Interfaces " + Type("DumpPoint"));

        var broken = Json.Write(Dumper.Describe(new NoFields(typeof(DumpThing))));
        Require(broken.Contains("could not read FieldInfo: missing DLL") && broken.Contains("\"Fill\""), "One unreadable member hid the rest: " + broken);

        var dir = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seer-dump-" + Environment.ProcessId, "mono");
        Dumper.Run(J.Obj("dir", dir));
        Require(System.IO.File.ReadAllText(System.IO.Path.Combine(dir, "assemblies.txt")).Contains("Regression | "), "assemblies.txt");
        Require(!System.IO.File.Exists(System.IO.Path.Combine(dir, "dump.cs")), "The bridge still writes dump.cs");
        System.IO.Directory.Delete(System.IO.Path.GetDirectoryName(dir), true);

        // Features saved before arrays of generics had readable names must still match.
        foreach (var saved in new[] { "List<Int32>[] buckets", "List`1[] buckets" })
            Require(Bindings.Member(typeof(DumpThing), "method", "Fill", -1, new System.Collections.Generic.List<object> { saved }) != null,
                "Lost the signature " + saved);
        Require(Unity.Friendly(typeof(System.Collections.Generic.List<int>[])) == "List<Int32>[]", "Friendly array");
    }

    // The world layer's lists: a game list by member paths, an enum, and a picked object as a parameter.
    public class ListItem { public string Title; public ListItem Self; public int Code; }
    public static class ListHolder
    {
        public static List<ListItem> Items = new List<ListItem> { new ListItem { Title = "Sword", Code = 3 }, new ListItem { Title = "Bow", Code = 4 } };
    }
    static void WorldLists()
    {
        Func<string, JsonElement> rows = source => System.Text.Json.JsonDocument.Parse(Entry.Handle("{\"op\":\"world.rows\",\"args\":{\"source\":" + source + "}}"))
            .RootElement.GetProperty("result").GetProperty("rows");
        string holder = "\"ref\":{\"class\":\"ListHolder\",\"ns\":\"\",\"assembly\":\"\",\"field\":\"Items\"}";
        holder = holder.Replace("ListHolder", typeof(ListHolder).FullName);
        var named = rows("{\"kind\":\"game\"," + holder + ",\"name\":\"Title\",\"value\":\"Code\"}");
        Expect(named.GetArrayLength() == 2 && named[1].GetProperty("name").GetString() == "Bow" && named[1].GetProperty("value").GetInt32() == 4, "game list rows");
        var objects = rows("{\"kind\":\"game\"," + holder + ",\"name\":\"Title\"}");
        long key = objects[0].GetProperty("value").GetProperty("object").GetInt64();
        var picked = Unity.Convert(new Dictionary<string, object> { { "object", key } }, typeof(ListItem));
        Expect(ReferenceEquals(picked, ListHolder.Items[0]), "a picked row is that object");
        var days = rows("{\"kind\":\"enum\",\"ref\":{\"class\":\"System.DayOfWeek\",\"ns\":\"\",\"assembly\":\"\"}}");
        Expect(days.GetArrayLength() == 7, "enum rows");
    }

    public class FakeThing : UnityEngine.MonoBehaviour { public int hp = 7; public Picture art; }
    public class Picture { }
    public static class Gallery { public static List<FakeThing> Items = new List<FakeThing>(); }

    static JsonElement World(string op, string args) =>
        System.Text.Json.JsonDocument.Parse(Entry.Handle("{\"op\":\"" + op + "\",\"args\":" + args + "}")).RootElement.GetProperty("result");

    // 200 things read 100 times. The limit is generous: it catches reflection being resolved on every read.
    static void WorldReads()
    {
        for (int i = 0; i < 200; i++)
        {
            var thing = new FakeThing();
            thing.transform.position = new UnityEngine.Vector3(i, 0, 0);
            UnityEngine.Object.All.Add(thing);
        }
        string type = "\"class\":\"Regression+FakeThing\",\"ns\":\"\",\"assembly\":\"\"";
        string groups = "{\"groups\":[{\"ref\":{" + type + "},\"health\":{" + type + ",\"field\":\"hp\"}}]}";
        JsonElement last = default;
        for (int i = 0; i < 20; i++) last = World("world.things", groups);  // the list and the names fill a little per read
        var clock = System.Diagnostics.Stopwatch.StartNew();
        for (int i = 0; i < 100; i++) last = World("world.things", groups);
        var things = last.GetProperty("things");
        Expect(things.GetArrayLength() == 200 && things[0].GetProperty("health").GetInt32() == 7 && things[0].GetProperty("name").GetString().StartsWith("Fake"), "200 things");
        Expect(last.GetProperty("cost").TryGetProperty("refresh", out _), "cost is reported");
        Expect(clock.ElapsedMilliseconds < 3000, "200 things 100 times took " + clock.ElapsedMilliseconds + " ms");
        UnityEngine.Object.All.Clear();
    }

    // Camera.main draws one layer; another camera draws the scene.
    static void CameraChoice()
    {
        var cutscene = new UnityEngine.Camera { label = "Cutscene", cullingMask = 1 << 5, depth = 10 };
        var scene = new UnityEngine.Camera { label = "Scene", cullingMask = -1 };
        scene.transform.position = new UnityEngine.Vector3(-142, 59, 227);
        var mirror = new UnityEngine.Camera { label = "Mirror", cullingMask = -1, depth = 20, targetTexture = new object() };
        UnityEngine.Camera.main = cutscene;
        UnityEngine.Camera.allCameras = new[] { cutscene, mirror, scene };
        var seen = World("world.camera", "{}");
        Expect(seen.GetProperty("pos")[1].GetDouble() == 59 && seen.GetProperty("log").GetString().Contains("picked Scene"), "the camera that draws the scene");
        Expect(!World("world.camera", "{}").TryGetProperty("log", out _), "the choice is logged once");
        UnityEngine.Camera.main = null;
        UnityEngine.Camera.allCameras = new UnityEngine.Camera[0];
    }

    // On its own, so that nothing in GonePicture still holds the object.
    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    static void AddPicture() => Gallery.Items.Add(new FakeThing { art = new Picture() });

    // A picture whose object is gone answers with a note.
    static void GonePicture()
    {
        AddPicture();
        string holder = "{\"kind\":\"game\",\"icon\":\"art\",\"ref\":{\"class\":\"Regression+Gallery\",\"ns\":\"\",\"assembly\":\"\",\"field\":\"Items\"}}";
        var row = World("world.rows", "{\"source\":" + holder + "}").GetProperty("rows")[0];
        string value = row.GetProperty("value").GetRawText();
        Gallery.Items.Clear();
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
        Expect(World("world.picture", "{\"source\":" + holder + ",\"value\":" + value + "}").TryGetProperty("note", out _), "a gone object has a note");
    }

    class Purse
    {
        public static Purse Instance;
        public int coins = 250;
        public float health = 99.7f;
        public bool alive = true;
    }

    static bool s_loudRan;
    static class Loud
    {
        public static int coins;
        static Loud() { s_loudRan = true; coins = 424242; }
    }
    static class Calm { public static int coins = 424242; public static readonly int fixedCoins = 424242; }

    // Searching the whole game must not run a static constructor the game has not run itself. Runs first: others may run it.
    static void QuietSearch()
    {
        static System.Collections.Generic.Dictionary<string, object> Ask(params object[] a) =>
            (System.Collections.Generic.Dictionary<string, object>)FieldScan.Run(J.Obj(a));
        Require(!s_loudRan, "the constructor ran before the search");
        Ask("op", "begin", "kind", "whole", "value", 424242L);
        while (!(bool)Ask("op", "step")["done"]) { }
        Require(!s_loudRan, "a search ran a static constructor");
        Require((int)Ask("op", "status")["count"] == 1, "a plain static value is found, and not a read-only one");
        Ask("op", "reset");
    }

    // On its own, so that nothing in FieldSearch still holds the object.
    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    static void AddPurse() => Purse.Instance = new Purse();

    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    static void WritePurse(System.Collections.Generic.Dictionary<string, object> reference)
    {
        Require(Refs.Write(reference, 777L) && Purse.Instance.coins == 777, "the ref writes the found member");
        Require(Convert.ToInt64(Refs.Read(reference)) == 777, "and reads it");
    }

    // Find a value in the game's objects: rules, a ref that holds, and an object that is collected.
    static void FieldSearch()
    {
        static System.Collections.Generic.Dictionary<string, object> Fields(string op, params object[] more)
        {
            var a = J.Obj(more);
            a["op"] = op;
            var r = (System.Collections.Generic.Dictionary<string, object>)FieldScan.Run(a);
            while (op == "begin" || op == "next")
                if ((bool)((System.Collections.Generic.Dictionary<string, object>)FieldScan.Run(J.Obj("op", "step")))["done"]) break;
            return r;
        }
        static System.Collections.Generic.List<object> Rows() => (System.Collections.Generic.List<object>)Fields("results", "engine", "unity")["rows"];
        AddPurse();
        string type = "t:" + typeof(Purse).AssemblyQualifiedName;
        Fields("begin", "kind", "decimal", "value", 100L, "type", type);
        var row = (System.Collections.Generic.Dictionary<string, object>)Rows().Single();
        Require((string)row["field"] == "health" && (string)row["type"] == "float", "100 finds 99.7");
        Fields("begin", "kind", "whole", "value", "250", "type", type);
        row = (System.Collections.Generic.Dictionary<string, object>)Rows().Single();
        var reference = (System.Collections.Generic.Dictionary<string, object>)row["ref"];
        WritePurse(reference);
        Fields("next", "mode", "increased");
        Require(Rows().Count == 1, "the value went up");
        // No results are asked for here: showing a row gives the object an Explorer id, which keeps it.
        AddPurse();
        Fields("begin", "kind", "whole", "value", 250L, "type", type);
        Purse.Instance = null;
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
        Fields("next", "mode", "unchanged");
        Require((int)((System.Collections.Generic.Dictionary<string, object>)FieldScan.Run(J.Obj("op", "status")))["count"] == 0, "a collected object is dropped");
        Fields("reset");
    }

    class ScriptTwin { }

    // A script that asks for "ScriptTwin" gets the real class, not one hidden inside another.
    static void CheckScriptFind()
    {
        var found = Explorer.ScriptFind(J.Obj("name", "ScriptTwin", "limit", 1L)) as System.Collections.Generic.Dictionary<string, object>;
        Expect(found != null && J.Str(found, "type").StartsWith("t:ScriptTwin,"), "a script found " + (found == null ? "nothing" : J.Str(found, "type")));
    }

    // Which classes have an object right now, each object counted for its own class.
    static void CheckLiveTypes()
    {
        var things = new[] { new FakeThing(), new FakeThing() };
        UnityEngine.Object.All.AddRange(things);
        var reply = World("livetypes", "{}").GetProperty("types").EnumerateArray()
            .Where(t => t.GetProperty("name").GetString() == "Regression.FakeThing").ToList();
        foreach (var thing in things) UnityEngine.Object.All.Remove(thing);
        Expect(reply.Count == 1 && reply[0].GetProperty("count").GetInt32() == 2 && reply[0].GetProperty("module").GetString() == "Regression",
               "live types " + reply.Count);
    }

    // The page leaves the engine's own values out. A script that names one gets it, but never a plain .NET one.
    static void CheckScriptValue()
    {
        var thing = new FakeThing();
        string Page(string member) => JsonSerializer.Serialize(Explorer.Inspect(J.Obj("id", Explorer.Id(thing), "member", member)));
        Expect(!JsonSerializer.Serialize(Explorer.Inspect(J.Obj("id", Explorer.Id(thing)))).Contains("\"gameObject\""), "the page shows no engine values");
        Expect(Page("gameObject").Contains("\"gameObject\"") && !Page("gameObject").Contains("\"hp\""), "a script gets the engine value it names, and only that");
        Expect(Page("hp").Contains("\"hp\""), "a script gets the game's own value");
    }

    static void Main()
    {
        QuietSearch();
        CheckScriptFind();
        CheckLiveTypes();
        CheckScriptValue();
        Entry.Handle("{\"op\":\"set\",\"args\":{\"id\":\"t:" + typeof(Regression).AssemblyQualifiedName + "\",\"member\":\"Big\",\"value\":18446744073709551615}}");
        if (Big != ulong.MaxValue) throw new Exception("A large unsigned value arrived as " + Big);
        var culture = System.Globalization.CultureInfo.CurrentCulture;
        System.Globalization.CultureInfo.CurrentCulture = new System.Globalization.CultureInfo("de-DE");
        var shown = Row("t:" + typeof(Regression).AssemblyQualifiedName, "Money")["value"];
        if (Json.Write(shown) != "12.5") throw new Exception("A decimal reads as " + Json.Write(shown));
        foreach (var pair in new[] { new[] { "Spot", "1.5, 2, 3" }, new[] { "Tint", "1, 0.5, 0, 1" } })
        {
            var id = "t:" + typeof(Regression).AssemblyQualifiedName;
            var text = (string)Row(id, pair[0])["value"];
            if (text != pair[1]) throw new Exception(pair[0] + " reads as " + text);
            Explorer.Set(J.Obj("id", id, "member", pair[0], "value", text));
        }
        System.Globalization.CultureInfo.CurrentCulture = culture;
        Structs();
        Overloads();
        MenuRowRules();
        GodotMenuSteps();
        CursorSteps();
        var panel = new Godot.VBoxContainer();
        typeof(Entry).Assembly.GetType("Loathe.Bridge.GodotMenu").GetMethod("Dress", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static)
            .Invoke(null, new object[] { panel, J.Obj("look", Look(), "accent", "#FF8800") });
        Expect(panel.Panel.BgColor.R == 1f && panel.Panel.BgColor.A == 0.5f, "Godot: background color and opacity");
        Expect(panel.Theme.DefaultFontSize == 20 && panel.Theme.Colors["Label.font_color"].G == 1f && panel.Theme.Colors["TabBar.font_selected_color"].R == 1f, "Godot: text, accent, size");
        UnityMenuSteps();
        DiscoverRows();
        DumpTypes();
        Check("\"field\":\"Health\",\"type\":\"Int32\"", "ok");
        Check("\"field\":\"Health\",\"type\":\"String\"", "broken");
        Check("\"field\":\"Healt\",\"type\":\"Int32\"", "pending");
        foreach (var pair in new[] { "godMode|e", "GetMaxHp|SetMaxHp", "maxSpeed|minSpeed" })
            if (Unity.Closest(pair.Split('|')[0], new[] { pair.Split('|')[1] }) != null) throw new Exception("Guessed " + pair);
        Check("\"method\":\"Heal\",\"params\":2", "broken");
        Check("\"method\":\"Heall\",\"params\":2", "broken");
        var r = new System.Collections.Generic.Dictionary<string, object> {
            {"ns", "DotnetGame"}, {"class","Player"}, {"field","Health"},
            {"instance","static:DotnetGame.World::LocalPlayer"}
        };
        var root = Inspect("t:DotnetGame.World");
        string players = null;
        foreach (var row in root.GetProperty("sections")[0].GetProperty("members").EnumerateArray())
            if (row.GetProperty("name").GetString() == "Players") players = row.GetProperty("link").GetString();
        var items = Inspect(players).GetProperty("sections")[0].GetProperty("members");
        var second = Inspect(items[1].GetProperty("link").GetString()).GetProperty("instance").GetString();
        var selected = new System.Collections.Generic.Dictionary<string, object>(r);
        selected["instance"] = second;
        if (second != "static:DotnetGame.World::Players[1]" || !Refs.Write(selected, 65) ||
            DotnetGame.World.Players[1].Health != 65 || DotnetGame.World.Players[0].Health != 100)
            throw new Exception("Explorer lost the selected player");
        var discovered = new System.Collections.Generic.List<System.Collections.Generic.Dictionary<string, object>>();
        Discover.Nested(new[] { typeof(DotnetGame.World).GetField("Players") }, discovered);
        if (!discovered.Exists(h => (string)h["member"] == "Health" &&
            (string)((System.Collections.Generic.Dictionary<string,object>)h["ref"])["instance"] == second))
            throw new Exception("Discovery missed the second player");
        discovered.Clear();
        Discover.Nested(new[] { typeof(Regression).GetField("Run") }, discovered);
        var routes = discovered.ConvertAll(h => (string)((System.Collections.Generic.Dictionary<string,object>)h["ref"])["instance"]);
        if (!discovered.Exists(h => (string)h["member"] == "_gold")) throw new Exception("Discovery lost the gold");
        if (!discovered.Exists(h => (string)h["member"] == "_currentHp")) throw new Exception("Discovery missed the creature's health");
        if (discovered.Exists(h => (string)h["member"] == "_concurrencyLimit")) throw new Exception("Discovery took concurrency for a currency");
        if (routes.Exists(x => x.Contains("Units["))) throw new Exception("Discovery walked a whole list of units");
        var hero = new DotnetGame.Player();
        foreach (var field in new[] { "Heroes", "Party", "Teams" })
        {
            Heroes["a.b[]:\u96ea"] = hero;
            Party.Add(hero);
            Teams[7] = new() { hero };
            discovered.Clear();
            Discover.Nested(new[] { typeof(Regression).GetField(field) }, discovered);
            var health = discovered.Find(h => (string)h["member"] == "Health");
            if (health == null) throw new Exception("Missing collection " + field);
            var target = (System.Collections.Generic.Dictionary<string,object>)health["ref"];
            target["_seerOwner"] = Refs.Owner(target);
            if (!Refs.Write(target, 67) || hero.Health != 67) throw new Exception("Write failed " + field);
            Heroes.Clear(); Party.Clear(); Teams.Clear();
            Heroes["a.b[]:\u96ea"] = new DotnetGame.Player();
            Party.Add(new DotnetGame.Player());
            Teams[7] = new() { new DotnetGame.Player() };
            if (Refs.Write(target, 68)) throw new Exception("Retargeted " + field);
            target.Remove("_seerOwner");
            if (field == "Party" && Refs.Owner(target) != "") throw new Exception("Set position reused");
            Heroes.Clear(); Party.Clear(); Teams.Clear();
        }
        var nested = new System.Collections.Generic.Dictionary<string, object>(r);
        nested["instance"] = "static:Regression::Root.Players[only]";
        if (Refs.Owner(nested) != "") throw new Exception("Empty list resolved");
        Root.Players.Add(new DotnetGame.Player());
        if (!Refs.Write(nested, 71) || Root.Players[0].Health != 71) throw new Exception("Nested write failed");
        Root.Players.Add(new DotnetGame.Player());
        if (Refs.Owner(nested) != "" || Refs.Write(nested, 72)) throw new Exception("Ambiguous player resolved");
        nested["instance"] = "static:Regression::Root.Players[1]";
        if (!Refs.Write(nested, 72) || Root.Players[1].Health != 72 || Root.Players[0].Health != 71)
            throw new Exception("Second player selection failed");
        nested["_seerOwner"] = Refs.Owner(nested);
        Root.Players.Reverse();
        if (Refs.Write(nested, 73)) throw new Exception("Stale index write accepted");
        nested.Remove("_seerOwner");
        foreach (var index in new[] { "-1", "2", "", "999999999999" })
        {
            nested["instance"] = "static:Regression::Root.Players[" + index + "]";
            if (Refs.Owner(nested) != "") throw new Exception("Invalid index accepted");
        }
        var token = Refs.Owner(r);
        if (string.IsNullOrEmpty(token) || token != Refs.Owner(r)) throw new Exception("Missing stable owner");
        r["_seerOwner"] = token;
        if (!Refs.Write(r, 77)) throw new Exception("Current owner rejected");
        DotnetGame.World.LocalPlayer = null;
        if (Refs.Owner(r) != "" || Refs.Write(r, 44)) throw new Exception("Missing player accepted");
        DotnetGame.World.LocalPlayer = new DotnetGame.Player();
        if (token == Refs.Owner(r) || Refs.Write(r, 44) || DotnetGame.World.LocalPlayer.Health != 100)
            throw new Exception("Stale write reached a replacement player");
        r["_seerOwner"] = Refs.Owner(r);
        if (!Refs.Write(r, 55) || DotnetGame.World.LocalPlayer.Health != 55) throw new Exception("Rebind failed");
        // A null value (what the dashboard's NaN turns into) must not become 0.
        try { Refs.Write(r, null); throw new Exception("Null was written as a number"); }
        catch (ArgumentException) { }
        if (DotnetGame.World.LocalPlayer.Health != 55) throw new Exception("Null changed the value");
        typeof(Pump).GetField("installed", BindingFlags.NonPublic | BindingFlags.Static).SetValue(null, true);
        Pump.Tick();
        int count = 0;
        Task.Run(() => {
            try { Pump.Run(() => ++count); }
            catch (TimeoutException) { return; }
            throw new Exception("Expected a timeout");
        }).GetAwaiter().GetResult();
        Pump.Tick();
        if (count != 0) throw new Exception("Expired work ran on the next frame");
        GameThreadCallsBack();
        EnumChoices();
        WorldLists();
        CameraChoice();
        FieldSearch();
        WorldReads();
        GonePicture();
        UsedBySteps();
        Console.WriteLine("Passed binding, player replacement, stale write, queued timeout and game thread tests.");
    }
}

// A run held like a Godot C# deck builder's: the player's health is on a creature object.
class TestRun { public System.Collections.Generic.List<TestSeat> _players = new() { new TestSeat() }; }
class TestSeat
{
    public int _gold = 99;
    public int _concurrencyLimit = 4;
    public TestBody Creature { get; } = new();
    public System.Collections.Generic.List<TestBody> Units = new() { new TestBody(), new TestBody() };
}
class TestBody { public int _currentHp = 40; public int _maxHp = 80; }

// ---- Discover fixtures ----
public enum DiscoverMood { Calm = 0, Angry = 7 }
[Flags] public enum EnumBits { A = 1, B = 2 }
public enum EnumFull { V0, V1, V2, V3, V4, V5, V6, V7, V8, V9, V10, V11, V12, V13, V14, V15, V16, V17, V18, V19, V20, V21, V22, V23, V24, V25, V26, V27, V28, V29, V30, V31, V32, V33, V34, V35, V36, V37, V38, V39, V40, V41, V42, V43, V44, V45, V46, V47, V48, V49, V50, V51, V52, V53, V54, V55, V56, V57, V58, V59, V60, V61, V62, V63 }
public enum EnumMany { V0, V1, V2, V3, V4, V5, V6, V7, V8, V9, V10, V11, V12, V13, V14, V15, V16, V17, V18, V19, V20, V21, V22, V23, V24, V25, V26, V27, V28, V29, V30, V31, V32, V33, V34, V35, V36, V37, V38, V39, V40, V41, V42, V43, V44, V45, V46, V47, V48, V49, V50, V51, V52, V53, V54, V55, V56, V57, V58, V59, V60, V61, V62, V63, V64 }
public enum EnumWide : long { Huge = 1L << 40 }
public class DiscoverHero
{
    public static DiscoverHero Instance = new DiscoverHero();
    public string Said;
    public int Health = 5;
    public readonly int MaxHealth = 9;
    public const int BaseHealth = 1;
    public int Mana { get { return 3; } }
    public void GodMode(bool on, string who, DiscoverMood mood, float power) { Said = on + " " + who + " " + mood + " " + power.ToString(System.Globalization.CultureInfo.InvariantCulture); }
    public void Invincible() { }
    public void Noclip() { }
    public void Cheat(object thing) { }
    public void Debug(int a, int b, int c, int d, int e, int f, int g) { }
}
public class DiscoverGhost { public static DiscoverGhost Instance; public void Fly() { } }
public static class PlayerGravityLocked
{
    public static readonly float GravityA = 1, GravityB = 1, GravityC = 1, GravityD = 1, GravityE = 1, GravityF = 1,
        GravityG = 1, GravityH = 1, GravityI = 1, GravityJ = 1, GravityK = 1, GravityL = 1;
}
public static class Gravity { public static float GravityScale = 1; }

public class JumpDead
{
    public static JumpDead Instance;
    public float Jump_aa = 1, Jump_ab = 1, Jump_ac = 1, Jump_ad = 1, Jump_ae = 1, Jump_af = 1, Jump_ag = 1, Jump_ah = 1, Jump_ai = 1, Jump_aj = 1, Jump_ak = 1, Jump_al = 1, Jump_am = 1, Jump_an = 1, Jump_ao = 1, Jump_ba = 1, Jump_bb = 1, Jump_bc = 1, Jump_bd = 1, Jump_be = 1, Jump_bf = 1, Jump_bg = 1, Jump_bh = 1, Jump_bi = 1, Jump_bj = 1, Jump_bk = 1, Jump_bl = 1, Jump_bm = 1, Jump_bn = 1, Jump_bo = 1, Jump_ca = 1, Jump_cb = 1, Jump_cc = 1, Jump_cd = 1, Jump_ce = 1, Jump_cf = 1, Jump_cg = 1, Jump_ch = 1, Jump_ci = 1, Jump_cj = 1, Jump_ck = 1, Jump_cl = 1, Jump_cm = 1, Jump_cn = 1, Jump_co = 1;
}
public static class RunManager { public static bool HasRunEnded; public static float RunSpeed = 3; }
public class JumpLive { public float JumpExtraTallBoost = 2; }
public static class Shelf { public static JumpLive Kept = new JumpLive(); }  // a name Discover's object walk ignores

// ---- Dump fixtures ----
public enum DumpColor : byte { A = 4 }
public class DumpBase<T> { }
public class DumpThing : DumpBase<DumpThing>
{
    public const int Max = 5;
    public const string Greeting = "a\nb";
    public System.Collections.Generic.List<int>[] Buckets;
    public int Auto { get; set; }
    public event Action Changed;
    public DumpThing(int size) { Changed?.Invoke(); }
    public static DumpThing operator +(DumpThing a, DumpThing b) => a;
    public void Fill(System.Collections.Generic.List<int>[] buckets) { }
}
public enum DumpWide : long { Low = long.MinValue, High = long.MaxValue }
public enum DumpHuge : ulong { Max = ulong.MaxValue }
public interface IDumpThing<T> { T Get(); }
public delegate void DumpHandler<T>(T value);
public struct DumpPoint : IDumpThing<int> { public float X; public static int Count { get; private set; } public int Get() => 0; }
public class DumpOuter<T>
{
    public class Pair<U> { public T First; protected U Second; internal void Swap(ref T a, out U b) { b = default(U); } }
    public static event Action Reset;
    static void Raise() => Reset?.Invoke();
}

// ---- Used by fixtures ----
public class UsedBody
{
    public int Hp;
    public int Gold { get; set; }
    public void Hurt() { Hp -= 1; }
    public int Look() => Hp;
    public void Spend() { Gold -= 1; }
    public virtual void Die() { }
    public Action Later() => () => Hp = 0;
    public System.Collections.Generic.IEnumerable<int> Regen() { Hp = 1; yield return 1; }
    public async System.Threading.Tasks.Task Wait() { await System.Threading.Tasks.Task.Yield(); Hp = 5; }
    public static UsedBody Make() => new UsedBody();
}
public class UsedChild : UsedBody { public override void Die() { } public void Unused() { } }
public class UsedBox<T> { public T Item; public void Put(T item) { Item = item; } }
public class UsedCaller
{
    public void Kill(UsedBody body) => body.Die();
    public void Fill(UsedBox<int> box) => box.Put(3);
}

// The same full name as a type of .NET itself, as a game may have.
namespace System.Net { public class Cookie { } }

class ScriptTwin { }
