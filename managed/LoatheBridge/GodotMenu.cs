#if SEER_DOTNET
using System;
using System.Collections.Generic;
using System.Reflection;
using Map = System.Collections.Generic.Dictionary<string, object>;

namespace Loathe.Bridge
{
    // Use the root viewport so scene changes and rendering drivers are independent of the UI.
    internal static class GodotMenu
    {
        static object layer, hint, panel;
        static readonly List<object> Actions = new List<object>();

        public static object Poll()
        {
            lock (Actions)
            {
                var batch = Actions.ToArray();
                Actions.Clear();
                return J.Obj("actions", new List<object>(batch));
            }
        }

        static void Set(object node, string key, object value)
        {
            var p = node.GetType().GetProperty(key);
            p.SetValue(node, p.PropertyType.IsEnum ? Enum.ToObject(p.PropertyType, value) : value, null);
        }

        static object Vector(float x, float y)
        {
            return Activator.CreateInstance(Unity.T("Godot.Vector2"), x, y);
        }

        static object Add(object parent, string type, string text = null)
        {
            var node = Activator.CreateInstance(Unity.T("Godot." + type));
            if (text != null) Set(node, "Text", text);
            parent.GetType().GetMethod("AddChild").Invoke(parent, new object[] { node, false, Type.Missing });
            return node;
        }

        static void Button(object parent, string text, params object[] args)
        {
            var button = Add(parent, "Button", text);
            Action pressed = () => { lock (Actions) Actions.Add(J.Obj(args)); };
            button.GetType().GetEvent("Pressed").AddEventHandler(button, pressed);
        }

        static void Item(object box, Map item)
        {
            string type = J.Str(item, "type"), text = J.Str(item, "text"), id = J.Str(item, "id");
            if (type == "separator") { Add(box, "HSeparator"); return; }
            if (type == "text" || type == "header") { Add(box, "Label", text); return; }
            if (!J.Bool(item, "available", true))
            {
                Add(box, "Label", text + " (" + J.Str(item, "reason", "unavailable") + ")");
                return;
            }
            var row = Add(box, "HBoxContainer");
            string style = J.Str(item, "style");
            bool on = J.Bool(item, "enabled");
            if (J.Bool(item, "isAction") || style == "button")
                Button(row, text, "op", "trigger", "id", id);
            else Button(row, (on ? "[on] " : "[off] ") + text, "op", "enabled", "id", id, "on", !on);
            if (J.Bool(item, "hasValue") && style != "toggle-only")
            {
                double v = J.Dbl(item, "value"), step = J.Dbl(item, "step", 1);
                Button(row, "-", "op", "value", "id", id, "value", Math.Max(J.Dbl(item, "min"), v - step));
                Add(row, "Label", v.ToString("0.###", System.Globalization.CultureInfo.InvariantCulture));
                Button(row, "+", "op", "value", "id", id, "value", Math.Min(J.Dbl(item, "max", 100), v + step));
            }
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
                layer = Add(root, "CanvasLayer");
                // Keep status above launcher canvases at 1000 and below embedded windows.
                Set(layer, "Layer", 1023);
                hint = Add(layer, "PanelContainer");
                Set(hint, "Position", Vector(10, 10));
                Set(hint, "MouseFilter", 2);
                Set(Add(hint, "Label", ""), "MouseFilter", 2);
            }
            Set(hint, "Visible", show);
            if (show) Set(Unity.Call(hint, "GetChild", 0, false), "Text", "  " + J.Str(status, "text") + "   " + J.Str(status, "tip") + "  ");
            if (panel != null)
            {
                Set(panel, "Visible", false);
                Unity.Call(panel, "QueueFree");
                panel = null;
            }
            if (open)
            {
                panel = Add(layer, "PanelContainer");
                Set(panel, "Position", Vector(12, 60));
                var outer = Add(panel, "VBoxContainer");
                Button(outer, J.Str(menu, "title", "Seer") + "   [Close]", "op", "close");
                var scroll = Add(outer, "ScrollContainer");
                Set(scroll, "CustomMinimumSize", Vector((float)J.Num(menu, "width", 380), 350));
                var box = Add(scroll, "VBoxContainer");
                if (menu.ContainsKey("tabs")) foreach (Map tab in (List<object>)menu["tabs"])
                {
                    Add(box, "Label", J.Str(tab, "name"));
                    if (tab.ContainsKey("items")) foreach (Map item in (List<object>)tab["items"]) Item(box, item);
                }
                Add(box, "Label", J.Str(menu, "credit"));
            }
            return J.Obj("driver", Driver(), "installed", true, "hintVisible", Unity.Call(hint, "IsVisibleInTree"),
                         "menuVisible", open && (bool)Unity.Call(panel, "IsVisibleInTree"));
        }
    }
}
#endif
