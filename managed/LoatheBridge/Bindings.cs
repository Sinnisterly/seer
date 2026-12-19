// The "unity" section of mod_offsets.json: checks that every bound class and
// member still exists, heals simple renames, and gives user features a way to
// read, write, call or skip a bound member.
using System;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;

namespace Loathe.Bridge
{
    public static class Bindings
    {
        // entry: {"assembly":"Assembly-CSharp","ns":"","class":"PlayerHealth","field|property|method":"current","type":"Single"}
        public static Type FindType(Dictionary<string, object> e)
        {
            string asm = J.Str(e, "assembly"), ns = J.Str(e, "ns"), cls = J.Str(e, "class");
            string full = ns.Length > 0 ? ns + "." + cls : cls;
            foreach (var a in AppDomain.CurrentDomain.GetAssemblies())
            {
                if (asm.Length > 0 && a.GetName().Name != asm) continue;
                Type t = null;
                try { t = a.GetType(full, false); } catch { }
                if (t != null) return t;
            }
            return null;
        }

        public static string Kind(Dictionary<string, object> e)
        {
            return J.Has(e, "field") ? "field" : J.Has(e, "property") ? "property" : "method";
        }

        static List<string> Names(Type t, string kind, string type)
        {
            var list = new List<string>();
            for (var b = t; b != null && b != typeof(object); b = b.BaseType)
            {
                if (kind == "field")
                    foreach (var f in b.GetFields(Unity.All)) { if (type == "" || f.FieldType.Name == type) list.Add(f.Name); }
                else if (kind == "property")
                    foreach (var p in b.GetProperties(Unity.All)) { if (type == "" || p.PropertyType.Name == type) list.Add(p.Name); }
                else
                    foreach (var m in b.GetMethods(Unity.All)) list.Add(m.Name);
            }
            return list;
        }

        public static MemberInfo Member(Type t, string kind, string name, int pars = -1)
        {
            for (var b = t; b != null; b = b.BaseType)
            {
                if (kind == "field") { var f = b.GetField(name, Unity.All); if (f != null) return f; }
                else if (kind == "property") { var p = b.GetProperty(name, Unity.All); if (p != null) return p; }
                else
                    foreach (var m in b.GetMethods(Unity.All))
                        if (m.Name == name && !m.IsGenericMethod && (pars < 0 || m.GetParameters().Length == pars)) return m;
            }
            return null;
        }

        public static object Check(Dictionary<string, object> bindings, bool auto)
        {
            var results = new List<object>();
            foreach (var kv in bindings)
            {
                var e = kv.Value as Dictionary<string, object>;
                if (e == null) continue;
                var r = J.Obj("name", kv.Key, "status", "broken");
                results.Add(r);
                var t = FindType(e);
                if (t == null) { r["reason"] = "class " + J.Str(e, "class") + " not found"; continue; }
                string kind = Kind(e), want = J.Str(e, kind);
                var m = Member(t, kind, want, (int)J.Num(e, "params", -1));
                var entry = new Dictionary<string, object>(e);
                if (m != null)
                {
                    r["status"] = "ok";
                    r["via"] = "reflection";
                }
                else
                {
                    string guess = Unity.Closest(want, Names(t, kind, J.Str(e, "type")));
                    if (guess == null) { r["reason"] = want + " not found on " + t.FullName; continue; }
                    m = Member(t, kind, guess);
                    r["status"] = auto ? "healed" : "pending";
                    r["reason"] = "renamed: " + want + " -> " + guess;
                    r["via"] = "closest name";
                    r["candidates"] = new List<object> { J.Obj("note", r["reason"]) };
                    entry[kind] = guess;
                }
                r["entry"] = entry;
                r["extra"] = J.Obj("kind", kind, "type", TypeName(m), "class", t.FullName);
            }
            return J.Obj("targets", results);
        }

        static string TypeName(MemberInfo m)
        {
            var f = m as FieldInfo;
            if (f != null) return f.FieldType.Name;
            var p = m as PropertyInfo;
            if (p != null) return p.PropertyType.Name;
            var mi = m as MethodInfo;
            return mi != null ? mi.ReturnType.Name : "";
        }

        public static object Layouts(Dictionary<string, object> bindings)
        {
            var outp = new Dictionary<string, object>();
            foreach (var kv in bindings)
            {
                var e = kv.Value as Dictionary<string, object>;
                var t = e != null ? FindType(e) : null;
                if (t == null || outp.ContainsKey(t.FullName)) continue;
                var members = new List<object>();
                foreach (var f in t.GetFields(Unity.All)) members.Add(J.Obj("name", f.Name, "type", f.FieldType.Name, "kind", "field"));
                foreach (var p in t.GetProperties(Unity.All)) members.Add(J.Obj("name", p.Name, "type", p.PropertyType.Name, "kind", "property"));
                foreach (var m in t.GetMethods(Unity.All)) members.Add(J.Obj("name", m.Name, "type", m.ReturnType.Name, "kind", "method", "params", m.GetParameters().Length));
                outp[t.FullName] = members;
            }
            return outp;
        }
    }

    // ref: a binding entry plus "instance": "first" (default), "static" or "path:Root/Child".
    public static class Refs
    {
        static readonly Dictionary<Type, WeakReference> Cache = new Dictionary<Type, WeakReference>();

        static object Instance(Type t, Dictionary<string, object> r)
        {
            string how = J.Str(r, "instance", "first");
            if (how == "static") return null;
            // "static:m_localPlayer": a static member that holds the object to use (local player, singleton).
            if (how.StartsWith("static:"))
            {
                string n = how.Substring(7);
                for (var b = t; b != null; b = b.BaseType)
                {
                    var f = b.GetField(n, Unity.All);
                    if (f != null && f.IsStatic) { var v = f.GetValue(null); return Unity.IsUnityObject(v) && !Unity.Alive(v) ? null : v; }
                    var p = b.GetProperty(n, Unity.All);
                    var g = p != null ? p.GetGetMethod(true) : null;
                    if (g != null && g.IsStatic) { var v = p.GetValue(null, null); return Unity.IsUnityObject(v) && !Unity.Alive(v) ? null : v; }
                }
                return null;
            }
            if (how.StartsWith("path:"))
            {
                var go = Unity.CallStatic(Unity.GameObject, "Find", how.Substring(5));
                if (!Unity.Alive(go)) return null;
                return Unity.Component != null && Unity.Component.IsAssignableFrom(t) ? Unity.Call(go, "GetComponent", t) : go;
            }
            WeakReference w;
            if (Cache.TryGetValue(t, out w) && w.Target != null && Unity.Alive(w.Target)) return w.Target;
            if (Unity.UObject == null || !Unity.UObject.IsAssignableFrom(t)) return null;
            var o = Unity.FindFirst(t);
            if (!Unity.Alive(o)) return null;
            Cache[t] = new WeakReference(o);
            return o;
        }

        static bool Static(MemberInfo m)
        {
            var f = m as FieldInfo;
            if (f != null) return f.IsStatic;
            var p = m as PropertyInfo;
            if (p != null) return (p.GetGetMethod(true) ?? p.GetSetMethod(true)).IsStatic;
            var mi = m as MethodInfo;
            return mi != null && mi.IsStatic;
        }

        static bool Target(Dictionary<string, object> r, out MemberInfo m, out object inst)
        {
            m = null;
            inst = null;
            var t = Bindings.FindType(r);
            if (t == null) return false;
            m = Bindings.Member(t, Bindings.Kind(r), J.Str(r, Bindings.Kind(r)), (int)J.Num(r, "params", -1));
            if (m == null) return false;
            if (Static(m)) return true;
            inst = Instance(t, r);
            return inst != null;
        }

        public static object Read(Dictionary<string, object> r)
        {
            MemberInfo m;
            object inst;
            if (!Target(r, out m, out inst)) return null;
            var f = m as FieldInfo;
            if (f != null) return Explorer.Describe(f.GetValue(inst));
            var p = m as PropertyInfo;
            return p != null ? Explorer.Describe(p.GetValue(inst, null)) : null;
        }

        public static bool Write(Dictionary<string, object> r, object value)
        {
            MemberInfo m;
            object inst;
            if (!Target(r, out m, out inst)) return false;
            var f = m as FieldInfo;
            if (f != null) { f.SetValue(inst, Unity.Convert(value, f.FieldType)); return true; }
            var p = m as PropertyInfo;
            if (p != null && p.GetSetMethod(true) != null) { p.SetValue(inst, Unity.Convert(value, p.PropertyType), null); return true; }
            return false;
        }

        public static object Call(Dictionary<string, object> r)
        {
            MemberInfo m;
            object inst;
            if (!Target(r, out m, out inst)) return null;
            var mi = m as MethodInfo;
            if (mi == null || mi.GetParameters().Length != 0) return null;
            return Explorer.Describe(mi.Invoke(inst, null));
        }
    }

    // Skipping a method: a Harmony prefix that returns false while the feature is on.
    public static class Skips
    {
        static readonly HashSet<MethodBase> Active = new HashSet<MethodBase>();
        static readonly HashSet<MethodBase> Patched = new HashSet<MethodBase>();
        static object harmony;

        public static bool Set(Dictionary<string, object> r, bool on)
        {
            var t = Bindings.FindType(r);
            var m = t != null ? Bindings.Member(t, "method", J.Str(r, "method"), (int)J.Num(r, "params", -1)) as MethodBase : null;
            if (m == null) return false;
            lock (Active)
            {
                if (!on) { Active.Remove(m); return true; }
                Active.Add(m);
            }
            if (Patched.Contains(m)) return true;
            try
            {
                Patch(m);
                Patched.Add(m);
                return true;
            }
            catch (Exception)
            {
                lock (Active) Active.Remove(m);
                return false;  // Harmony missing or the method can not be patched
            }
        }

        // Separate method so a missing 0Harmony only fails here, not when the class loads.
        static void Patch(MethodBase m)
        {
            if (harmony == null) harmony = new Harmony("loathe.bridge.skips");
            ((Harmony)harmony).Patch(m, prefix: new HarmonyMethod(typeof(Skips).GetMethod("Prefix", BindingFlags.Static | BindingFlags.NonPublic)));
        }

        static bool Prefix(MethodBase __originalMethod)
        {
            lock (Active) return !Active.Contains(__originalMethod);
        }
    }
}
