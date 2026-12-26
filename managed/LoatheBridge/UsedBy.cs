// Which code uses a field, property, method or class. Reads the IL of the game's own methods through
// reflection once, a slice at a time, and keeps who points at what. Nothing in the game runs or changes.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Reflection.Emit;

namespace Loathe.Bridge
{
    public static class UsedBy
    {
        enum Use : byte { Reads, Writes, Maybe, Calls, Creates }

        struct Ref
        {
            public long Target;  // module number and metadata token
            public int From;     // index into methods
            public Use How;
        }

        internal static int SliceMs = 100;
        const int Most = 300;  // rows in one answer

        static readonly OpCode[] One = new OpCode[256], Two = new OpCode[256];
        static readonly object Lock = new object();
        static readonly Dictionary<Module, int> Modules = new Dictionary<Module, int>();
        static readonly Dictionary<long, long> Resolved = new Dictionary<long, long>();
        static List<MethodBase> methods;
        static List<Type> types;
        static List<Ref> refs;
        static Ref[] index;
        static int asmCount = -1, nextType, unreadable;

        static UsedBy()
        {
            foreach (var f in typeof(OpCodes).GetFields(BindingFlags.Public | BindingFlags.Static))
            {
                var op = (OpCode)f.GetValue(null);
                if (op.Size == 1) One[op.Value & 0xFF] = op;
                else Two[op.Value & 0xFF] = op;
            }
        }

        static long Key(MemberInfo m)
        {
            // A member of List<int> and of List<T> is the same code.
            int n;
            if (!Modules.TryGetValue(m.Module, out n)) Modules[m.Module] = n = Modules.Count + 1;
            return ((long)n << 32) | (uint)m.MetadataToken;
        }

        static long Resolve(MethodBase from, int token, Type[] typeArgs, Type[] methodArgs)
        {
            int n;
            if (!Modules.TryGetValue(from.Module, out n)) Modules[from.Module] = n = Modules.Count + 1;
            long at = ((long)n << 32) | (uint)token, key;
            if (Resolved.TryGetValue(at, out key)) return key;
            try
            {
                var m = from.Module.ResolveMember(token, typeArgs, methodArgs);
                var g = m as MethodInfo;
                if (g != null && g.IsGenericMethod) m = g.GetGenericMethodDefinition();
                key = Key(m);
            }
            catch { key = 0; }  // a method of an assembly the game never loaded
            return Resolved[at] = key;
        }

        // Every member one method's code names.
        static IEnumerable<KeyValuePair<long, Use>> Read(MethodBase m)
        {
            var body = m.GetMethodBody();
            var il = body == null ? null : body.GetILAsByteArray();
            if (il == null) yield break;
            var typeArgs = m.DeclaringType != null && m.DeclaringType.IsGenericType ? m.DeclaringType.GetGenericArguments() : null;
            var methodArgs = m.IsGenericMethod ? m.GetGenericArguments() : null;
            for (int i = 0; i < il.Length;)
            {
                var op = il[i] == 0xFE && i + 1 < il.Length ? Two[il[i + 1]] : One[il[i]];
                i += op.Size;
                if (op.Size == 0) yield break;  // not code this reader knows
                switch (op.OperandType)
                {
                    case OperandType.InlineNone: break;
                    case OperandType.ShortInlineBrTarget:
                    case OperandType.ShortInlineI:
                    case OperandType.ShortInlineVar: i += 1; break;
                    case OperandType.InlineVar: i += 2; break;
                    case OperandType.InlineI8:
                    case OperandType.InlineR: i += 8; break;
                    case OperandType.InlineSwitch: i += 4 + 4 * BitConverter.ToInt32(il, i); break;
                    case OperandType.InlineField:
                    case OperandType.InlineMethod:
                    {
                        long key = Resolve(m, BitConverter.ToInt32(il, i), typeArgs, methodArgs);
                        i += 4;
                        if (key == 0) break;
                        var how = op == OpCodes.Stfld || op == OpCodes.Stsfld ? Use.Writes
                                : op == OpCodes.Ldflda || op == OpCodes.Ldsflda ? Use.Maybe
                                : op.OperandType == OperandType.InlineField ? Use.Reads
                                : op == OpCodes.Newobj ? Use.Creates : Use.Calls;
                        yield return new KeyValuePair<long, Use>(key, how);
                        break;
                    }
                    default: i += 4; break;
                }
            }
        }

        static void Start(int assemblies)
        {
            asmCount = assemblies;
            nextType = unreadable = 0;
            index = null;
            methods = new List<MethodBase>();
            refs = new List<Ref>();
            types = new List<Type>();
            // Not GameTypes() itself: it leaves out the classes the compiler makes for lambdas and coroutines.
            foreach (var asm in Discover.GameTypes().Select(t => t.Assembly).Distinct())
            {
                try { types.AddRange(asm.GetTypes()); }
                catch (ReflectionTypeLoadException e) { types.AddRange(e.Types.Where(t => t != null)); }
                catch { }
            }
        }

        // Reads on for one slice. True when the whole game has been read.
        static bool Advance()
        {
            int assemblies = AppDomain.CurrentDomain.GetAssemblies().Length;
            if (types == null || assemblies != asmCount) Start(assemblies);
            if (index != null) return true;
            var time = System.Diagnostics.Stopwatch.StartNew();
            for (int first = nextType; nextType < types.Count; nextType++)
            {
                if (nextType > first && time.ElapsedMilliseconds >= SliceMs) return false;
                var t = types[nextType];
                var all = new List<MethodBase>();
                try
                {
                    all.AddRange(t.GetMethods(Unity.All | BindingFlags.DeclaredOnly));
                    all.AddRange(t.GetConstructors(Unity.All | BindingFlags.DeclaredOnly));
                }
                catch { unreadable++; }
                foreach (var m in all)
                {
                    int from = methods.Count;
                    methods.Add(m);
                    try
                    {
                        foreach (var r in Read(m)) refs.Add(new Ref { Target = r.Key, From = from, How = r.Value });
                    }
                    catch { unreadable++; }
                }
            }
            // Sorted, then neighbors compared: Distinct() on a plain struct takes minutes in a big .NET game.
            refs.Sort((x, y) => x.Target != y.Target ? x.Target.CompareTo(y.Target) : x.From != y.From ? x.From.CompareTo(y.From) : ((byte)x.How).CompareTo((byte)y.How));
            index = refs.Where((r, i) => i == 0 || r.Target != refs[i - 1].Target || r.From != refs[i - 1].From || r.How != refs[i - 1].How).ToArray();
            refs = null;
            return true;
        }

        static IEnumerable<Ref> To(long target)
        {
            int a = 0, b = index.Length;
            while (a < b)
            {
                int mid = (a + b) / 2;
                if (index[mid].Target < target) a = mid + 1;
                else b = mid;
            }
            for (; a < index.Length && index[a].Target == target; a++) yield return index[a];
        }

        // A lambda or coroutine body belongs to the method it was written in: Player+<Regen>d__4.MoveNext is Player.Regen.
        static void Written(MethodBase m, out Type type, out string name)
        {
            type = m.DeclaringType;
            name = m.IsConstructor ? (m.IsStatic ? ".cctor" : ".ctor") : m.Name;
            string from = name;
            while (type != null && type.Name.Contains("<") && type.DeclaringType != null)
            {
                if (!from.StartsWith("<") || from.StartsWith("<>")) from = type.Name;
                type = type.DeclaringType;
            }
            int end = from.IndexOf('>');
            if (from.StartsWith("<") && end > 1) name = from.Substring(1, end - 1);
        }

        static Dictionary<string, object> Row(MethodBase m, string how, string via)
        {
            Type type;
            string name;
            Written(m, out type, out name);
            // The Explorer lists a property, not its accessors.
            if (m.IsSpecialName && (name.StartsWith("get_") || name.StartsWith("set_"))) name = name.Substring(4);
            var row = J.Obj("how", how, "id", "t:" + type.AssemblyQualifiedName, "member", name, "title", type.Name + "." + name,
                            "type", (type.FullName ?? type.Name).Replace('+', '.'));
            if (via.Length > 0) row["via"] = via;
            return row;
        }

        static string Word(Use u)
        {
            return u == Use.Writes ? "writes" : u == Use.Reads ? "reads" : u == Use.Maybe ? "maybe" : u == Use.Creates ? "creates" : "calls";
        }

        // {id: "t:<class>", member?: name, dir?: "from"} -> {ready:false, done, total} until the game has been read, then
        // {ready:true, rows:[{how,id,member,title,type,via?}], more, code, note?}. dir "from" lists what a method itself uses.
        public static object Find(Dictionary<string, object> a)
        {
            lock (Lock)
            {
                string id = J.Str(a, "id"), member = J.Str(a, "member");
                var t = id.StartsWith("t:") ? Unity.ByName(id.Substring(2)) : null;
                if (t == null) throw new ArgumentException("type not found");
                if (t.IsGenericType) t = t.GetGenericTypeDefinition();
                if (!Advance()) return J.Obj("ready", false, "done", nextType, "total", types.Count);

                var rows = new List<object>();
                var seen = new HashSet<string>();
                int more = 0;
                Action<MethodBase, string, string> add = (m, how, via) =>
                {
                    var row = Row(m, how, via);
                    if (!seen.Add(how + row["id"] + "|" + row["member"])) return;
                    if (rows.Count < Most) rows.Add(row);
                    else more++;
                };
                var own = t.GetMembers(Unity.All | BindingFlags.DeclaredOnly);
                var named = own.Where(m => m.Name == member && !(m is Type)).ToList();
                if (member.Length > 0 && named.Count == 0) throw new ArgumentException("that class has no " + member);

                if (J.Str(a, "dir") == "from")
                {
                    var names = new Dictionary<long, MemberInfo>();
                    foreach (var x in types)
                    {
                        try { foreach (var m in x.GetMembers(Unity.All | BindingFlags.DeclaredOnly)) if (!(m is Type)) names[Key(m)] = m; }
                        catch { }
                    }
                    // The method's own body and the lambdas and coroutines written in it.
                    for (int i = 0; i < methods.Count; i++)
                    {
                        Type type;
                        string name;
                        if (methods[i].DeclaringType != t && (methods[i].DeclaringType == null || !methods[i].DeclaringType.Name.Contains("<"))) continue;
                        Written(methods[i], out type, out name);
                        if (type != t || name != member) continue;
                        foreach (var r in Read(methods[i]))
                        {
                            MemberInfo to;
                            if (!names.TryGetValue(r.Key, out to) || to.DeclaringType.Name.Contains("<") || to.Name.Contains("<")) continue;
                            var called = to as MethodBase;
                            if (called != null)
                            {
                                add(called, called.IsSpecialName && called.Name.StartsWith("set_") ? "writes"
                                          : called.IsSpecialName && called.Name.StartsWith("get_") ? "reads" : Word(r.Value), "");
                                continue;
                            }
                            string key = Word(r.Value) + "t:" + to.DeclaringType.AssemblyQualifiedName + "|" + to.Name;
                            if (!seen.Add(key)) continue;
                            if (rows.Count < Most)
                                rows.Add(J.Obj("how", Word(r.Value), "id", "t:" + to.DeclaringType.AssemblyQualifiedName, "member", to.Name,
                                               "title", to.DeclaringType.Name + "." + to.Name, "type", (to.DeclaringType.FullName ?? to.DeclaringType.Name).Replace('+', '.')));
                            else more++;
                        }
                    }
                }
                else
                {
                    Action<MemberInfo, string, string> users = (target, how, via) =>
                    {
                        foreach (var r in To(Key(target))) add(methods[r.From], how ?? Word(r.How), via);
                    };
                    if (member.Length == 0)
                        foreach (var c in own.OfType<ConstructorInfo>()) users(c, null, "");
                    foreach (var m in named)
                    {
                        var p = m as PropertyInfo;
                        if (p != null)
                        {
                            if (p.GetSetMethod(true) != null) Through(p.GetSetMethod(true), "writes", users);
                            if (p.GetGetMethod(true) != null) Through(p.GetGetMethod(true), "reads", users);
                        }
                        else if (m is MethodInfo) Through((MethodInfo)m, null, users);
                        else users(m, null, "");
                    }
                }
                var result = J.Obj("ready", true, "rows", rows, "more", more, "code", true, "unreadable", unreadable);
                if (rows.Count == 0)
                    result["note"] = "Seer looked through the code of the game's own classes. Calls made by name, such as Unity messages, cannot be seen.";
                return result;
            }
        }

        // Code that calls Character.Hurt may reach Player.Hurt when that overrides it.
        static void Through(MethodInfo m, string how, Action<MemberInfo, string, string> users)
        {
            users(m, how, "");
            for (var t = m.DeclaringType.BaseType; m.IsVirtual && t != null && t != typeof(object); t = t.BaseType)
            {
                var b = t.IsGenericType ? t.GetGenericTypeDefinition() : t;
                var types = m.GetParameters().Select(p => p.ParameterType).ToArray();
                MethodInfo up = null;
                try { up = b.GetMethod(m.Name, Unity.All | BindingFlags.DeclaredOnly, null, types, null); } catch { }
                if (up != null && up.IsVirtual) users(up, how, b.Name + "." + m.Name);
            }
        }
    }
}
