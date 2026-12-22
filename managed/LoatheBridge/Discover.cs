// Self-finding: search the whole game, and suggest things worth changing
// (health, speed, gold, god mode...) without the user knowing any names.
// Reflection over the game's own assemblies runs on the caller's thread. Only
// the parts that touch Unity objects go through Pump to the main thread.
using System;
using System.Collections.Generic;
using System.Reflection;
using System.Linq;
using System.Text;

namespace Loathe.Bridge
{
    public static class Discover
    {
        // ---- which code belongs to the game ---------------------------------

        static readonly string[] NotGame = {
            "mscorlib", "System", "Mono.", "Unity", "netstandard", "0Harmony", "LoatheBridge", "Microsoft.", "Newtonsoft",
            "DOTween", "I18N", "mcs", "Boo.", "nunit", "HarmonyX", "BepInEx", "MelonLoader", "MelonStartScreen", "Il2CppInterop", "MonoMod", "Mono.Cecil",
            "Godot", "WindowsBase", "Sentry", "FMOD", "Steamworks.NET", "Facepunch"
        };

        public static bool IsGameAssembly(Assembly a)
        {
            string n = a.GetName().Name;
            foreach (var p in NotGame) if (n.StartsWith(p, StringComparison.OrdinalIgnoreCase)) return false;
            return n.IndexOf("steamworks", StringComparison.OrdinalIgnoreCase) < 0;
        }

        static List<Type> gameTypes;
        static int gameAsmCount = -1;

        public static List<Type> GameTypes()
        {
            var asms = AppDomain.CurrentDomain.GetAssemblies();
            if (gameTypes != null && asms.Length == gameAsmCount) return gameTypes;
            var list = new List<Type>();
            foreach (var asm in asms)
            {
                if (!IsGameAssembly(asm)) continue;
                Type[] types;
                try { types = asm.GetTypes(); }
                catch (ReflectionTypeLoadException e) { types = e.Types; }
                catch { continue; }
                foreach (var t in types)
                    if (t != null && !t.Name.Contains("<") && !t.Name.StartsWith("__")) list.Add(t);
            }
            gameTypes = list;
            gameAsmCount = asms.Length;
            return list;
        }

        // ---- search ---------------------------------------------------------

        public static object Search(Dictionary<string, object> a)
        {
            string q = J.Str(a, "query").Trim();
            if (q.Length < 2) throw new ArgumentException("type at least 2 letters");
            string ql = q.ToLowerInvariant();
            var results = new List<object>();

            // Objects in the scenes (main thread).
            var objects = Pump.Run(() => SearchObjects(ql)) as List<object>;
            if (objects != null) results.AddRange(objects);

            // Classes and members (any thread).
            // Values (fields and properties) get their own budget so a long list of methods cannot push them out.
            int classes = 0;
            var members = new List<MemberInfo>();
            foreach (var t in GameTypes())
            {
                if (classes < 60 && t.Name.ToLowerInvariant().Contains(ql))
                {
                    classes++;
                    results.Add(J.Obj("group", "class", "id", "t:" + t.AssemblyQualifiedName, "title", t.Name,
                                      "subtitle", Where(t), "kind", Kind(t)));
                }
                foreach (var m in t.GetMembers(Unity.All))
                {
                    if (m.DeclaringType != t) continue;
                    if (Explorer.Hidden(m)) continue;
                    if (m.Name.Contains("<") || m.Name.StartsWith("get_") || m.Name.StartsWith("set_") || m.Name.StartsWith("add_") || m.Name.StartsWith("remove_")) continue;
                    if (!(m is FieldInfo || m is PropertyInfo || m is MethodInfo)) continue;
                    if (!m.Name.ToLowerInvariant().Contains(ql)) continue;
                    members.Add(m);
                }
            }
            // Rank before truncation so common substrings cannot crowd out exact matches.
            int values = 0, methods = 0;
            foreach (var m in members.OrderBy(x => x.Name.Equals(q, StringComparison.OrdinalIgnoreCase) ? 0 :
                x.Name.EndsWith(q, StringComparison.OrdinalIgnoreCase) ? 1 : 2).ThenBy(x => x.Name.Length))
            {
                if (m is MethodInfo ? methods++ >= 80 : values++ >= 120) continue;
                var t = m.DeclaringType;
                results.Add(J.Obj("group", "member", "id", "t:" + t.AssemblyQualifiedName, "member", m.Name, "title", t.Name + "." + m.Name,
                                  "subtitle", MemberText(m), "kind", m is MethodInfo ? "method" : m is PropertyInfo ? "property" : "field"));
            }
            return J.Obj("results", results, "query", q);
        }

        static List<object> SearchObjects(string ql)
        {
            var found = new List<object>();
            int visited = 0;
            var stack = new Stack<KeyValuePair<object, string>>();
            if (GodotApi.Present)
            {
                var root = GodotApi.Root();
                if (root != null) stack.Push(new KeyValuePair<object, string>(root, ""));
            }
            foreach (var s in Unity.Scenes())
                foreach (var go in Unity.SceneRoots(s)) stack.Push(new KeyValuePair<object, string>(go, Unity.SceneName(s)));
            foreach (var go in Unity.DontDestroyRoots()) stack.Push(new KeyValuePair<object, string>(go, "DontDestroyOnLoad"));
            while (stack.Count > 0 && visited < 50000 && found.Count < 100)
            {
                var kv = stack.Pop();
                visited++;
                if (!Unity.Alive(kv.Key)) continue;
                string name = Unity.Name(kv.Key);
                string path = kv.Value + "/" + name;
                if (name.ToLowerInvariant().Contains(ql))
                    found.Add(J.Obj("group", "object", "id", Explorer.Id(kv.Key), "title", name, "subtitle", path,
                                    "kind", GodotApi.IsObject(kv.Key) ? kv.Key.GetType().Name : "GameObject"));
                foreach (var c in GodotApi.IsNode(kv.Key) ? GodotApi.Children(kv.Key) : Unity.Children(kv.Key)) stack.Push(new KeyValuePair<object, string>(c, path));
            }
            return found;
        }

        static string Where(Type t)
        {
            return (string.IsNullOrEmpty(t.Namespace) ? "" : t.Namespace + " / ") + t.Assembly.GetName().Name;
        }

        static string Kind(Type t)
        {
            if (Unity.Component != null && Unity.Component.IsAssignableFrom(t)) return "Component";
            if (Unity.IsGodotNodeType(t)) return "Node";
            if (t.IsEnum) return "enum";
            if (t.IsValueType) return "struct";
            return "class";
        }

        static string MemberText(MemberInfo m)
        {
            var f = m as FieldInfo;
            if (f != null) return (f.IsStatic ? "static " : "") + Unity.Friendly(f.FieldType);
            var p = m as PropertyInfo;
            if (p != null) return Unity.Friendly(p.PropertyType) + " property";
            var mi = (MethodInfo)m;
            var ps = new List<string>();
            foreach (var x in mi.GetParameters()) ps.Add(Unity.Friendly(x.ParameterType));
            return (mi.IsStatic ? "static " : "") + Unity.Friendly(mi.ReturnType) + " (" + string.Join(", ", ps.ToArray()) + ")";
        }

        // ---- discover -------------------------------------------------------

        class Cat
        {
            public string Id, Label, Hint;
            public string[] Words;
            public bool Actions;  // also look for methods like SetGodMode
        }

        static readonly Cat[] Cats = {
            new Cat { Id = "health", Label = "Health", Hint = "Freeze it to stop taking damage", Words = new[] { "health", "hp", "hitpoints", "life" } },
            new Cat { Id = "stamina", Label = "Stamina and energy", Hint = "Freeze it to never get tired", Words = new[] { "stamina", "energy", "fatigue" } },
            new Cat { Id = "mana", Label = "Mana and magic", Hint = "Freeze it for unlimited spells", Words = new[] { "mana", "eitr", "magic" } },
            new Cat { Id = "speed", Label = "Movement speed", Hint = "Raise it to move faster", Words = new[] { "speed", "sprint", "walk", "run", "swim", "acceleration" } },
            new Cat { Id = "jump", Label = "Jumping", Hint = "Raise it to jump higher", Words = new[] { "jump" } },
            new Cat { Id = "carry", Label = "Carry weight", Hint = "Raise it to carry more", Words = new[] { "carry", "weight", "encumbrance", "capacity" } },
            new Cat { Id = "money", Label = "Money", Hint = "Set it to what you want", Words = new[] { "gold", "money", "coins", "coin", "cash", "currency", "credits" } },
            new Cat { Id = "damage", Label = "Damage", Hint = "Scale it to hit harder", Words = new[] { "damage", "attack" } },
            new Cat { Id = "defense", Label = "Armor and defense", Hint = "Raise it to take less damage", Words = new[] { "armor", "armour", "defense", "defence", "resist" } },
            new Cat { Id = "xp", Label = "Experience and skills", Hint = "Raise it to level up", Words = new[] { "xp", "experience", "exp", "skill", "level" } },
            new Cat { Id = "ammo", Label = "Ammo", Hint = "Freeze it for unlimited ammo", Words = new[] { "ammo", "bullets", "magazine", "clip" } },
            new Cat { Id = "cooldown", Label = "Cooldowns", Hint = "Set to 0 for no waiting", Words = new[] { "cooldown", "recharge" } },
            new Cat { Id = "cheats", Label = "Built-in cheats and debug", Hint = "Developers often leave these in", Words = new[] { "god", "invincible", "invulnerable", "immortal", "noclip", "fly", "debug", "cheat", "nocost", "ghostmode" }, Actions = true },
            new Cat { Id = "time", Label = "Time of day", Hint = "Change the time or stop it", Words = new[] { "timeofday", "daytime", "daylength", "dayfraction" } },
            new Cat { Id = "gravity", Label = "Gravity", Hint = "Lower it to float", Words = new[] { "gravity" } },
        };

        static readonly string[] PlayerWords = { "player", "hero", "character", "localplayer", "avatar", "pawn" };

        // m_runSpeed -> run speed; splits camelCase and snake_case into lower words.
        static List<string> Words(string name)
        {
            var list = new List<string>();
            var sb = new StringBuilder();
            string n = name.StartsWith("m_") || name.StartsWith("s_") ? name.Substring(2) : name.TrimStart('_');
            for (int i = 0; i < n.Length; i++)
            {
                char c = n[i];
                if (c == '_' || c == ' ')
                {
                    if (sb.Length > 0) { list.Add(sb.ToString()); sb.Length = 0; }
                    continue;
                }
                if (char.IsUpper(c) && sb.Length > 0 && (i + 1 < n.Length && char.IsLower(n[i + 1]) || !char.IsUpper(n[i - 1])))
                {
                    list.Add(sb.ToString());
                    sb.Length = 0;
                }
                sb.Append(char.ToLowerInvariant(c));
            }
            if (sb.Length > 0) list.Add(sb.ToString());
            return list;
        }

        static bool Getter(string n)
        {
            foreach (var pre in new[] { "Is", "Has", "Get", "In", "Can", "Should" })
                if (n.Length > pre.Length && n.StartsWith(pre) && char.IsUpper(n[pre.Length])) return true;
            return false;
        }

        // Unity and engine callbacks. Calling them from outside does nothing useful or breaks state.
        static readonly string[] Lifecycle = { "Update", "Setup", "Awake", "Start", "On", "Fixed", "Late", "RPC_", "Reset", "Init", "Load", "Save", "Destroy", "Create" };

        static bool IsLifecycle(string n)
        {
            foreach (var p in Lifecycle)
                if (n.StartsWith(p) && (n.Length == p.Length || p.EndsWith("_") || char.IsUpper(n[p.Length]))) return true;
            return false;
        }

        public static string Plain(string name)
        {
            return string.Join(" ", Words(name).ToArray());
        }

        static Cat Match(string name)
        {
            var words = Words(name);
            string joined = string.Join("", words.ToArray()).Replace("concurrency", "");  // not a currency
            foreach (var c in Cats)
                foreach (var w in c.Words)
                    if (words.Contains(w) || w.Length >= 7 && joined.Contains(w)) return c;
            return null;
        }

        static bool Numeric(Type t)
        {
            return t == typeof(float) || t == typeof(double) || t == typeof(int) || t == typeof(long) || t == typeof(short) ||
                   t == typeof(uint) || t == typeof(ulong) || t == typeof(ushort) || t == typeof(byte) || t == typeof(bool);
        }

        // How to reach a live object of type t: a static "instance" style member, or the first one in the scene.
        public static string InstanceHow(Type t)
        {
            for (var b = t; b != null && b != typeof(object); b = b.BaseType)
            {
                foreach (var f in b.GetFields(Unity.All))
                    if (f.IsStatic && t.IsAssignableFrom(f.FieldType) && LooksSingleton(f.Name)) return "static:" + f.Name;
                foreach (var p in b.GetProperties(Unity.All))
                {
                    var g = p.GetGetMethod(true);
                    if (g != null && g.IsStatic && t.IsAssignableFrom(p.PropertyType) && LooksSingleton(p.Name)) return "static:" + p.Name;
                }
            }
            // Character has no "local" member, but Player (a Character) has m_localPlayer: use that one,
            // not whichever character Unity finds first.
            foreach (var sub in GameTypes())
            {
                if (sub == t || !t.IsAssignableFrom(sub)) continue;
                foreach (var f in sub.GetFields(Unity.All))
                    if (f.IsStatic && f.DeclaringType == sub && sub.IsAssignableFrom(f.FieldType) && LooksSingleton(f.Name))
                        return "static:" + sub.AssemblyQualifiedName + "::" + f.Name;
            }
            if (Unity.Findable(t)) return "first";
            // Plain .NET: the object usually hangs off another class, like World.LocalPlayer.
            string any = null;
            foreach (var holder in GameTypes())
            {
                if (holder.IsGenericTypeDefinition) continue;
                foreach (var f in holder.GetFields(Unity.All))
                {
                    if (!f.IsStatic || f.IsLiteral || f.Name.Contains("<") || !t.IsAssignableFrom(f.FieldType)) continue;
                    string how = "static:" + holder.AssemblyQualifiedName + "::" + f.Name;
                    if (LooksSingleton(f.Name)) return how;
                    if (any == null) any = how;
                }
            }
            return any;
        }

        static bool LooksSingleton(string n)
        {
            string l = n.ToLowerInvariant();
            return l.Contains("instance") || l.Contains("local") || l.Contains("singleton") || l == "current" || l == "m_current" || l == "main";
        }

        // GetHealth() with SetHealth(float): the value the game really uses, even when no field shows it.
        static void Accessors(Type t, bool playerish, Dictionary<Type, string> how, List<Dictionary<string, object>> hits)
        {
            foreach (var get in t.GetMethods(Unity.All))
            {
                if (!get.Name.StartsWith("Get") || get.Name.Length < 4 || get.IsSpecialName || get.IsGenericMethod || get.GetParameters().Length != 0) continue;
                if (!Numeric(get.ReturnType) || get.DeclaringType != t) continue;
                string name = get.Name.Substring(3);
                var cat = Match(name);
                if (cat == null || cat.Id == "cheats") continue;
                MethodInfo set = null;
                foreach (var x in t.GetMethods(Unity.All))
                    if (x.Name == "Set" + name && x.GetParameters().Length == 1 && x.GetParameters()[0].ParameterType == get.ReturnType) { set = x; break; }
                if (set == null) continue;
                string inst = "static";
                if (!get.IsStatic)
                {
                    if (!how.TryGetValue(t, out inst)) { inst = InstanceHow(t); how[t] = inst; }
                    if (inst == null) continue;
                }
                int score = (playerish ? 40 : 0) + (inst.StartsWith("static:") ? 25 : 0) + 22 - Words(name).Count;
                var r = new Dictionary<string, object>
                {
                    { "assembly", t.Assembly.GetName().Name }, { "ns", t.Namespace ?? "" }, { "class", t.Name },
                    { "getter", get.Name }, { "setter", set.Name }, { "type", get.ReturnType.Name }, { "instance", inst },
                };
                hits.Add(J.Obj("category", cat.Id, "label", Plain(name), "owner", t.Name, "member", get.Name + " / " + set.Name, "kind", "accessor",
                               "type", Unity.Friendly(get.ReturnType), "action", false, "score", (long)score, "ref", r, "argType", "", "_t", t));
            }
        }

        // Walk stored references only. Avoid evaluating arbitrary properties or enumerators.
        static string StoredName(FieldInfo f)
        {
            if (!f.Name.StartsWith("<")) return f.Name;
            int end = f.Name.IndexOf('>');
            return end > 1 && f.Name.EndsWith("k__BackingField") ? f.Name.Substring(1, end - 1) : null;
        }

        static bool StateName(string name)
        {
            string n = name.ToLowerInvariant();
            return LooksSingleton(n) || n.Contains("player") || n.Contains("state") ||
                n.Contains("world") || n.Contains("hero") || n.Contains("character") ||
                n.Contains("combat") || n.Contains("stats") || n.Contains("inventory");
        }

        // The object a player's health sits on, as in Player.Creature. Whole words, so "community"
        // is not a unit, and only one object: a list of every entity would use up the walk.
        static bool Body(FieldInfo f, string name)
        {
            if (typeof(System.Collections.IEnumerable).IsAssignableFrom(f.FieldType)) return false;
            var words = Words(name);
            return words.Contains("creature") || words.Contains("actor") || words.Contains("unit") || words.Contains("entity");
        }

        internal static void Nested(IEnumerable<FieldInfo> roots, List<Dictionary<string, object>> hits)
        {
            var pending = new Queue<Tuple<object,string,int>>();
            var seen = new HashSet<object>(new IdentityComparer());
            int budget = 4096, limit = hits.Count + 256;
            foreach (var f in roots.Take(96))
            {
                try
                {
                    var v = f.GetValue(null);
                    if (v != null) pending.Enqueue(Tuple.Create(v, "static:" + f.DeclaringType.FullName + "::" + StoredName(f), 1));
                }
                catch (Exception) { }
            }
            while (pending.Count > 0 && budget > 0 && hits.Count < limit)
            {
                var node = pending.Dequeue();
                object o = node.Item1;
                if (o == null || node.Item3 > 9 || !seen.Add(o)) continue;
                var t = o.GetType();
                if (Refs.Keyed(t))
                {
                    try
                    {
                        foreach (var entry in Refs.Entries(o, Math.Min(64, budget)))
                        {
                            --budget;
                            pending.Enqueue(Tuple.Create(entry.Value, node.Item2 + entry.Key, node.Item3 + 1));
                        }
                    }
                    catch (InvalidOperationException) { } // Changed during enumeration.
                    continue;
                }
                if (t.IsArray || (t.IsGenericType && t.GetGenericTypeDefinition() == typeof(List<>)))
                {
                    var list = (System.Collections.IList)o;
                    if (t.IsArray && t.GetArrayRank() != 1) continue;
                    for (int i = 0; i < Math.Min(64, list.Count) && --budget > 0; ++i)
                        pending.Enqueue(Tuple.Create(list[i], node.Item2 + "[" + i + "]", node.Item3 + 1));
                    continue;
                }
                if (!IsGameAssembly(t.Assembly) || t.IsValueType || t.IsNested || t.IsGenericType) continue;
                foreach (var f in t.GetFields(Unity.All))
                {
                    if (--budget <= 0 || hits.Count >= limit) break;
                    if (f.IsStatic) continue;
                    var name = StoredName(f);
                    if (name == null) continue;
                    try
                    {
                        if (!Numeric(f.FieldType))
                        {
                            if (!f.FieldType.IsValueType && (StateName(name) || Body(f, name) || Refs.Keyed(f.FieldType)))
                                pending.Enqueue(Tuple.Create(f.GetValue(o), node.Item2 + "." + name, node.Item3 + 1));
                            continue;
                        }
                        var cat = Match(name);
                        if (cat == null || f.IsInitOnly) continue;
                        string kind = name == f.Name ? "field" : "property";
                        if (kind == "property" && t.GetProperty(name, Unity.All)?.GetSetMethod(true) == null) continue;
                        var r = J.Obj("assembly", t.Assembly.GetName().Name, "ns", t.Namespace ?? "", "class", t.Name,
                            kind, name, "type", f.FieldType.Name, "instance", node.Item2);
                        hits.Add(J.Obj("category", cat.Id, "label", Plain(name), "owner", node.Item2.Substring(node.Item2.IndexOf("::") + 2),
                            "member", name, "kind", kind, "type", Unity.Friendly(f.FieldType), "action", false,
                            "score", 85L - node.Item3, "ref", r, "argType", ""));
                    }
                    catch (Exception) { }
                }
            }
        }

        sealed class IdentityComparer : IEqualityComparer<object>
        {
            public new bool Equals(object a, object b) { return ReferenceEquals(a, b); }
            public int GetHashCode(object o) { return System.Runtime.CompilerServices.RuntimeHelpers.GetHashCode(o); }
        }

        public static object Run(Dictionary<string, object> a)
        {
            var hits = new List<Dictionary<string, object>>();
            var how = new Dictionary<Type, string>();
            foreach (var t in GameTypes())
            {
                if (t.IsEnum || t.IsInterface || t.ContainsGenericParameters) continue;
                bool playerish = false;
                foreach (var w in PlayerWords) if (t.Name.ToLowerInvariant().Contains(w)) playerish = true;
                foreach (var m in t.GetMembers(Unity.All))
                {
                    if (m.Name.Contains("<") || Explorer.Hidden(m)) continue;
                    var cat = Match(m.Name);
                    if (cat == null) continue;
                    Type vt = null;
                    bool isStatic = false, writable = true, action = false;
                    var f = m as FieldInfo;
                    var p = m as PropertyInfo;
                    var mi = m as MethodInfo;
                    if (f != null) { vt = f.FieldType; isStatic = f.IsStatic; writable = !f.IsLiteral && !f.IsInitOnly; }
                    else if (p != null)
                    {
                        var g = p.GetGetMethod(true);
                        if (g == null || p.GetIndexParameters().Length > 0) continue;
                        vt = p.PropertyType; isStatic = g.IsStatic; writable = p.GetSetMethod(true) != null;
                    }
                    else if (mi != null && cat.Actions && !mi.IsSpecialName && !mi.IsGenericMethod)
                    {
                        var ps = mi.GetParameters();
                        if (ps.Length > 1 || ps.Length == 1 && ps[0].ParameterType != typeof(bool)) continue;
                        // IsDebugFlying() and friends only report a state. Calling them does nothing.
                        if (ps.Length == 0 && mi.ReturnType != typeof(void) && Getter(mi.Name)) continue;
                        if (IsLifecycle(mi.Name)) continue;
                        action = true;
                        isStatic = mi.IsStatic;
                    }
                    else continue;
                    if (!action && (vt == null || !Numeric(vt) || !writable)) continue;

                    string inst = "static";
                    if (!isStatic)
                    {
                        if (!how.TryGetValue(t, out inst)) { inst = InstanceHow(t); how[t] = inst; }
                        if (inst == null) continue;  // nothing to reach a live one with
                    }
                    // A switch you can flip (m_godMode) beats a method that does the same (SetGodMode).
                    int score = (playerish ? 40 : 0) + (inst != null && inst.StartsWith("static:") ? 25 : 0) + (isStatic ? 5 : 0) +
                                (vt == typeof(float) || vt == typeof(int) ? 10 : 0) + (action ? 10 : 0) +
                                (cat.Id == "cheats" && vt == typeof(bool) ? 20 : 0) - Words(m.Name).Count;
                    string kind = f != null ? "field" : p != null ? "property" : "method";
                    var r = new Dictionary<string, object>
                    {
                        { "assembly", t.Assembly.GetName().Name }, { "ns", t.Namespace ?? "" }, { "class", t.Name }, { kind, m.Name },
                    };
                    if (vt != null) r["type"] = vt.Name;
                    if (mi != null)
                    {
                        r["params"] = (long)mi.GetParameters().Length;
                        var signature = new List<object>();
                        foreach (var p2 in mi.GetParameters()) signature.Add(Unity.Friendly(p2.ParameterType));
                        r["signature"] = signature;
                    }
                    if (!isStatic) r["instance"] = inst;
                    else r["instance"] = "static";
                    hits.Add(J.Obj("category", cat.Id, "label", Plain(m.Name), "owner", t.Name, "member", m.Name, "kind", kind,
                                   "type", vt != null ? Unity.Friendly(vt) : "action", "action", action, "score", (long)score, "ref", r,
                                   "argType", mi != null && mi.GetParameters().Length == 1 ? "bool" : "", "_t", t));
                }
                Accessors(t, playerish, how, hits);
            }
            var roots = GameTypes().Where(t => !t.ContainsGenericParameters && !t.IsNested)
                .SelectMany(t => t.GetFields(BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly))
                .Where(f => !f.FieldType.IsValueType && StoredName(f) != null && (StateName(StoredName(f)) || Refs.Keyed(f.FieldType)))
                .OrderByDescending(f => StateName(f.DeclaringType.Name) || f.DeclaringType.Name.EndsWith("RunManager"))
                .ToArray();
            Pump.Run(() => { Nested(roots, hits); return null; });
            foreach (var hit in hits)
            {
                var words = Words((string)hit["member"]);
                var path = J.Str((Dictionary<string, object>)hit["ref"], "instance", "");
                long bonus = words.Count == 1 ? 30 : words.Contains("current") ? 20 : 0;
                if (path.IndexOf("localPlayer", StringComparison.OrdinalIgnoreCase) >= 0) bonus += 12;
                if (path.Contains("Players[")) bonus += 8;
                hit["score"] = (long)hit["score"] + bonus - words.Count;
            }
            hits.Sort((x, y) => {
                int rank = ((long)y["score"]).CompareTo((long)x["score"]);
                if (rank != 0) return rank;
                return string.CompareOrdinal((string)x["owner"] + "." + x["member"], (string)y["owner"] + "." + y["member"]);
            });

            // Keep the best few per category, then read their current values on the main thread.
            var per = new Dictionary<string, int>();
            var keep = new List<Dictionary<string, object>>();
            var routes = new HashSet<string>();
            foreach (var h in hits)
            {
                var target = (Dictionary<string, object>)h["ref"];
                var path = J.Str(target, "instance", "");
                var ns = J.Str(target, "ns", "");
                var owner = (ns.Length == 0 ? "" : ns + ".") + J.Str(target, "class", "");
                if (path.StartsWith("static:") && !path.Contains("::")) path = "static:" + owner + "::" + path.Substring(7);
                if (!routes.Add(J.Str(target, "assembly", "") + "|" + owner + "|" + path + "|" + h["member"])) continue;
                string c = (string)h["category"];
                int n;
                per.TryGetValue(c, out n);
                if (n >= 10) continue;
                per[c] = n + 1;
                keep.Add(h);
            }
            Pump.Run(() =>
            {
                foreach (var h in keep)
                {
                    h.Remove("_t");
                    if ((bool)h["action"]) { h["live"] = true; continue; }
                    try
                    {
                        var v = Refs.Read((Dictionary<string, object>)h["ref"]);
                        h["value"] = v;
                        h["live"] = v != null;
                    }
                    catch { h["live"] = false; }
                }
                return null;
            });

            var cats = new List<object>();
            foreach (var c in Cats)
            {
                var items = new List<object>();
                foreach (var h in keep) if ((string)h["category"] == c.Id) items.Add(h);
                if (items.Count > 0) cats.Add(J.Obj("id", c.Id, "label", c.Label, "hint", c.Hint, "items", items));
            }
            return J.Obj("categories", cats, "scanned", (long)GameTypes().Count);
        }
    }
}
