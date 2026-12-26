// Scene tree, inspector, editing and method calls for the dashboard explorer.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;

namespace Loathe.Bridge
{
    public static class Explorer
    {
        // ids: scene:<i>, scene:ddol, u:<instanceId> (Unity objects), o:<n> (plain objects), t:<type>
        static readonly Dictionary<string, WeakReference> Objects = new Dictionary<string, WeakReference>();
        static readonly Dictionary<object, string> Plain = new Dictionary<object, string>(new RefEq());
        static int next = 1;

        class RefEq : IEqualityComparer<object>
        {
            public new bool Equals(object a, object b) { return ReferenceEquals(a, b); }
            public int GetHashCode(object o) { return System.Runtime.CompilerServices.RuntimeHelpers.GetHashCode(o); }
        }

        static readonly HashSet<string> SkipProps = new HashSet<string> { "material", "materials", "mesh", "sharedMesh", "mainTexture" };

        public static string Id(object o)
        {
            if (GodotApi.IsObject(o)) return GodotApi.Id(o);
            if (Unity.IsUnityObject(o))
            {
                string id = "u:" + Unity.InstanceId(o);
                Objects[id] = new WeakReference(o);
                return id;
            }
            string pid;
            if (Plain.TryGetValue(o, out pid)) return pid;
            if (Plain.Count > 20000) { Plain.Clear(); }
            pid = "o:" + next++;
            Plain[o] = pid;
            Objects[pid] = new WeakReference(o);
            return pid;
        }

        // A struct has no object to remember, so its id is the way to it: v:<owner id>>member>[0].
        static string Child(string parent, string segment)
        {
            int cut = parent.IndexOf("|static:", StringComparison.Ordinal);
            if (cut >= 0) parent = parent.Substring(0, cut);
            return (parent.StartsWith("v:") ? parent : "v:" + parent) + ">" + segment;
        }

        public static object Resolve(string id) { return Resolve(id, new List<Slot>()); }

        static object Resolve(string id, List<Slot> slots)
        {
            int cut = id.IndexOf("|static:", StringComparison.Ordinal);
            if (cut >= 0) id = id.Substring(0, cut);
            if (id.StartsWith("v:"))
            {
                var parts = id.Substring(2).Split('>');
                var type = TypeOf(parts[0]);
                object current = type == null ? Resolve(parts[0]) : null;
                for (int i = 1; i < parts.Length; i++)
                {
                    var slot = new Slot(current, current == null ? type : current.GetType(), parts[i]);
                    current = slot.Get() ?? (slot.Value = At(slot.Owner, parts[i]));
                    if (current == null) throw new ArgumentException("that value is gone, refresh the tree");
                    slots.Add(slot);
                }
                return current;
            }
            if (id.StartsWith("gd:"))
            {
                var g = GodotApi.FromId(id);
                if (g != null) return g;
                throw new ArgumentException("that object is gone, refresh the tree");
            }
            WeakReference w;
            if (Objects.TryGetValue(id, out w))
            {
                var o = w.Target;
                if (o != null && (!Unity.IsUnityObject(o) || Unity.Alive(o))) return o;
            }
            throw new ArgumentException("that object is gone, refresh the tree");
        }

        // The [n] row of a collection that has no indexer, such as a set of structs.
        static object At(object collection, string segment)
        {
            var items = collection as IEnumerable;
            int n;
            if (items == null || collection is IList || segment.Length < 3 ||
                !int.TryParse(segment.Substring(1, segment.Length - 2), NumberStyles.None, CultureInfo.InvariantCulture, out n)) return null;
            foreach (var x in items)
                if (n-- == 0) return x;
            return null;
        }

        static Type TypeOf(string id)
        {
            if (!id.StartsWith("t:")) return null;
            var t = Unity.ByName(id.Substring(2));
            if (t == null) throw new ArgumentException("type not found");
            return t;
        }

        static Dictionary<string, object> Node(object go)
        {
            return J.Obj("id", Id(go), "name", Unity.Name(go), "kind", "GameObject", "children", Unity.ChildCount(go),
                         "active", Unity.Get(go, "activeSelf") is bool && (bool)Unity.Get(go, "activeSelf"), "note", "");
        }

        static Dictionary<string, object> GodotNode(object n)
        {
            return J.Obj("id", GodotApi.Id(n), "name", GodotApi.Name(n), "kind", n.GetType().Name, "children", GodotApi.ChildCount(n),
                         "active", GodotApi.Visible(n), "note", "");
        }

        // Neither Unity nor Godot: a plain .NET game. Its state lives in static fields,
        // so the tree lists the game's assemblies and their classes that have some.
        static List<Type> StaticTypes(string asm)
        {
            var list = new List<Type>();
            foreach (var t in Discover.GameTypes())
            {
                if (t.Assembly.GetName().Name != asm || t.IsGenericTypeDefinition || t.IsEnum) continue;
                bool has = false;
                foreach (var f in t.GetFields(Unity.All))
                    if (f.IsStatic && !f.IsLiteral && !f.Name.Contains("<")) { has = true; break; }
                if (!has)
                    foreach (var p in t.GetProperties(Unity.All))
                    {
                        var g = p.GetGetMethod(true);
                        if (g != null && g.IsStatic && p.GetIndexParameters().Length == 0) { has = true; break; }
                    }
                if (has) list.Add(t);
            }
            list.Sort((x, y) => string.CompareOrdinal(x.FullName, y.FullName));
            return list;
        }

        static List<string> GameAssemblies()
        {
            var names = new List<string>();
            foreach (var asm in AppDomain.CurrentDomain.GetAssemblies())
                if (Discover.IsGameAssembly(asm) && !names.Contains(asm.GetName().Name)) names.Add(asm.GetName().Name);
            names.Sort(string.CompareOrdinal);
            return names;
        }

        static bool PlainDotnet { get { return Unity.GameObject == null && !GodotApi.Present; } }

        public static object Tree(Dictionary<string, object> a)
        {
            string parent = J.Str(a, "parent");
            var nodes = new List<object>();
            if (GodotApi.Present)
            {
                if (parent == "")
                {
                    var root = GodotApi.Root();
                    if (root != null) foreach (var n in GodotApi.Children(root)) nodes.Add(GodotNode(n));
                }
                else foreach (var n in GodotApi.Children(Resolve(parent))) nodes.Add(GodotNode(n));
                return J.Obj("nodes", nodes);
            }
            if (PlainDotnet)
            {
                if (parent == "")
                    foreach (var name in GameAssemblies())
                        nodes.Add(J.Obj("id", "asm:" + name, "name", name, "kind", "Assembly", "children", StaticTypes(name).Count, "active", true, "note", ""));
                else if (parent.StartsWith("asm:"))
                    foreach (var t in StaticTypes(parent.Substring(4)))
                        nodes.Add(J.Obj("id", "t:" + t.AssemblyQualifiedName, "name", t.FullName, "kind", "Class", "children", 0, "active", true, "note", ""));
                return J.Obj("nodes", nodes);
            }
            if (parent == "")
            {
                var scenes = Unity.Scenes();
                for (int i = 0; i < scenes.Count; i++)
                    nodes.Add(J.Obj("id", "scene:" + i, "name", Unity.SceneName(scenes[i]), "kind", "Scene",
                                    "children", Unity.SceneRoots(scenes[i]).Length, "active", true, "note", ""));
                nodes.Add(J.Obj("id", "scene:ddol", "name", "DontDestroyOnLoad", "kind", "Scene", "children", Unity.DontDestroyRoots().Count, "active", true, "note", ""));
            }
            else if (parent == "scene:ddol")
            {
                foreach (var go in Unity.DontDestroyRoots()) nodes.Add(Node(go));
            }
            else if (parent.StartsWith("scene:"))
            {
                var scenes = Unity.Scenes();
                int i = int.Parse(parent.Substring(6), CultureInfo.InvariantCulture);
                if (i < scenes.Count) foreach (var go in Unity.SceneRoots(scenes[i])) nodes.Add(Node(go));
            }
            else
            {
                foreach (var go in Unity.Children(Resolve(parent))) nodes.Add(Node(go));
            }
            return J.Obj("nodes", nodes);
        }

        public static object Inspect(Dictionary<string, object> a)
        {
            string id = J.Str(a, "id"), only = a.ContainsKey("member") ? J.Str(a, "member") : null;
            var st = TypeOf(id);
            if (st != null) return Statics(st);
            if (id.StartsWith("scene:")) return Scene(id);
            if (id.StartsWith("asm:")) return AssemblyPage(id.Substring(4));
            object o = Resolve(id);
            int cut = id.IndexOf("|static:", StringComparison.Ordinal);
            string path = cut < 0 ? null : id.Substring(cut + 1);
            var sections = new List<object>();
            if (GodotApi.IsNode(o))
            {
                var info = new List<object> { Row("name", "string", GodotApi.Name(o), false), Row("path", "string", GodotApi.Path(o), false) };
                var kids = new List<object>();
                foreach (var c in GodotApi.Children(o))
                {
                    var r = Row(GodotApi.Name(c), c.GetType().Name, GodotApi.Id(c), false);
                    r["kind"] = "link";
                    r["link"] = GodotApi.Id(c);
                    kids.Add(r);
                }
                sections.Add(Section("Node", info));
                sections.Add(Section("Fields", Members(o, o.GetType(), false, id, path, only)));
                sections.Add(Section("Methods", Methods(o.GetType(), false)));
                sections.Add(Section("Children", kids));
                return J.Obj("title", GodotApi.Name(o) + " (" + o.GetType().Name + ")", "type", o.GetType().FullName, "instance", path, "address", id, "sections", sections);
            }
            if (Unity.GameObject != null && Unity.GameObject.IsInstanceOfType(o))
            {
                var info = new List<object>
                {
                    Row("name", "string", Unity.Name(o), true),
                    Row("active", "bool", Unity.Get(o, "activeSelf"), true),
                    Row("layer", "int32", Unity.Get(o, "layer"), true),
                    Row("tag", "string", Unity.Get(o, "tag"), false),
                };
                sections.Add(Section("GameObject", info));
                var tr = Unity.Get(o, "transform");
                var tf = new List<object>();
                foreach (var p in new[] { "position", "localPosition", "localEulerAngles", "localScale" })
                    tf.Add(Row(p, "Vector3", Describe(Unity.Get(tr, p)), true));
                sections.Add(Section("Transform", tf));
                var comps = new List<object>();
                foreach (var c in Unity.Components(o))
                {
                    if (!Unity.Alive(c)) continue;
                    var r = Row(c.GetType().Name, "component", Id(c), false);
                    r["kind"] = "link";
                    r["link"] = Id(c);
                    comps.Add(r);
                }
                sections.Add(Section("Components", comps));
                return J.Obj("title", Unity.Name(o), "type", "GameObject", "address", id, "sections", sections);
            }
            sections.Add(Section("Fields", Members(o, o.GetType(), false, id, path, only)));
            sections.Add(Section("Methods", Methods(o.GetType(), false)));
            var en = o as IEnumerable;
            if (en != null && !(o is string))
            {
                var items = new List<object>();
                int n = 0;
                if (Refs.Keyed(o.GetType()))
                {
                    foreach (var pair in Refs.Entries(o, 200))
                    {
                        var v = pair.Value;
                        var item = Value(pair.Key, v == null ? "null" : Unity.Friendly(v.GetType()), v, false, id);
                        if (path != null) PathLink(item, path + pair.Key);
                        items.Add(item);
                    }
                }
                if (items.Count == 0) foreach (var x in en)
                {
                    if (n++ >= 200) break;
                    var index = "[" + (n - 1) + "]";
                    var item = Value(index, x == null ? "null" : Unity.Friendly(x.GetType()), x, false, id);
                    if (path != null && o is IList) PathLink(item, path + index);
                    items.Add(item);
                }
                sections.Insert(0, Section("Items", items));
            }
            return J.Obj("title", Unity.IsUnityObject(o) || GodotApi.IsObject(o) ? Unity.Name(o) + " (" + o.GetType().Name + ")" : Unity.Friendly(o.GetType()),
                         "type", o.GetType().FullName, "instance", path, "address", id, "sections", sections);
        }

        // A scene is a folder of objects, not an object itself. Show what is in it.
        static object Scene(string id)
        {
            object[] roots;
            string name;
            if (id == "scene:ddol")
            {
                roots = Unity.DontDestroyRoots().ToArray();
                name = "DontDestroyOnLoad";
            }
            else
            {
                int i;
                var scenes = Unity.Scenes();
                if (!int.TryParse(id.Substring(6), out i) || i < 0 || i >= scenes.Count) throw new ArgumentException("that scene is no longer loaded");
                roots = Unity.SceneRoots(scenes[i]);
                name = Unity.SceneName(scenes[i]);
            }
            var rows = new List<object>();
            foreach (var go in roots)
            {
                if (!Unity.Alive(go)) continue;
                var r = Row(Unity.Name(go), "GameObject", Id(go), false);
                r["kind"] = "link";
                r["link"] = Id(go);
                rows.Add(r);
            }
            return J.Obj("title", name, "type", "Scene", "address", id, "hint", "A scene holds the objects of one level or screen. Pick one below, or open the scene in the tree.",
                         "sections", new List<object> { Section("Objects in this scene", rows) });
        }

        static object AssemblyPage(string name)
        {
            var rows = new List<object>();
            foreach (var t in StaticTypes(name))
            {
                var r = Row(t.FullName, "class", "t:" + t.AssemblyQualifiedName, false);
                r["kind"] = "link";
                r["link"] = "t:" + t.AssemblyQualifiedName;
                rows.Add(r);
            }
            return J.Obj("title", name, "type", "Assembly", "address", "asm:" + name,
                         "hint", "Classes in this assembly that keep static values. Game state such as the player or the world is often reachable from one of them.",
                         "sections", new List<object> { Section("Classes with static values", rows) });
        }

        static object Statics(Type t)
        {
            var sections = new List<object> { Section("Static fields", Members(null, t, true, "t:" + t.AssemblyQualifiedName)), Section("Static methods", Methods(t, true)) };
            var instances = new List<object>();
            if (Unity.Findable(t))
            {
                var all = Unity.FindAll(t);
                if (all != null)
                {
                    int n = 0;
                    foreach (var x in all)
                    {
                        if (n++ >= 100) break;
                        var r = Row(Unity.Name(x), "instance", Id(x), false);
                        r["kind"] = "link";
                        r["link"] = Id(x);
                        instances.Add(r);
                    }
                }
                sections.Insert(0, Section("Live instances", instances));
            }
            return J.Obj("title", t.FullName, "type", "class", "address", "t:" + t.AssemblyQualifiedName, "sections", sections);
        }

        static Dictionary<string, object> Section(string name, List<object> members)
        {
            return J.Obj("name", name, "members", members);
        }

        static Dictionary<string, object> Row(string name, string type, object value, bool editable)
        {
            return J.Obj("name", name, "type", type, "value", value, "kind", "field", "editable", editable);
        }

        // name is also the step from owner to this value.
        static Dictionary<string, object> Value(string name, string type, object v, bool editable, string owner)
        {
            var r = Row(name, type, Describe(v), editable);
            if (v != null && !Unity.Simple(v.GetType()))
            {
                r["kind"] = "link";
                r["link"] = v.GetType().IsValueType ? Child(owner, name) : Id(v);
            }
            return r;
        }

        // A value as the dashboard shows it.
        public static object Describe(object v)
        {
            if (v == null) return null;
            var t = v.GetType();
            if (t.IsEnum) return v.ToString();
            if (t.IsPrimitive || v is string || v is decimal) return v;
            if (Unity.IsVector(t)) return Components(v, t);
            if (Unity.IsUnityObject(v) || GodotApi.IsObject(v)) return Unity.Alive(v) ? Unity.Name(v) + " (" + t.Name + ")" : "(destroyed)";
            var col = v as ICollection;
            if (col != null) return Unity.Friendly(t) + " (" + col.Count + ")";
            return Unity.Friendly(t);
        }

        // "1.5, 2, 3": the engines' own ToString follows the player's culture and prefixes colors.
        static string Components(object v, Type t)
        {
            var parts = new List<string>();
            const BindingFlags flags = BindingFlags.Public | BindingFlags.Instance | BindingFlags.IgnoreCase;
            foreach (var name in new[] { "x", "y", "z", "w", "r", "g", "b", "a" })
            {
                var f = t.GetField(name, flags);
                var part = f != null ? f.GetValue(v) : t.GetProperty(name, flags)?.GetValue(v, null);
                if (part != null) parts.Add(Convert.ToString(part, System.Globalization.CultureInfo.InvariantCulture));
            }
            return string.Join(", ", parts.ToArray());
        }

        static bool StopAt(Type t)
        {
            return t == null || t == typeof(object) || t == Unity.UObject || t == Unity.Component || GodotApi.IsEngineType(t) ||
                   t.FullName == "UnityEngine.Behaviour" || t.FullName == "UnityEngine.MonoBehaviour";
        }

        // Members a code generator made for the engine (Godot marks its own with
        // EditorBrowsable(Never)). They are noise in the explorer.
        public static bool Hidden(MemberInfo m)
        {
            try
            {
                foreach (var a in m.GetCustomAttributesData())
                    if (a.AttributeType.FullName == "System.ComponentModel.EditorBrowsableAttribute" && a.ConstructorArguments.Count == 1 &&
                        Convert.ToInt32(a.ConstructorArguments[0].Value) == 1) return true;
            }
            catch { }
            return false;
        }

        // Keep the route on the link, since the same object may occupy multiple slots.
        static void PathLink(Dictionary<string, object> row, string path)
        {
            if (row.ContainsKey("link") && path.Length <= 1024)
                row["link"] = row["link"] + "|" + path;
        }

        // only: this one value, the engine's own included. The page leaves those out as clutter.
        static List<object> Members(object o, Type type, bool statics, string owner, string path = null, string only = null)
        {
            var rows = new List<object>();
            var seen = new HashSet<string>();
            var prefix = statics ? "static:" + type.FullName + "::" : path == null ? null : path + ".";
            for (var t = type; t != null && (only != null ? t != typeof(object) : statics ? t == type : !StopAt(t) || t == type); t = t.BaseType)
            {
                foreach (var f in t.GetFields(Unity.All))
                {
                    if (only != null && f.Name != only) continue;
                    if (f.IsStatic != statics || f.Name.Contains("<") || Hidden(f) || !seen.Add(f.Name)) continue;
                    object v;
                    try { v = f.GetValue(o); } catch (Exception e) { v = "(error: " + e.Message + ")"; }
                    var field = Value(f.Name, Unity.Friendly(f.FieldType), v, Unity.Simple(f.FieldType) && !f.IsLiteral && !f.IsInitOnly, owner);
                    if (prefix != null) PathLink(field, prefix + f.Name);
                    AddChoices(field, f.FieldType);
                    rows.Add(field);
                }
                foreach (var p in t.GetProperties(Unity.All))
                {
                    if (only != null && p.Name != only) continue;
                    var get = p.GetGetMethod(true);
                    if (get == null || get.IsStatic != statics || p.GetIndexParameters().Length > 0 || SkipProps.Contains(p.Name) || Hidden(p) || !seen.Add(p.Name)) continue;
                    object v;
                    try { v = p.GetValue(o, null); } catch (Exception e) { v = "(error: " + (e.InnerException ?? e).Message + ")"; }
                    var r = Value(p.Name, Unity.Friendly(p.PropertyType), v, Unity.Simple(p.PropertyType) && p.GetSetMethod(true) != null, owner);
                    if (prefix != null) PathLink(r, prefix + p.Name);
                    r["property"] = true;
                    AddChoices(r, p.PropertyType);
                    rows.Add(r);
                }
                if (statics) break;
            }
            return rows;
        }

        public static List<object> EnumChoices(Type t)
        {
            var choices = new List<object>();
            foreach (var v in Enum.GetValues(t))
                choices.Add(J.Obj("name", v.ToString(), "value", Convert.ChangeType(v, Enum.GetUnderlyingType(t))));
            return choices;
        }

        // Flags combine, so they are not a list to pick one from. A dropdown holds 64.
        static void AddChoices(Dictionary<string, object> row, Type t)
        {
            if (t.IsEnum && !t.IsDefined(typeof(FlagsAttribute), false) && Enum.GetValues(t).Length <= 64)
                row["choices"] = EnumChoices(t);
        }

        static List<object> Methods(Type type, bool statics)
        {
            var rows = new List<object>();
            for (var t = type; t != null && !StopAt(t); t = t.BaseType)
            {
                foreach (var m in t.GetMethods(Unity.All))
                {
                    if (m.IsStatic != statics || m.IsSpecialName || m.IsGenericMethod || m.Name.Contains("<") || Hidden(m)) continue;
                    var ps = m.GetParameters();
                    bool callable = true;
                    var names = new List<object>();
                    foreach (var p in ps)
                    {
                        names.Add(Unity.Friendly(p.ParameterType) + " " + p.Name);
                        if (!Unity.Simple(p.ParameterType)) callable = false;
                    }
                    var r = J.Obj("name", m.Name, "type", Unity.Friendly(m.ReturnType), "value", null, "kind", "method",
                                  "editable", callable, "params", names, "static", m.IsStatic);
                    rows.Add(r);
                }
                if (statics) break;
            }
            return rows;
        }

        public static object Set(Dictionary<string, object> a)
        {
            string id = J.Str(a, "id"), name = J.Str(a, "member");
            object value = a.ContainsKey("value") ? a["value"] : null;
            var st = TypeOf(id);
            var slots = new List<Slot>();
            object o = st != null ? null : Resolve(id, slots);
            var type = st ?? o.GetType();
            if (o != null && Unity.GameObject != null && Unity.GameObject.IsInstanceOfType(o))
            {
                if (name == "active") { Unity.Call(o, "SetActive", Unity.Convert(value, typeof(bool))); return J.Obj("value", Unity.Get(o, "activeSelf")); }
                if (name == "position" || name == "localPosition" || name == "localEulerAngles" || name == "localScale")
                {
                    o = Unity.Get(o, "transform");
                    type = o.GetType();
                }
            }
            for (var t = type; t != null; t = t.BaseType)
            {
                var f = t.GetField(name, Unity.All);
                if (f != null)
                {
                    f.SetValue(o, Unity.Convert(value, f.FieldType));
                    Slot.Commit(slots);
                    return J.Obj("value", Describe(f.GetValue(o)));
                }
                var p = t.GetProperty(name, Unity.All);
                if (p != null && p.GetSetMethod(true) != null)
                {
                    p.SetValue(o, Unity.Convert(value, p.PropertyType), null);
                    Slot.Commit(slots);
                    return J.Obj("value", Describe(p.GetValue(o, null)));
                }
            }
            throw new ArgumentException("no editable member named " + name);
        }

        public static object Invoke(Dictionary<string, object> a)
        {
            string id = J.Str(a, "id"), name = J.Str(a, "member");
            var args = a.ContainsKey("args") ? a["args"] as List<object> ?? new List<object>() : new List<object>();
            var st = TypeOf(id);
            var slots = new List<Slot>();
            object o = st != null ? null : Resolve(id, slots);
            var type = st ?? o.GetType();
            var mi = Bindings.Member(type, "method", name, args.Count, Bindings.Signature(a)) as MethodInfo;
            if (mi != null)
            {
                var ps = mi.GetParameters();
                var call = new object[ps.Length];
                for (int i = 0; i < ps.Length; i++) call[i] = Unity.Convert(args[i], ps[i].ParameterType);
                var r = Refs.Invoke(mi, mi.IsStatic ? null : o, call, slots);
                var res = J.Obj("result", Describe(r));
                if (r != null && !Unity.Simple(r.GetType())) res["link"] = Id(r);
                return res;
            }
            throw new ArgumentException("no method " + name + " with " + args.Count + " parameters");
        }

        // The class and every base class, so the runtime can refuse what scripts must not touch.
        public static object ScriptChain(Dictionary<string, object> a)
        {
            string id = J.Str(a, "id");
            var type = TypeOf(id);
            if (type == null) type = Resolve(id).GetType();
            var chain = new List<object>();
            for (; type != null; type = type.BaseType) chain.Add(type.FullName ?? type.Name);
            return chain;
        }

        static readonly Dictionary<string, Type> ScriptTypes = new Dictionary<string, Type>();
        static int scriptAssemblies;

        // A full name, or a short one. Of several types with that short name, one that can be in the
        // scene comes first, then the game's own, then one that is not inside another type.
        static Type ScriptType(string name)
        {
            var asms = AppDomain.CurrentDomain.GetAssemblies();
            lock (ScriptTypes)
            {
                Type found;
                if (scriptAssemblies != asms.Length || ScriptTypes.Count > 1000) ScriptTypes.Clear();
                scriptAssemblies = asms.Length;
                if (ScriptTypes.TryGetValue(name, out found)) return found;
                int best = -1;
                foreach (var asm in asms)
                {
                    Type[] types;
                    try { types = asm.GetTypes(); }
                    catch (ReflectionTypeLoadException e) { types = e.Types; }
                    catch { continue; }
                    foreach (var t in types)
                    {
                        if (t == null || t.Name != name && t.FullName != name) continue;
                        int score = t.FullName == name ? 8 : (Unity.Findable(t) ? 4 : 0) + (Discover.IsGameAssembly(asm) ? 2 : 0) + (t.IsNested ? 0 : 1);
                        if (score > best) { best = score; found = t; }
                    }
                }
                return ScriptTypes[name] = found;
            }
        }

        public static object ScriptFind(Dictionary<string, object> a)
        {
            string name = J.Str(a, "name");
            int limit = (int)J.Num(a, "limit", 1);
            var found = ScriptType(name);
            if (found == null) return null;
            var objects = new List<object>();
            var live = new List<object>();
            if (Unity.UObject != null && Unity.UObject.IsAssignableFrom(found) || Unity.IsGodotNodeType(found))
                foreach (var o in Unity.FindAll(found) ?? new object[0]) live.Add(o);
            if (live.Count == 0)
            {
                object one = null;
                try { one = Refs.Instance(found, new Dictionary<string, object>()); }
                catch { }
                if (one != null) live.Add(one);
            }
            foreach (var o in live)
            {
                if (objects.Count >= limit) break;
                objects.Add(J.Obj("id", Id(o), "name", Unity.IsUnityObject(o) || GodotApi.IsObject(o) ? Unity.Name(o) : found.Name));
            }
            return J.Obj("type", "t:" + found.AssemblyQualifiedName, "objects", objects);
        }

        public static object Classes(Dictionary<string, object> a)
        {
            string filter = J.Str(a, "filter").ToLowerInvariant();
            var list = new List<object>();
            // The game's own code first, then engine and system code.
            var asms = new List<Assembly>(AppDomain.CurrentDomain.GetAssemblies());
            asms.Sort((x, y) => (Discover.IsGameAssembly(x) ? 0 : 1).CompareTo(Discover.IsGameAssembly(y) ? 0 : 1));
            foreach (var asm in asms)
            {
                Type[] types;
                try { types = asm.GetTypes(); }
                catch (ReflectionTypeLoadException e) { types = e.Types; }
                catch { continue; }
                foreach (var t in types)
                {
                    try
                    {
                        if (t == null || t.Name.Contains("<") || t.IsNested && !t.IsNestedPublic) continue;
                        if (filter.Length > 0 && t.Name.ToLowerInvariant().IndexOf(filter, StringComparison.Ordinal) < 0) continue;
                        list.Add(J.Obj("id", "t:" + t.AssemblyQualifiedName, "name", t.Name, "ns", t.Namespace ?? "", "assembly", asm.GetName().Name));
                    }
                    catch (TypeLoadException) { continue; }  // broken in the game itself, as in Steamworks.NET
                    if (list.Count >= 500) return J.Obj("classes", list);
                }
            }
            return J.Obj("classes", list);
        }

        // How many objects of each class the game has right now. Null when it has no list of its objects.
        public static object LiveTypes()
        {
            if (Unity.UObject == null && !GodotApi.Present) return null;
            var counts = new Dictionary<Type, int>();
            Action<System.Collections.IEnumerable> count = objects =>
            {
                if (objects == null) return;
                foreach (var o in objects)
                {
                    if (o == null) continue;
                    var t = o.GetType();
                    int n;
                    counts.TryGetValue(t, out n);
                    counts[t] = n + 1;
                }
            };
            var behaviour = Unity.T("UnityEngine.MonoBehaviour");
            if (behaviour != null) count(Unity.CallStatic(Unity.UObject, "FindObjectsOfType", behaviour) as Array);
            // Assets such as item definitions are in no scene.
            var scriptable = Unity.T("UnityEngine.ScriptableObject");
            if (scriptable != null) count(Unity.CallStatic(Unity.T("UnityEngine.Resources"), "FindObjectsOfTypeAll", scriptable) as Array);
            if (GodotApi.Present) count(GodotApi.FindAll(typeof(object), 50000));
            var list = new List<object>();
            foreach (var pair in counts)
            {
                try
                {
                    list.Add(J.Obj("module", pair.Key.Assembly.GetName().Name, "ns", pair.Key.Namespace ?? "",
                                   "name", Dumper.Name(pair.Key), "count", pair.Value));
                }
                catch (TypeLoadException) { }  // broken in the game itself
            }
            return J.Obj("types", list, "partial", false, "note", "");
        }

        public static object ClassInfo(Dictionary<string, object> a)
        {
            var t = TypeOf(J.Str(a, "id"));
            if (t == null) throw new ArgumentException("pick a class");
            var fields = new List<object>();
            var methods = new List<object>();
            var bases = new List<object>();
            foreach (var f in t.GetFields(Unity.All)) fields.Add(J.Obj("name", f.Name, "type", Unity.Friendly(f.FieldType), "static", f.IsStatic));
            foreach (var p in t.GetProperties(Unity.All)) fields.Add(J.Obj("name", p.Name, "type", Unity.Friendly(p.PropertyType), "static", false, "property", true));
            foreach (var m in t.GetMethods(Unity.All))
            {
                if (m.IsSpecialName) continue;
                var ps = new List<object>();
                foreach (var p in m.GetParameters()) ps.Add(Unity.Friendly(p.ParameterType) + " " + p.Name);
                methods.Add(J.Obj("name", m.Name, "returns", Unity.Friendly(m.ReturnType), "params", ps, "static", m.IsStatic));
            }
            for (var b = t.BaseType; b != null; b = b.BaseType) bases.Add(b.FullName);
            return J.Obj("name", t.FullName, "base", bases, "fields", fields, "methods", methods);
        }
    }
}
