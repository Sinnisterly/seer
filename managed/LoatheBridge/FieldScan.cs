using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Reflection;

namespace Loathe.Bridge
{
    // "Find a value" in the game's objects, with the rules of runtime/src/engines/field_scan.hpp.
    // Objects are held by weak references, so the collector may move or free them between searches.
    internal static class FieldScan
    {
        const int MaxObjects = 50000, MaxFields = 1000000, PerGroup = 5;
        enum Kind { Whole, Decimal, Bool }

        sealed class Member { public Type Class; public FieldInfo Field; public Kind Kind; public string Type; }
        sealed class Target { public WeakReference Ref; public Type Statics; }  // Statics: only that class's static fields
        struct Value { public double Number; public long Whole; }
        struct Entry { public int Object, Member; public Value Last; }
        sealed class Want { public Value Value; public bool Boolean; }

        static readonly List<Member> Members = new List<Member>();
        static List<Entry> Entries = new List<Entry>();
        static readonly List<Target> Targets = new List<Target>();
        static readonly Dictionary<Type, List<int>> Classes = new Dictionary<Type, List<int>>();
        static readonly HashSet<Type> StaticsDone = new HashSet<Type>();
        // Objects per class, for the refs of the rows. Counted once per search: the page asks every second.
        static readonly Dictionary<Type, int> Counts = new Dictionary<Type, int>();
        static List<int> view;
        static int[] same;
        static Want want;
        static string wantKind = "any", mode = "", message = "";
        static int found, at, kept, fields, round;
        static bool capped;

        public static object Run(Dictionary<string, object> a)
        {
            switch (J.Str(a, "op"))
            {
                case "status": return Status();
                case "begin": Begin(a); return Status();
                case "next": Next(a); return Status();
                case "step":
                {
                    bool done = Step();
                    var s = Status();
                    s["done"] = done;
                    return s;
                }
                case "results": return Results(a);
                case "set": return Set(a);
                case "reset": Reset(); return Status();
                default: throw new ArgumentException("unknown field search op");
            }
        }

        static void Reset()
        {
            Members.Clear();
            Entries = new List<Entry>();
            Targets.Clear();
            Classes.Clear();
            StaticsDone.Clear();
            Counts.Clear();
            view = null;
            want = null;
            mode = message = "";
            found = at = kept = fields = round = 0;
            capped = false;
        }

        static Dictionary<string, object> Status()
        {
            int total = mode == "first" ? Targets.Count : Entries.Count;
            return J.Obj("progress", mode == "" ? 100 : total == 0 ? 0 : (int)(at * 100L / total), "objects", found, "fields", fields,
                         "count", mode == "next" ? kept : Entries.Count, "first_done", round > 0, "message", message);
        }

        // ---- the objects ----------------------------------------------------

        static void Begin(Dictionary<string, object> a)
        {
            string kind = a.ContainsKey("kind") ? J.Str(a, "kind") : "any";
            if (kind != "whole" && kind != "decimal" && kind != "bool" && kind != "any") throw new ArgumentException("kind must be whole, decimal, bool or any");
            var wanted = Parse(a.ContainsKey("value") ? a["value"] : null);
            string id = J.Str(a, "type");
            Type only = null;
            if (id != "")
            {
                only = id.StartsWith("t:") ? Unity.ByName(id.Substring(2)) : null;
                if (only == null) throw new ArgumentException("pick a class");
            }
            var objects = Objects(only);
            var statics = new List<Type>();
            if (only != null) statics.Add(only);
            else foreach (var t in Discover.GameTypes())
                if (!t.IsGenericTypeDefinition && !t.IsEnum && Quiet(t) && statics.Count < 20000) statics.Add(t);

            Reset();
            wantKind = kind;
            want = wanted;
            mode = "first";
            found = Math.Min(objects.Count, MaxObjects);
            capped = objects.Count > MaxObjects;
            for (int i = 0; i < found; i++) Targets.Add(new Target { Ref = new WeakReference(objects[i]) });
            foreach (var t in statics) Targets.Add(new Target { Statics = t });
        }

        static List<object> Objects(Type only)
        {
            var list = new List<object>();
            if (GodotApi.Present)
            {
                var type = only ?? GodotApi.Node;
                if (GodotApi.Node != null && GodotApi.Node.IsAssignableFrom(type)) return GodotApi.FindAll(type, MaxObjects + 1);
            }
            else if (Unity.UObject != null)
            {
                var all = new List<Type>();
                if (only != null) { if (Unity.UObject.IsAssignableFrom(only)) all.Add(only); }
                else foreach (var name in new[] { "UnityEngine.MonoBehaviour", "UnityEngine.ScriptableObject" })
                    all.Add(Unity.UObject.Assembly.GetType(name));
                var resources = Unity.UObject.Assembly.GetType("UnityEngine.Resources");
                foreach (var t in all)
                {
                    if (t == null) continue;
                    // Assets such as item definitions are loaded but in no scene.
                    bool asset = resources != null && IsA(t, "UnityEngine.ScriptableObject");
                    var objects = asset ? Unity.CallStatic(resources, "FindObjectsOfTypeAll", t) as Array : Unity.FindAll(t);
                    if (objects != null) foreach (var o in objects) if (Unity.Alive(o)) list.Add(o);
                }
                if (all.Count > 0) return list;
            }
            if (only != null)
            {
                var one = Refs.Instance(only, new Dictionary<string, object>());
                if (one != null) list.Add(one);
                return list;
            }
            return Walk();
        }

        static bool IsA(Type t, string name)
        {
            for (; t != null; t = t.BaseType) if (t.FullName == name) return true;
            return false;
        }

        // Reading a static field runs the class's static constructor if the game has not yet, and that can do anything.
        // Classes with one are searched only once an object of them turns up, which means it has already run.
        static bool Quiet(Type t)
        {
            return t.TypeInitializer == null || (t.Attributes & TypeAttributes.BeforeFieldInit) != 0;
        }

        // A plain .NET game keeps its state in static fields: everything they lead to.
        static List<object> Walk()
        {
            var list = new List<object>();
            var seen = new HashSet<object>(new RefEq());
            var pending = new Queue<object>();
            Action<object> add = o =>
            {
                if (o == null || o is string || o.GetType().IsValueType || o is Delegate || seen.Count >= 200000) return;
                if (seen.Add(o)) pending.Enqueue(o);
            };
            var rooted = new HashSet<Type>();
            Action<Type> root = t =>
            {
                if (t.ContainsGenericParameters || t.IsEnum || !rooted.Add(t)) return;
                foreach (var f in t.GetFields(Unity.All | BindingFlags.DeclaredOnly))
                    if (f.IsStatic && !f.IsLiteral && !f.FieldType.IsValueType) try { add(f.GetValue(null)); } catch { }
            };
            foreach (var t in Discover.GameTypes()) if (Quiet(t)) root(t);
            while (pending.Count > 0 && list.Count <= MaxObjects)
            {
                var o = pending.Dequeue();
                var items = o is IDictionary ? ((IDictionary)o).Values : o as IList as IEnumerable;
                if (items != null) { try { foreach (var x in items) add(x); } catch { } continue; }
                if (!Discover.IsGameAssembly(o.GetType().Assembly)) continue;
                list.Add(o);
                for (var t = o.GetType(); t != null && Discover.IsGameAssembly(t.Assembly); t = t.BaseType)
                {
                    root(t);
                    foreach (var f in t.GetFields(Unity.All | BindingFlags.DeclaredOnly))
                        if (!f.IsStatic && !f.FieldType.IsValueType) add(f.GetValue(o));
                }
            }
            return list;
        }

        sealed class RefEq : IEqualityComparer<object>
        {
            public new bool Equals(object x, object y) { return ReferenceEquals(x, y); }
            public int GetHashCode(object o) { return System.Runtime.CompilerServices.RuntimeHelpers.GetHashCode(o); }
        }

        // The object while it is still there, else null.
        static object Live(int target)
        {
            var o = Targets[target].Ref.Target;
            if (o == null) return null;
            return (Unity.IsUnityObject(o) || GodotApi.IsObject(o)) && !Unity.Alive(o) ? null : o;
        }

        // The number fields of one class itself. A name means the field declared closest to the object's class.
        static void AddMembers(Type c, Type owner, bool statics, HashSet<string> names, List<int> into)
        {
            var flags = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly |
                        (statics ? BindingFlags.Static : BindingFlags.Instance);
            foreach (var f in c.GetFields(flags))
            {
                if (f.IsLiteral || f.IsStatic && f.IsInitOnly || f.Name.Contains("<") && !f.Name.EndsWith(">k__BackingField")) continue;
                var t = f.FieldType.IsEnum ? Enum.GetUnderlyingType(f.FieldType) : f.FieldType;
                Kind kind;
                string type;
                if (t == typeof(bool)) { kind = Kind.Bool; type = "bool"; }
                else if (t == typeof(float)) { kind = Kind.Decimal; type = "float"; }
                else if (t == typeof(double) || t == typeof(decimal)) { kind = Kind.Decimal; type = "double"; }
                else if (t == typeof(sbyte)) { kind = Kind.Whole; type = "int8"; }
                else if (t == typeof(byte)) { kind = Kind.Whole; type = "uint8"; }
                else if (t == typeof(short)) { kind = Kind.Whole; type = "int16"; }
                else if (t == typeof(ushort)) { kind = Kind.Whole; type = "uint16"; }
                else if (t == typeof(int)) { kind = Kind.Whole; type = "int32"; }
                else if (t == typeof(uint)) { kind = Kind.Whole; type = "uint32"; }
                else if (t == typeof(long)) { kind = Kind.Whole; type = "int64"; }
                else if (t == typeof(ulong)) { kind = Kind.Whole; type = "uint64"; }
                else continue;
                if (!names.Add(f.Name)) continue;
                if (wantKind != "any" && wantKind != (kind == Kind.Bool ? "bool" : kind == Kind.Decimal ? "decimal" : "whole")) continue;
                into.Add(Members.Count);
                Members.Add(new Member { Class = owner ?? c, Field = f, Kind = kind, Type = type });
            }
        }

        static IEnumerable<KeyValuePair<int, int>> Visit(int i)
        {
            var list = new List<KeyValuePair<int, int>>();
            var target = Targets[i];
            var type = target.Statics;
            if (type == null)
            {
                var o = Live(i);
                if (o == null) return list;
                type = o.GetType();
                List<int> own;
                if (!Classes.TryGetValue(type, out own))
                {
                    Classes[type] = own = new List<int>();
                    var seen = new HashSet<string>();
                    // Unity's and Godot's own bookkeeping is left out; their components are not.
                    for (var t = type; t != null && t.FullName != "UnityEngine.Object" && t.FullName != "Godot.GodotObject"; t = t.BaseType)
                        AddMembers(t, type, false, seen, own);
                }
                foreach (var m in own) list.Add(new KeyValuePair<int, int>(i, m));
            }
            var names = new HashSet<string>();
            for (var c = type; c != null; c = target.Statics != null ? null : c.BaseType)
            {
                if (!Discover.IsGameAssembly(c.Assembly) || c.ContainsGenericParameters || !StaticsDone.Add(c)) continue;
                var added = new List<int>();
                AddMembers(c, null, true, names, added);
                foreach (var m in added) list.Add(new KeyValuePair<int, int>(-1, m));
            }
            return list;
        }

        // ---- reading and comparing ------------------------------------------

        static object Read(int target, int member)
        {
            var f = Members[member].Field;
            object o = null;
            if (!f.IsStatic && (o = Live(target)) == null) return null;
            try
            {
                var v = f.GetValue(o);
                if (v is bool) return v;
                if (v is float || v is double || v is decimal) return Convert.ToDouble(v, CultureInfo.InvariantCulture);
                if (v is Enum) v = Convert.ChangeType(v, Enum.GetUnderlyingType(v.GetType()), CultureInfo.InvariantCulture);
                return v is ulong ? (object)unchecked((long)(ulong)v) : Convert.ToInt64(v, CultureInfo.InvariantCulture);
            }
            catch { return null; }  // a class that cannot start up
        }

        static Value ValueOf(object v)
        {
            if (v is bool) return new Value { Number = (bool)v ? 1 : 0, Whole = (bool)v ? 1 : 0 };
            if (v is double)
            {
                double d = (double)v;
                return new Value { Number = d, Whole = Math.Abs(d) < 9.2e18 ? (long)d : 0 };
            }
            long w = Convert.ToInt64(v, CultureInfo.InvariantCulture);
            return new Value { Number = w, Whole = w };
        }

        // A number, true or false, or a whole number as text so that large ones stay exact.
        static Want Parse(object v)
        {
            if (v == null) return null;
            if (v is bool) return new Want { Value = ValueOf(v), Boolean = true };
            var s = Convert.ToString(v, CultureInfo.InvariantCulture);
            double d;
            long w;
            if (!double.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out d) || double.IsNaN(d) || double.IsInfinity(d))
                throw new ArgumentException("type a number, true or false");
            var value = ValueOf(d);
            if (long.TryParse(s, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out w)) value.Whole = w;
            return new Want { Value = value };
        }

        static bool Matches(int member, Value now, Want w)
        {
            var kind = Members[member].Kind;
            if (kind == Kind.Bool) return (w.Boolean || wantKind == "bool") && now.Whole == w.Value.Whole;
            if (w.Boolean) return false;
            double x = w.Value.Number;
            if (kind == Kind.Whole) return x == Math.Floor(x) && now.Whole == w.Value.Whole;
            // Whole numbers typed for a decimal field match anything that rounds to them (100 finds 99.7).
            if (double.IsNaN(now.Number) || double.IsInfinity(now.Number)) return false;
            return Math.Abs(now.Number - x) <= (x == Math.Floor(x) ? 0.5 : Math.Max(1e-4, Math.Abs(x) * 1e-5));
        }

        static bool Keep(Entry e, Value now)
        {
            if (mode == "exact") return Matches(e.Member, now, want);
            bool dec = Members[e.Member].Kind == Kind.Decimal;
            bool equal = dec ? now.Number == e.Last.Number : now.Whole == e.Last.Whole;
            if (mode == "changed") return !equal;
            if (mode == "unchanged") return equal;
            if (mode == "increased") return dec ? now.Number > e.Last.Number : now.Whole > e.Last.Whole;
            return dec ? now.Number < e.Last.Number : now.Whole < e.Last.Whole;
        }

        // Works for about 4 ms.
        static bool Step()
        {
            var clock = Stopwatch.StartNew();
            if (mode == "first")
            {
                while (at < Targets.Count && Entries.Count < MaxFields)
                {
                    foreach (var pair in Visit(at))
                    {
                        if (Entries.Count >= MaxFields) break;
                        var v = Read(pair.Key, pair.Value);
                        if (v == null) continue;
                        fields++;
                        var now = ValueOf(v);
                        if (want != null ? Matches(pair.Value, now, want)
                                         : Members[pair.Value].Kind != Kind.Decimal || !double.IsNaN(now.Number) && !double.IsInfinity(now.Number))
                            Entries.Add(new Entry { Object = pair.Key, Member = pair.Value, Last = now });
                    }
                    at++;
                    if (clock.ElapsedMilliseconds >= 4) return false;
                }
                int n = Entries.Count;
                Done("Found " + n + " value" + (n == 1 ? "." : "s.") +
                     (n >= MaxFields ? " Stopped there: search again with a number to narrow it down."
                      : capped ? " Only the first " + MaxObjects + " objects were looked at." : ""));
                return true;
            }
            while (at < Entries.Count)
            {
                var e = Entries[at++];
                var v = Read(e.Object, e.Member);
                if (v != null)
                {
                    var now = ValueOf(v);
                    if (Keep(e, now)) Entries[kept++] = new Entry { Object = e.Object, Member = e.Member, Last = now };
                }
                if ((at & 63) == 0 && clock.ElapsedMilliseconds >= 4) return false;
            }
            Entries.RemoveRange(kept, Entries.Count - kept);
            Done(kept == 0 ? "Nothing left. It may be kept as another kind of number. Start a new search."
                 : kept <= 10 ? kept + " left. Try changing each one to see which is the real one."
                 : kept + " left. Change the value in game and search again.");
            return true;
        }

        static void Done(string text)
        {
            message = text;
            round++;
            mode = "";
            view = null;
            Counts.Clear();
        }

        static void Next(Dictionary<string, object> a)
        {
            if (round == 0) throw new ArgumentException("start with a first search");
            string m = a.ContainsKey("mode") ? J.Str(a, "mode") : "exact";
            if (m != "exact" && m != "changed" && m != "unchanged" && m != "increased" && m != "decreased")
                throw new ArgumentException("mode must be exact, changed, unchanged, increased or decreased");
            var w = Parse(a.ContainsKey("value") ? a["value"] : null);
            if (m == "exact" && w == null) throw new ArgumentException("type the value you see in game now");
            mode = m;
            want = w;
            at = kept = 0;
        }

        // ---- results --------------------------------------------------------

        // Rows with the same class and field sit together, the rarest first, at most PerGroup of each.
        static object Results(Dictionary<string, object> a)
        {
            int off = (int)J.Num(a, "offset"), limit = (int)Math.Min(J.Num(a, "limit", 100), 500);
            if (view == null)
            {
                same = new int[Members.Count];
                var groups = new List<int>[Members.Count];
                for (int i = 0; i < Entries.Count; i++)
                {
                    int m = Entries[i].Member;
                    if (groups[m] == null) groups[m] = new List<int>();
                    if (same[m]++ < PerGroup) groups[m].Add(i);
                }
                var order = new List<int>();
                for (int m = 0; m < Members.Count; m++) if (groups[m] != null) order.Add(m);
                order.Sort((x, y) => same[x] != same[y] ? same[x].CompareTo(same[y]) : x.CompareTo(y));
                view = new List<int>();
                foreach (var m in order) view.AddRange(groups[m]);
            }
            var rows = new List<object>();
            for (int i = Math.Max(0, off); i < view.Count && rows.Count < limit; i++)
            {
                var e = Entries[view[i]];
                var v = Read(e.Object, e.Member);
                if (v == null) continue;  // gone since the search
                var member = Members[e.Member];
                var row = Describe(e, J.Str(a, "engine"));
                row["row"] = view[i];
                row["class"] = member.Class.Name;
                row["field"] = member.Field.Name;
                row["type"] = member.Type;
                row["value"] = v;
                row["previous"] = member.Kind == Kind.Bool ? (object)(e.Last.Whole != 0) : member.Kind == Kind.Whole ? (object)e.Last.Whole : e.Last.Number;
                row["same"] = same[e.Member];
                rows.Add(row);
            }
            return J.Obj("total", view.Count, "offset", off, "count", Entries.Count, "rows", rows);
        }

        // The ref is "first" when that finds this object, else this run's object.
        static Dictionary<string, object> Describe(Entry e, string engine)
        {
            var member = Members[e.Member];
            var type = member.Class;
            string ns = type.Namespace ?? "", full = type.FullName ?? type.Name;
            var reference = J.Obj("engine", engine, "ns", ns, "class", ns == "" ? full : full.Substring(ns.Length + 1),
                                  "field", member.Field.Name, "type", member.Type);
            if (member.Field.IsStatic)
            {
                reference["instance"] = "static";
                return J.Obj("object", "all of them (static)", "id", "t:" + type.AssemblyQualifiedName, "ref", reference);
            }
            var o = Live(e.Object);
            var row = J.Obj("object", Unity.IsUnityObject(o) || GodotApi.IsObject(o) ? Unity.Name(o) : type.Name, "id", Explorer.Id(o));
            if (Counts.Count == 0)
                for (int i = 0; i < found; i++)
                {
                    var other = Live(i);
                    if (other == null) continue;
                    int n;
                    Counts.TryGetValue(other.GetType(), out n);
                    Counts[other.GetType()] = n + 1;
                }
            int count;
            Counts.TryGetValue(type, out count);
            reference["instance"] = "first";
            object first = null;
            if (count == 1) try { first = Refs.Instance(type, new Dictionary<string, object>()); } catch { }
            if (!ReferenceEquals(first, o))
            {
                reference["instance"] = "object:" + World.KeyOf(o).ToString(CultureInfo.InvariantCulture);
                row["picked"] = true;
            }
            row["ref"] = reference;
            return row;
        }

        static object Set(Dictionary<string, object> a)
        {
            int row = (int)J.Num(a, "row", -1);
            if (row < 0 || row >= Entries.Count) throw new ArgumentException("search again: that row is out of date");
            var e = Entries[row];
            if (Read(e.Object, e.Member) == null) throw new ArgumentException("that object is gone, search again");
            var member = Members[e.Member];
            return J.Obj("id", member.Field.IsStatic ? "t:" + member.Class.AssemblyQualifiedName : Explorer.Id(Live(e.Object)), "member", member.Field.Name);
        }
    }
}
