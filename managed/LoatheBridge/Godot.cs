// Reflection access to Godot 4's C# API (GodotSharp). Used when the bridge runs in a
// Godot C# game. Like Unity.cs, there is no compile time reference, so any Godot 4
// version works. Nodes get ids "gd:<instance id>", which survive the C# wrapper
// being recreated.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;

namespace Loathe.Bridge
{
    public static class GodotApi
    {
        public static Type GObject { get { return Unity.T("Godot.GodotObject"); } }
        public static Type Node { get { return Unity.T("Godot.Node"); } }
        public static bool Present { get { return GObject != null; } }

        public static bool IsObject(object o)
        {
            var t = GObject;
            return o != null && t != null && t.IsInstanceOfType(o);
        }

        public static bool IsNode(object o)
        {
            var t = Node;
            return o != null && t != null && t.IsInstanceOfType(o);
        }

        // Engine types live in GodotSharp. The explorer stops there so a script shows its own fields first.
        public static bool IsEngineType(Type t)
        {
            return t != null && t.Assembly.GetName().Name == "GodotSharp";
        }

        public static bool Alive(object o)
        {
            if (o == null) return false;
            try
            {
                var r = Unity.CallStatic(GObject, "IsInstanceValid", o);
                return r is bool && (bool)r;
            }
            catch { return false; }
        }

        public static string Id(object o)
        {
            return "gd:" + Convert.ToString(Unity.Call(o, "GetInstanceId"), CultureInfo.InvariantCulture);
        }

        public static object FromId(string id)
        {
            ulong n;
            if (!ulong.TryParse(id.Substring(3), NumberStyles.Integer, CultureInfo.InvariantCulture, out n)) return null;
            var o = Unity.CallStatic(GObject, "InstanceFromId", n);
            return Alive(o) ? o : null;
        }

        public static string Name(object o)
        {
            var n = Unity.Get(o, "Name");
            string s = n != null ? n.ToString() : "";
            return s.Length > 0 ? s : o.GetType().Name;
        }

        public static object Tree()
        {
            return Unity.CallStatic(Unity.T("Godot.Engine"), "GetMainLoop");
        }

        public static object Root()
        {
            var tree = Tree();
            return tree != null ? Unity.Get(tree, "Root") : null;
        }

        public static int ChildCount(object node)
        {
            var r = Unity.Call(node, "GetChildCount", false);
            return r is int ? (int)r : 0;
        }

        public static List<object> Children(object node)
        {
            var list = new List<object>();
            int n = ChildCount(node);
            for (int i = 0; i < n; i++)
            {
                var c = Unity.Call(node, "GetChild", i, false);
                if (c != null) list.Add(c);
            }
            return list;
        }

        public static string Path(object node)
        {
            var p = Unity.Call(node, "GetPath");
            return p != null ? p.ToString() : Name(node);
        }

        // Visible for CanvasItem and Node3D, true for plain nodes.
        public static bool Visible(object node)
        {
            var p = node.GetType().GetProperty("Visible", BindingFlags.Public | BindingFlags.Instance);
            if (p == null) return true;
            try { var v = p.GetValue(node, null); return !(v is bool) || (bool)v; }
            catch { return true; }
        }

        // Every node of type t in the scene tree, up to limit.
        public static List<object> FindAll(Type t, int limit)
        {
            var found = new List<object>();
            var root = Root();
            if (root == null) return found;
            var stack = new Stack<object>();
            stack.Push(root);
            int visited = 0;
            while (stack.Count > 0 && visited++ < 50000 && found.Count < limit)
            {
                var n = stack.Pop();
                if (t.IsInstanceOfType(n)) found.Add(n);
                foreach (var c in Children(n)) stack.Push(c);
            }
            return found;
        }

        // Runs Pump.Tick every frame through SceneTree.ProcessFrame.
        public static bool HookFrames(MethodInfo tick)
        {
            var tree = Tree();
            var ev = tree != null ? tree.GetType().GetEvent("ProcessFrame") : null;
            if (ev == null) return false;
            ev.AddEventHandler(tree, Delegate.CreateDelegate(ev.EventHandlerType, tick));
            return true;
        }

        // A project setting as text, such as application/config/name.
        public static string Setting(string name)
        {
            var ps = Unity.T("Godot.ProjectSettings");
            if (ps == null) return "";
            foreach (var m in ps.GetMethods(BindingFlags.Public | BindingFlags.Static))
            {
                if (m.Name != "GetSetting" || m.IsGenericMethod) continue;
                var p = m.GetParameters();
                if (p.Length < 1) continue;
                object key = p[0].ParameterType == typeof(string) ? (object)name : Activator.CreateInstance(p[0].ParameterType, name);
                var args = new object[p.Length];
                args[0] = key;
                for (int i = 1; i < p.Length; i++) args[i] = p[i].HasDefaultValue && p[i].DefaultValue != null ? p[i].DefaultValue : (p[i].ParameterType.IsValueType ? Activator.CreateInstance(p[i].ParameterType) : null);
                try
                {
                    var v = m.Invoke(null, args);
                    var s = v != null ? v.ToString() : "";
                    return s == "<null>" || s == "Nil" ? "" : s;
                }
                catch { return ""; }
            }
            return "";
        }
    }
}
