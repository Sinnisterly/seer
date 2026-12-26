// Reports every game type in pages ("types", in the runtime's types::to_json shape) and writes
// assemblies.txt (where each assembly came from). Runs off the main thread; it only
// uses reflection, which Unity allows from any thread.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;

namespace Loathe.Bridge
{
    public static class Dumper
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly;

        // One unreadable member (a type from a missing DLL) must not hide the rest.
        static void Guard(List<object> notes, string name, Action read)
        {
            try { read(); }
            catch (Exception e) { notes.Add("could not read " + name + ": " + e.Message); }
        }

        static void Each<T>(List<object> notes, Func<T[]> list, Action<T> read) where T : MemberInfo
        {
            Guard(notes, typeof(T).Name, () => { foreach (var m in list()) Guard(notes, m.Name, () => read(m)); });
        }

        static bool CompilerMade(MemberInfo m)
        {
            return m.Name.StartsWith("<") || m.IsDefined(typeof(System.Runtime.CompilerServices.CompilerGeneratedAttribute), false);
        }

        static string Keyword(Type t)
        {
            return t == typeof(byte) ? "byte" : t == typeof(sbyte) ? "sbyte" : t == typeof(short) ? "short" : t == typeof(ushort) ? "ushort" :
                   t == typeof(uint) ? "uint" : t == typeof(long) ? "long" : t == typeof(ulong) ? "ulong" : "int";
        }

        static string Literal(object v)
        {
            if (v == null) return "null";
            if (v is char) return "'" + Json.Write(v.ToString()).Trim('"') + "'";
            if (v is string) return Json.Write(v);
            if (v is bool) return (bool)v ? "true" : "false";
            return Convert.ToString(v, System.Globalization.CultureInfo.InvariantCulture);
        }

        // "Outer<T>.Inner<U>": a type's name without its namespace.
        internal static string Name(Type t)
        {
            string name = t.Name;
            int tick = name.IndexOf('`');
            if (tick > 0) name = name.Substring(0, tick);
            var outer = t.DeclaringType;
            if (t.IsGenericType)
            {
                var args = t.GetGenericArguments().Skip(outer != null && outer.IsGenericType ? outer.GetGenericArguments().Length : 0).ToArray();
                if (args.Length > 0) name += "<" + string.Join(", ", args.Select(x => Unity.Friendly(x)).ToArray()) + ">";
            }
            return outer == null ? name : Name(outer) + "." + name;
        }

        // The parent's full name, the way its own entry is named. A filled-in generic keeps its arguments.
        static string Full(Type t)
        {
            string name = !t.IsGenericType ? Name(t) : (t.DeclaringType == null ? "" : Name(t.DeclaringType) + ".") + Unity.Friendly(t);
            return string.IsNullOrEmpty(t.Namespace) ? name : t.Namespace + "." + name;
        }

        static string Access(bool pub, bool priv, bool family, bool familyOrAssembly)
        {
            return pub ? "public" : priv ? "private" : family || familyOrAssembly ? "protected" : "internal";
        }

        static string Access(MethodBase m) { return Access(m.IsPublic, m.IsPrivate, m.IsFamily, m.IsFamilyOrAssembly); }

        static List<object> Params(MethodBase m)
        {
            var list = new List<object>();
            foreach (var p in m.GetParameters())
            {
                var t = p.ParameterType;
                var d = J.Obj("name", p.Name);
                if (t.IsByRef)
                {
                    bool isOut = p.IsOut && !p.IsIn;
                    d["type"] = (isOut ? "out " : p.IsIn ? "in " : "ref ") + Unity.Friendly(t.GetElementType());
                    if (isOut) d["out"] = true;
                }
                else d["type"] = Unity.Friendly(t);
                list.Add(d);
            }
            return list;
        }

        static Dictionary<string, object> Member(string name, string type, string access, bool isStatic)
        {
            var d = J.Obj("name", name, "type", type);
            if (access.Length > 0) d["access"] = access;
            if (isStatic) d["static"] = true;
            return d;
        }

        static Dictionary<string, object> Method(MethodBase m, string name)
        {
            var d = J.Obj("name", name, "access", Access(m), "params", Params(m));
            if (m is MethodInfo)
            {
                d["returns"] = Unity.Friendly(((MethodInfo)m).ReturnType);
                if (m.IsStatic) d["static"] = true;
                if (m.IsVirtual && !m.IsFinal) d["virtual"] = true;
                if (m.IsAbstract) d["abstract"] = true;
            }
            else d["constructor"] = true;
            return d;
        }

        static void Members(Dictionary<string, object> type, List<object> notes, Type t)
        {
            var events = new List<object>();
            var fields = new List<object>();
            var properties = new List<object>();
            var methods = new List<object>();
            var staticEvents = new List<object>();
            var eventNames = new HashSet<string>();
            Each(notes, () => t.GetEvents(All), e =>
            {
                eventNames.Add(e.Name);
                var add = e.GetAddMethod(true);
                events.Add(J.Obj("type", Unity.Friendly(e.EventHandlerType), "name", e.Name));
                if (add != null && add.IsStatic) staticEvents.Add(e.Name);
            });
            Each(notes, () => t.GetFields(All), f =>
            {
                if (CompilerMade(f) || eventNames.Contains(f.Name)) return;  // an event keeps its handlers in a field of the same name
                var d = Member(f.Name, Unity.Friendly(f.FieldType), Access(f.IsPublic, f.IsPrivate, f.IsFamily, f.IsFamilyOrAssembly), f.IsStatic && !f.IsLiteral);
                if (f.IsLiteral) { d["const"] = true; d["value"] = Literal(f.GetRawConstantValue()); }
                if (f.IsInitOnly) d["extra"] = J.Obj("readonly", true);
                fields.Add(d);
            });
            Each(notes, () => t.GetProperties(All), p =>
            {
                if (p.Name.StartsWith("<")) return;
                var accessors = p.GetAccessors(true);
                var widest = accessors.OrderBy(x => x.IsPublic ? 0 : x.IsFamily || x.IsFamilyOrAssembly ? 1 : x.IsPrivate ? 3 : 2).FirstOrDefault();
                var d = Member(p.Name, Unity.Friendly(p.PropertyType), widest == null ? "" : Access(widest), widest != null && widest.IsStatic);
                if (p.CanRead) d["get"] = true;
                if (p.CanWrite) d["set"] = true;
                properties.Add(d);
            });
            Each(notes, () => t.GetConstructors(All), c =>
            {
                if (!c.IsStatic && !CompilerMade(c)) methods.Add(Method(c, ".ctor"));
            });
            Each(notes, () => t.GetMethods(All), m =>
            {
                // Property and event accessors are special names; so are operators, which stay.
                if (m.IsSpecialName && !m.Name.StartsWith("op_") || CompilerMade(m)) return;
                methods.Add(Method(m, m.Name));
            });
            if (events.Count > 0) type["events"] = events;
            if (fields.Count > 0) type["fields"] = fields;
            if (properties.Count > 0) type["properties"] = properties;
            if (methods.Count > 0) type["methods"] = methods;
            if (staticEvents.Count > 0) Extra(type)["static_events"] = staticEvents;
        }

        static Dictionary<string, object> Extra(Dictionary<string, object> type)
        {
            if (!type.ContainsKey("extra")) type["extra"] = new Dictionary<string, object>();
            return (Dictionary<string, object>)type["extra"];
        }

        public static Dictionary<string, object> Describe(Type t)
        {
            var notes = new List<object>();
            var type = J.Obj("kind", "class", "name", t.Name);
            Guard(notes, "the name", () =>
            {
                type["module"] = t.Assembly.GetName().Name;
                if (!string.IsNullOrEmpty(t.Namespace)) type["namespace"] = t.Namespace;
                type["name"] = Name(t);
            });
            Guard(notes, "the declaration", () =>
            {
                bool isDelegate = t.BaseType == typeof(MulticastDelegate);
                string kind = t.IsEnum ? "enum" : t.IsValueType ? "struct" : t.IsInterface ? "interface" : isDelegate ? "delegate" : "class";
                type["kind"] = kind;
                Extra(type)["access"] = Access(t.IsPublic || t.IsNestedPublic, t.IsNestedPrivate, t.IsNestedFamily, t.IsNestedFamORAssem);
                if (kind == "class" && (t.IsSealed || t.IsAbstract))
                    Extra(type)["modifiers"] = t.IsSealed && t.IsAbstract ? "static" : t.IsSealed ? "sealed" : "abstract";
                if (!t.IsEnum && t.BaseType != null && t.BaseType != typeof(object) && t.BaseType != typeof(ValueType))
                    type["base"] = Full(t.BaseType);
            });
            if (t.IsEnum)
            {
                var values = new List<object>();
                Guard(notes, "the number type", () => type["underlying"] = Keyword(Enum.GetUnderlyingType(t)));
                // The raw constant keeps every 64-bit value exact.
                Each(notes, () => t.GetFields(BindingFlags.Public | BindingFlags.Static), f =>
                    values.Add(J.Obj("name", f.Name, "value", f.GetRawConstantValue())));
                if (values.Count > 0) type["values"] = values;
            }
            else
            {
                Guard(notes, "interfaces", () =>
                {
                    var inherited = t.BaseType == null ? Type.EmptyTypes : t.BaseType.GetInterfaces();
                    var own = t.GetInterfaces().Where(i => !inherited.Contains(i)).Select(i => (object)Full(i)).ToList();
                    if (own.Count > 0) type["interfaces"] = own;
                });
                Members(type, notes, t);
            }
            if (notes.Count > 0) type["notes"] = notes;
            return type;
        }

        // {module, ns, name} as types() wrote them, or only {full} -> {id: "t:<assembly qualified name>"}, "" when the game has no such type.
        public static object ClassId(Dictionary<string, object> a)
        {
            string module = J.Str(a, "module"), ns = J.Str(a, "ns"), name = J.Str(a, "name"), full = J.Str(a, "full");
            string want = name.Length > 0 ? name : full;
            // The game's own assemblies first: its type wins over an engine type of the same name.
            foreach (var asm in AppDomain.CurrentDomain.GetAssemblies().OrderBy(x => Discover.IsGameAssembly(x) ? 0 : 1))
            {
                if (module.Length > 0 && asm.GetName().Name != module) continue;
                Type[] all;
                try { all = asm.GetTypes(); }
                catch (ReflectionTypeLoadException e) { all = e.Types; }
                catch { continue; }
                foreach (var t in all)
                {
                    if (t == null || name.Length > 0 && (t.Namespace ?? "") != ns) continue;
                    int tick = t.Name.IndexOf('`');
                    // The cheap test first: Name() walks the declaring types.
                    if (want.Contains(tick > 0 ? t.Name.Substring(0, tick) : t.Name)
                        && (name.Length > 0 ? Name(t) == name : Full(t) == full || t.FullName == full || t.AssemblyQualifiedName == full))
                        return J.Obj("id", "t:" + t.AssemblyQualifiedName);
                }
            }
            return J.Obj("id", "");
        }

        static List<Type> paged;  // held from the first page, so the list cannot shift under the reader

        // A page ends after this many types or milliseconds, so other requests get a turn in between.
        internal static int PageTypes = 200;
        const int PageMs = 100;

        public static object Types(Dictionary<string, object> a)
        {
            int from = (int)J.Num(a, "from");
            if (from <= 0 || paged == null) paged = Discover.GameTypes();
            var page = new List<object>();
            var time = System.Diagnostics.Stopwatch.StartNew();
            int i = Math.Max(from, 0);
            while (i < paged.Count && page.Count < PageTypes && (page.Count == 0 || time.ElapsedMilliseconds < PageMs))
                page.Add(Describe(paged[i++]));
            int next = i < paged.Count ? i : -1;
            int total = paged.Count;
            if (next < 0) paged = null;
            return J.Obj("types", page, "next", next, "total", total);
        }

        public static object Run(Dictionary<string, object> a)
        {
            string dir = J.Str(a, "dir");
            if (dir.Length == 0) throw new ArgumentException("no folder given");
            Directory.CreateDirectory(dir);
            string folder = Path.GetFileName(dir.TrimEnd('\\', '/'));
            var files = new List<object>();
            var notes = new List<object>();

            var asm = new StringBuilder("# name | version | file on disk (empty means it was loaded from memory)\n");
            int fromMemory = 0;
            foreach (var x in AppDomain.CurrentDomain.GetAssemblies())
            {
                string loc = "";
                try { loc = x.Location ?? ""; } catch { }
                if (loc.Length == 0) fromMemory++;
                asm.Append(x.GetName().Name).Append(" | ").Append(x.GetName().Version).Append(" | ").Append(loc).Append('\n');
            }
            File.WriteAllText(Path.Combine(dir, "assemblies.txt"), asm.ToString());
            files.Add(folder + "/assemblies.txt");
            if (fromMemory > 0)
                notes.Add(GodotApi.Present ? fromMemory + " assemblies have no file on disk. Godot loads the game's own code from memory, so this is normal."
                                           : fromMemory + " assemblies have no file on disk. They were loaded from memory, often by other mods.");

            notes.Add(Unity.GameObject != null ? "The game's own DLLs are already readable: open the Managed folder in dnSpy or ILSpy for the full code."
                                               : "The game's own DLLs are already readable: open them in dnSpy or ILSpy for the full code.");
            return J.Obj("files", files, "notes", notes);
        }
    }
}
