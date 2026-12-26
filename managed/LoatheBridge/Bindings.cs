// The "unity" section of mod_offsets.json: checks that every bound class and
// member still exists, suggests simple renames, and gives user features a way to
// read, write, call or skip a bound member.
using System;
using System.Collections.Generic;
using System.Reflection;
#if !SEER_DOTNET
using HarmonyLib;
#endif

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

        // signature lists parameter types, each optionally followed by a name, and picks between overloads.
        static bool Takes(MethodInfo m, int pars, List<object> signature)
        {
            var ps = m.GetParameters();
            if (signature == null) return pars < 0 || ps.Length == pars;
            if (ps.Length != signature.Count) return false;
            for (int i = 0; i < ps.Length; i++)
            {
                string want = signature[i] as string ?? "";
                if (!Names(ps[i].ParameterType, want, false) && !Names(ps[i].ParameterType, want, true)) return false;
            }
            return true;
        }

        static bool Names(Type t, string want, bool saved)
        {
            string type = Unity.Friendly(t, saved);
            return want == type || want.StartsWith(type + " ", StringComparison.Ordinal);
        }

        public static List<object> Signature(Dictionary<string, object> d)
        {
            object v;
            return d.TryGetValue("signature", out v) ? v as List<object> : null;
        }

        public static MemberInfo Member(Type t, string kind, string name, int pars = -1, List<object> signature = null)
        {
            for (var b = t; b != null; b = b.BaseType)
            {
                if (kind == "field") { var f = b.GetField(name, Unity.All); if (f != null) return f; }
                else if (kind == "property") { var p = b.GetProperty(name, Unity.All); if (p != null) return p; }
                else
                    foreach (var m in b.GetMethods(Unity.All))
                        if (m.Name == name && !m.IsGenericMethod && Takes(m, pars, signature)) return m;
            }
            return null;
        }

        public static object Check(Dictionary<string, object> bindings)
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
                var m = Member(t, kind, want, (int)J.Num(e, "params", -1), Signature(e));
                string expected = J.Str(e, "type");
                if (m != null && expected.Length != 0 && TypeName(m) != expected)
                {
                    r["reason"] = "Expected " + expected + ", found " + TypeName(m);
                    continue;
                }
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
                    m = Member(t, kind, guess, (int)J.Num(e, "params", -1), Signature(e));
                    if (m == null || guess == want || (expected.Length != 0 && TypeName(m) != expected))
                    {
                        r["reason"] = "No compatible signature for " + want;
                        continue;
                    }
                    r["status"] = "pending";  // a similar name is one clue, so the user decides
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

    // One step on the way to a value: a member of Owner, or an [item] of a collection.
    // A struct comes out of its owner as a copy, so a change has to be stored back step by step.
    internal sealed class Slot
    {
        public readonly object Owner;  // null for a static member
        public readonly Type Type;
        public readonly string Name;
        public object Value;

        public Slot(object owner, Type type, string name) { Owner = owner; Type = type; Name = name; }

        BindingFlags Flags { get { return BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly |
            (Owner == null ? BindingFlags.Static : BindingFlags.Instance); } }

        public object Get()
        {
            if (Name[0] == '[') return Value = Refs.SelectItem(Owner, Name);
            for (var b = Type; b != null; b = b.BaseType)
            {
                var f = b.GetField(Name, Flags);
                if (f != null) return Value = f.GetValue(Owner);
                var p = b.GetProperty(Name, Flags);
                if (p == null) continue;
                if (p.GetIndexParameters().Length != 0 || p.GetGetMethod(true) == null) return null;
                return Value = p.GetValue(Owner, null);
            }
            return null;
        }

        void Store()
        {
            if (Name[0] == '[')
            {
                var map = Owner as System.Collections.IDictionary;
                if (map != null)
                {
                    foreach (System.Collections.DictionaryEntry entry in map)
                        if (Refs.KeySegment(entry.Key) == Name) { map[entry.Key] = Value; return; }
                }
                var list = Owner as System.Collections.IList;
                if (list != null) { list[Name == "[only]" ? 0 : int.Parse(Name.Substring(1, Name.Length - 2), System.Globalization.CultureInfo.InvariantCulture)] = Value; return; }
            }
            else
                for (var b = Type; b != null; b = b.BaseType)
                {
                    var f = b.GetField(Name, Flags);
                    if (f != null) { f.SetValue(Owner, Value); return; }
                    var p = b.GetProperty(Name, Flags);
                    if (p == null) continue;
                    if (p.GetSetMethod(true) != null) { p.SetValue(Owner, Value, null); return; }
                    f = b.GetField("<" + Name + ">k__BackingField", Flags);
                    if (f != null) { f.SetValue(Owner, Value); return; }
                    break;
                }
            throw new InvalidOperationException("the game only hands out copies of " + Name + ", so this change can not be stored");
        }

        // Stores changed structs outward until a reference type holds the change.
        public static void Commit(List<Slot> slots)
        {
            for (int i = slots.Count - 1; i >= 0 && slots[i].Value.GetType().IsValueType; i--) slots[i].Store();
        }
    }

    // ref: a binding entry plus "instance": "first" (default), "static" or "path:Root/Child".
    public static class Refs
    {
        static readonly Dictionary<Type, WeakReference> Cache = new Dictionary<Type, WeakReference>();
        static readonly Dictionary<Type, string> HowCache = new Dictionary<Type, string>();

        // static:Game.Manager::Instance.State.Players[only].Combat
        // Resolve each time. A cached player or an arbitrary first player is unsafe.
        static readonly string SetSession = Guid.NewGuid().ToString("N");
        internal static bool Keyed(Type type)
        {
            if (!type.IsGenericType) return false;
            var def = type.GetGenericTypeDefinition();
            return def == typeof(Dictionary<,>) || def == typeof(HashSet<>);
        }

        // Never persist an enumeration position. Map keys survive reordering and set identities expire on restart.
        internal static IEnumerable<KeyValuePair<string, object>> Entries(object collection, int limit)
        {
            var map = collection as System.Collections.IDictionary;
            if (map != null)
            {
                foreach (System.Collections.DictionaryEntry entry in map)
                {
                    if (limit-- <= 0) yield break;
                    var key = entry.Key;
                    if (key == null) continue;
                    var type = key.GetType();
                    if (!(key is string || key is Guid || type.IsEnum || type.IsPrimitive)) continue;
                    var segment = KeySegment(key);
                    if (segment != null) yield return new KeyValuePair<string, object>(segment, entry.Value);
                }
            }
            else foreach (object item in (System.Collections.IEnumerable)collection)
            {
                if (limit-- <= 0) yield break;
                if (item != null && !item.GetType().IsValueType)
                    yield return new KeyValuePair<string, object>("[set:" + SetSession + ":" + Token(item) + "]", item);
            }
        }

        internal static string KeySegment(object key)
        {
            var type = key.GetType();
            var text = Convert.ToString(key, System.Globalization.CultureInfo.InvariantCulture);
            if (text.Length > 256 || key is float || key is double) return null;
            var raw = type.FullName + ":" + text;
            return "[key:" + Convert.ToBase64String(System.Text.Encoding.Unicode.GetBytes(raw)) + "]";
        }

        internal static object SelectItem(object value, string suffix)
        {
            if (value == null) return null;
            if (Keyed(value.GetType()))
            {
                foreach (var entry in Entries(value, 4096))
                    if (entry.Key == suffix) return entry.Value;
                return null;
            }
            var list = value as System.Collections.IList;
            if (list == null || suffix.Length < 3) return null;
            if (suffix == "[only]") return list.Count == 1 ? list[0] : null;
            int index;
            if (!int.TryParse(suffix.Substring(1, suffix.Length - 2), System.Globalization.NumberStyles.None,
                System.Globalization.CultureInfo.InvariantCulture, out index) || index >= list.Count) return null;
            return list[index];
        }

        static object Follow(Type root, string path, Type expected, List<Slot> slots)
        {
            var parts = path.Split('.');
            if (parts.Length > 12) return null;
            object current = null;
            foreach (var part in parts)
            {
                int bracket = part.IndexOf('[');
                var name = bracket >= 0 ? part.Substring(0, bracket) : part;
                if (name.Length == 0) return null;
                var slot = new Slot(current, current == null ? root : current.GetType(), name);
                object next = slot.Get();
                slots.Add(slot);
                for (int depth = 0; bracket >= 0; depth++)
                {
                    int end = part.IndexOf(']', bracket);
                    if (depth >= 9 || end < 0 || part[bracket] != '[' || next == null) return null;
                    slot = new Slot(next, next.GetType(), part.Substring(bracket, end - bracket + 1));
                    next = slot.Get();
                    slots.Add(slot);
                    bracket = end + 1 == part.Length ? -1 : end + 1;
                }
                if (next == null || (Unity.IsUnityObject(next) && !Unity.Alive(next))) return null;
                current = next;
            }
            return expected.IsInstanceOfType(current) ? current : null;
        }

        public static object Instance(Type t, Dictionary<string, object> r) { return Instance(t, r, new List<Slot>()); }

        // slots receives the steps of a static: path, which a struct needs to be written back.
        static object Instance(Type t, Dictionary<string, object> r, List<Slot> slots)
        {
            string how = J.Str(r, "instance", "first");
            if (how == "static") return null;
            // "object:<key>": one object picked from a list.
            if (how.StartsWith("object:"))
            {
                long key;
                var picked = long.TryParse(how.Substring(7), out key) ? World.FromKey(key) : null;
                return picked != null && t.IsInstanceOfType(picked) ? picked : null;
            }
            // "static:m_localPlayer": a static member that holds the object to use (local player, singleton).
            if (how.StartsWith("static:"))
            {
                var expected = t;
                string n = how.Substring(7);
                int sep = n.IndexOf("::", StringComparison.Ordinal);
                if (sep > 0)
                {
                    var sub = Unity.ByName(n.Substring(0, sep));
                    if (sub == null) return null;
                    t = sub;
                    n = n.Substring(sep + 2);
                }
                return Follow(t, n, expected, slots);
            }
            if (how.StartsWith("path:"))
            {
                var go = Unity.CallStatic(Unity.GameObject, "Find", how.Substring(5));
                if (!Unity.Alive(go)) return null;
                return Unity.Component != null && Unity.Component.IsAssignableFrom(t) ? Unity.Call(go, "GetComponent", t) : go;
            }
            // "first": prefer the game's own singleton (Player.m_localPlayer) over whichever object Unity finds first.
            string auto;
            lock (HowCache)
                if (!HowCache.TryGetValue(t, out auto))
                {
                    try { auto = Discover.InstanceHow(t); } catch { auto = null; }
                    HowCache[t] = auto;
                }
            if (auto != null && auto.StartsWith("static:"))
            {
                var single = Instance(t, new Dictionary<string, object> { { "instance", auto } }, slots);
                if (single != null) return single;
                slots.Clear();
            }
            WeakReference w;
            if (Cache.TryGetValue(t, out w) && w.Target != null && Unity.Alive(w.Target)) return w.Target;
            if (!Unity.Findable(t)) return null;
            var o = Unity.FindFirst(t);
            if (!Unity.Alive(o)) return null;
            Cache[t] = new WeakReference(o);
            return o;
        }

        // Tokens do not root the player and are never written to feature files.
        sealed class Identity
        {
            static long next;
            public readonly string Token = System.Threading.Interlocked.Increment(ref next).ToString();
        }
        static readonly System.Runtime.CompilerServices.ConditionalWeakTable<object, Identity> Owners =
            new System.Runtime.CompilerServices.ConditionalWeakTable<object, Identity>();
        static string Token(object instance)
        {
            return instance == null ? "" : Owners.GetValue(instance, _ => new Identity()).Token;
        }

        public static string Owner(Dictionary<string, object> r)
        {
            var t = Bindings.FindType(r);
            if (t == null) return "";
            bool accessor = J.Has(r, "getter");
            string kind = accessor ? "method" : Bindings.Kind(r);
            var m = Bindings.Member(t, kind, J.Str(r, accessor ? "getter" : kind),
                accessor ? 0 : (int)J.Num(r, "params", -1), accessor ? null : Bindings.Signature(r));
            if (m == null) return "";
            if (Static(m)) return "static";
            var slots = new List<Slot>();
            return Token(Instance(t, r, slots), slots);
        }

        // A struct has no identity of its own (each read is a new copy), so it is
        // named by the object that holds it and the way from there.
        static string Token(object instance, List<Slot> slots)
        {
            if (instance == null || !instance.GetType().IsValueType) return Token(instance);
            var tail = "";
            for (int i = slots.Count - 1; i >= 0; i--)
            {
                tail = "/" + slots[i].Name + tail;
                var holder = slots[i].Owner;
                if (holder == null) return "static" + tail;
                if (!holder.GetType().IsValueType) return Token(holder) + tail;
            }
            return "";
        }

        static bool Matches(Dictionary<string, object> r, object inst, List<Slot> slots)
        {
            string expected = J.Str(r, "_seerOwner");
            return string.IsNullOrEmpty(expected) || expected == Token(inst, slots);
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

        static bool Target(Dictionary<string, object> r, out MemberInfo m, out object inst, List<Slot> slots)
        {
            m = null;
            inst = null;
            var t = Bindings.FindType(r);
            if (t == null) return false;
            m = Bindings.Member(t, Bindings.Kind(r), J.Str(r, Bindings.Kind(r)), (int)J.Num(r, "params", -1), Bindings.Signature(r));
            if (m == null) return false;
            if (Static(m)) return true;
            inst = Instance(t, r, slots);
            return inst != null && Matches(r, inst, slots);
        }

        // A value reached through a getter and setter pair, like GetHealth() and SetHealth(float).
        // Games often keep the real value somewhere a field does not show (Valheim keeps health in
        // network data), so these read and write what the game itself uses.
        static bool Accessor(Dictionary<string, object> r, out MethodInfo get, out MethodInfo set, out object inst, List<Slot> slots)
        {
            get = set = null;
            inst = null;
            var t = Bindings.FindType(r);
            if (t == null) throw new ArgumentException("class " + J.Str(r, "class") + " was not found");
            get = Bindings.Member(t, "method", J.Str(r, "getter"), 0) as MethodInfo;
            set = J.Has(r, "setter") ? Bindings.Member(t, "method", J.Str(r, "setter"), 1) as MethodInfo : null;
            if (get == null) throw new ArgumentException(J.Str(r, "getter") + " was not found on " + t.Name);
            if (get.IsStatic) return true;
            inst = Instance(t, r, slots);
            return inst != null && Matches(r, inst, slots);
        }

        public static object Read(Dictionary<string, object> r)
        {
            MemberInfo m;
            object inst;
            if (J.Has(r, "getter"))
            {
                MethodInfo get, set;
                if (!Accessor(r, out get, out set, out inst, new List<Slot>())) return null;
                return Explorer.Describe(get.Invoke(inst, null));
            }
            if (!Target(r, out m, out inst, new List<Slot>())) return null;
            var f = m as FieldInfo;
            if (f != null) return Explorer.Describe(f.GetValue(inst));
            var p = m as PropertyInfo;
            return p != null ? Explorer.Describe(p.GetValue(inst, null)) : null;
        }

        public static bool Write(Dictionary<string, object> r, object value)
        {
            MemberInfo m;
            object inst;
            var slots = new List<Slot>();
            if (J.Has(r, "getter"))
            {
                MethodInfo get, set;
                if (!Accessor(r, out get, out set, out inst, slots) || set == null) return false;
                set.Invoke(inst, new[] { Unity.Convert(value, set.GetParameters()[0].ParameterType) });
            }
            else
            {
                if (!Target(r, out m, out inst, slots)) return false;
                var f = m as FieldInfo;
                var p = m as PropertyInfo;
                if (f != null) f.SetValue(inst, Unity.Convert(value, f.FieldType));
                else if (p != null && p.GetSetMethod(true) != null) p.SetValue(inst, Unity.Convert(value, p.PropertyType), null);
                else return false;
            }
            Slot.Commit(slots);
            return true;
        }

        // Calls a method with simple arguments (numbers, true or false, text). Says why when it cannot.
        public static object Call(Dictionary<string, object> r, List<object> args)
        {
            var t = Bindings.FindType(r);
            if (t == null) throw new ArgumentException("class " + J.Str(r, "class") + " was not found");
            int n = args != null ? args.Count : 0;
            var mi = Bindings.Member(t, "method", J.Str(r, "method"), (int)J.Num(r, "params", n), Bindings.Signature(r)) as MethodInfo;
            if (mi == null) throw new ArgumentException(J.Str(r, "method") + " was not found on " + t.Name);
            var ps = mi.GetParameters();
            if (ps.Length != n) throw new ArgumentException(mi.Name + " needs " + ps.Length + " value" + (ps.Length == 1 ? "" : "s"));
            object inst = null;
            var slots = new List<Slot>();
            if (!mi.IsStatic)
            {
                inst = Instance(t, r, slots);
                if (inst == null || !Matches(r, inst, slots)) throw new InvalidOperationException("there is no live " + t.Name + " yet. Load into the game world first.");
            }
            var conv = new object[n];
            for (int i = 0; i < n; i++) conv[i] = Unity.Convert(args[i], ps[i].ParameterType);
            return Explorer.Describe(Invoke(mi, inst, conv, slots));
        }

        // A method may change the struct it runs on. Store it back only if it did.
        internal static object Invoke(MethodInfo mi, object inst, object[] args, List<Slot> slots)
        {
            var before = System.Runtime.CompilerServices.RuntimeHelpers.GetObjectValue(inst);
            var result = mi.Invoke(inst, args);
            if (inst != null && inst.GetType().IsValueType && !inst.Equals(before)) Slot.Commit(slots);
            return result;
        }

        // The live object a member belongs to, for opening it in the Explorer.
        public static object Locate(Dictionary<string, object> a)
        {
            string id = J.Str(a, "id");
            var t = id.StartsWith("t:") ? Unity.ByName(id.Substring(2)) : null;
            if (t == null) throw new ArgumentException("class not found");
            string member = J.Str(a, "member");
            MemberInfo m = null;
            for (var b = t; b != null && m == null; b = b.BaseType)
                foreach (var x in b.GetMember(member, Unity.All)) { m = x; break; }
            bool isStatic = m == null || Static(m);
            if (!isStatic)
            {
                string how = Discover.InstanceHow(t);
                var inst = how != null ? Instance(t, J.Obj("instance", how) as Dictionary<string, object>) : null;
                if (inst != null)
                    return J.Obj("id", Explorer.Id(inst), "name", Unity.IsUnityObject(inst) || GodotApi.IsObject(inst) ? Unity.Name(inst) + " (" + t.Name + ")" : t.Name, "live", true);
                return J.Obj("id", id, "name", t.Name, "live", false,
                             "note", "There is no live " + t.Name + " right now, so this shows the class. Load into the game world and search again.");
            }
            return J.Obj("id", id, "name", t.Name, "live", true);
        }
    }

    // Skipping a method: a Harmony prefix that returns false while the feature is on.
    public static class Skips
    {
        static readonly HashSet<MethodBase> Active = new HashSet<MethodBase>();
        static readonly HashSet<MethodBase> Patched = new HashSet<MethodBase>();
#if !SEER_DOTNET
        static object harmony;
#endif

        public static bool Set(Dictionary<string, object> r, bool on)
        {
            var t = Bindings.FindType(r);
            var m = t != null ? Bindings.Member(t, "method", J.Str(r, "method"), (int)J.Num(r, "params", -1), Bindings.Signature(r)) as MethodBase : null;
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
#if SEER_DOTNET
            throw new NotSupportedException("skipping methods is not supported in .NET games yet");
#else
            if (harmony == null) harmony = new Harmony("loathe.bridge.skips");
            ((Harmony)harmony).Patch(m, prefix: new HarmonyMethod(typeof(Skips).GetMethod("Prefix", BindingFlags.Static | BindingFlags.NonPublic)));
#endif
        }

        static bool Prefix(MethodBase __originalMethod)
        {
            lock (Active) return !Active.Contains(__originalMethod);
        }
    }
}
