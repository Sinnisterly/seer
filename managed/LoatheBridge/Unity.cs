// Reflection access to UnityEngine. The bridge has no compile time reference to
// Unity, so it works on any Unity version that runs Mono.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;

namespace Loathe.Bridge
{
    public static class Unity
    {
        static readonly Dictionary<string, Type> Types = new Dictionary<string, Type>();
        public const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly;

        // Finds a type by full name in any loaded assembly. Cached, including misses.
        public static Type T(string fullName)
        {
            Type t;
            lock (Types)
            {
                if (Types.TryGetValue(fullName, out t)) return t;
            }
            foreach (var asm in AppDomain.CurrentDomain.GetAssemblies())
            {
                try { t = asm.GetType(fullName, false); } catch { t = null; }
                if (t != null) break;
            }
            lock (Types) Types[fullName] = t;
            return t;
        }

        [System.Runtime.InteropServices.DllImport("user32.dll")]
        static extern short GetAsyncKeyState(int key);

        // Left mouse button, read from Windows so it works with either Unity input system.
        public static bool MouseHeld()
        {
            try { return (GetAsyncKeyState(0x01) & 0x8000) != 0; }
            catch { return false; }
        }

        public static Type UObject { get { return T("UnityEngine.Object"); } }
        public static Type GameObject { get { return T("UnityEngine.GameObject"); } }
        public static Type Component { get { return T("UnityEngine.Component"); } }
        public static Type Transform { get { return T("UnityEngine.Transform"); } }

        public static object Get(object target, string prop)
        {
            if (target == null) return null;
            var p = target.GetType().GetProperty(prop, BindingFlags.Public | BindingFlags.Instance);
            return p != null ? p.GetValue(target, null) : null;
        }

        public static object Call(object target, string method, params object[] args)
        {
            if (target == null) return null;
            foreach (var m in target.GetType().GetMethods(BindingFlags.Public | BindingFlags.Instance))
                if (m.Name == method && m.GetParameters().Length == args.Length && !m.IsGenericMethod) return m.Invoke(target, args);
            return null;
        }

        public static object CallStatic(Type t, string method, params object[] args)
        {
            if (t == null) return null;
            foreach (var m in t.GetMethods(BindingFlags.Public | BindingFlags.Static))
            {
                if (m.Name != method || m.IsGenericMethod) continue;
                var ps = m.GetParameters();
                if (ps.Length != args.Length) continue;
                bool ok = true;
                for (int i = 0; i < ps.Length; i++)
                    if (args[i] != null && !ps[i].ParameterType.IsInstanceOfType(args[i])) ok = false;
                if (ok) return m.Invoke(null, args);
            }
            return null;
        }

        // Unity objects compare equal to null once destroyed.
        public static bool Alive(object o)
        {
            return o != null && !o.Equals(null);
        }

        public static bool IsUnityObject(object o)
        {
            return o != null && UObject != null && UObject.IsInstanceOfType(o);
        }

        public static int InstanceId(object o)
        {
            return (int)Call(o, "GetInstanceID");
        }

        public static string Name(object o)
        {
            var n = Get(o, "name") as string;
            return string.IsNullOrEmpty(n) ? o.GetType().Name : n;
        }

        // ---- scenes ---------------------------------------------------------

        public static List<object> Scenes()
        {
            var list = new List<object>();
            var sm = T("UnityEngine.SceneManagement.SceneManager");
            if (sm == null) return list;
            int count = (int)sm.GetProperty("sceneCount").GetValue(null, null);
            for (int i = 0; i < count; i++) list.Add(CallStatic(sm, "GetSceneAt", i));
            return list;
        }

        public static string SceneName(object scene)
        {
            return Get(scene, "name") as string ?? "(scene)";
        }

        public static object[] SceneRoots(object scene)
        {
            return Call(scene, "GetRootGameObjects") as object[] ?? new object[0];
        }

        // Objects kept with DontDestroyOnLoad live in a hidden scene.
        public static List<object> DontDestroyRoots()
        {
            var list = new List<object>();
            var all = CallStatic(T("UnityEngine.Resources"), "FindObjectsOfTypeAll", GameObject) as Array;
            if (all == null) return list;
            foreach (var go in all)
            {
                var tr = Get(go, "transform");
                if (tr == null || Get(tr, "parent") != null) continue;
                if (SceneName(Get(go, "scene")) == "DontDestroyOnLoad") list.Add(go);
            }
            return list;
        }

        public static List<object> Children(object go)
        {
            var list = new List<object>();
            var tr = Get(go, "transform");
            if (tr == null) return list;
            int n = (int)Get(tr, "childCount");
            for (int i = 0; i < n; i++) list.Add(Get(Call(tr, "GetChild", i), "gameObject"));
            return list;
        }

        public static int ChildCount(object go)
        {
            var tr = Get(go, "transform");
            return tr == null ? 0 : (int)Get(tr, "childCount");
        }

        public static object[] Components(object go)
        {
            return Call(go, "GetComponents", Component) as object[] ?? new object[0];
        }

        public static object FindFirst(Type t)
        {
            return CallStatic(UObject, "FindObjectOfType", t);
        }

        public static Array FindAll(Type t)
        {
            return CallStatic(UObject, "FindObjectsOfType", t) as Array;
        }

        // ---- value conversion -----------------------------------------------

        public static object Convert(object v, Type t)
        {
            if (t == typeof(string)) return v == null ? null : System.Convert.ToString(v, CultureInfo.InvariantCulture);
            if (v == null) return t.IsValueType ? Activator.CreateInstance(t) : null;
            if (t == typeof(bool))
            {
                if (v is bool) return v;
                var s = System.Convert.ToString(v, CultureInfo.InvariantCulture).Trim().ToLowerInvariant();
                return s == "true" || s == "1" || s == "on" || s == "yes";
            }
            if (t.IsEnum)
            {
                if (v is string) return Enum.Parse(t, (string)v, true);
                return Enum.ToObject(t, System.Convert.ToInt64(v, CultureInfo.InvariantCulture));
            }
            if (t.IsPrimitive || t == typeof(decimal)) return System.Convert.ChangeType(v, t, CultureInfo.InvariantCulture);
            // Vector2/3/4, Quaternion, Color: "1, 2, 3" or [1, 2, 3]
            var parts = new List<float>();
            var list = v as List<object>;
            if (list != null) foreach (var x in list) parts.Add(System.Convert.ToSingle(x, CultureInfo.InvariantCulture));
            else
                foreach (var p in System.Convert.ToString(v, CultureInfo.InvariantCulture).Trim('(', ')', ' ').Split(','))
                    if (p.Trim().Length > 0) parts.Add(float.Parse(p.Trim(), CultureInfo.InvariantCulture));
            var ctor = FindCtor(t, parts.Count);
            if (ctor != null)
            {
                var args = new object[parts.Count];
                for (int i = 0; i < args.Length; i++) args[i] = parts[i];
                return ctor.Invoke(args);
            }
            throw new ArgumentException("can not turn this value into " + t.Name);
        }

        static ConstructorInfo FindCtor(Type t, int n)
        {
            foreach (var c in t.GetConstructors())
            {
                var ps = c.GetParameters();
                if (ps.Length != n) continue;
                bool ok = true;
                foreach (var p in ps) if (p.ParameterType != typeof(float)) ok = false;
                if (ok) return c;
            }
            return null;
        }

        public static bool Simple(Type t)
        {
            return t.IsPrimitive || t.IsEnum || t == typeof(string) || t == typeof(decimal) || IsVector(t);
        }

        public static bool IsVector(Type t)
        {
            return t.Namespace == "UnityEngine" && (t.Name == "Vector2" || t.Name == "Vector3" || t.Name == "Vector4" ||
                                                   t.Name == "Quaternion" || t.Name == "Color" || t.Name == "Vector2Int" || t.Name == "Vector3Int");
        }

        public static string Friendly(Type t)
        {
            if (t == null) return "";
            if (!t.IsGenericType) return t.Name;
            var name = t.Name;
            int tick = name.IndexOf('`');
            if (tick > 0) name = name.Substring(0, tick);
            var args = t.GetGenericArguments();
            var names = new string[args.Length];
            for (int i = 0; i < args.Length; i++) names[i] = Friendly(args[i]);
            return name + "<" + string.Join(", ", names) + ">";
        }

        public static int Distance(string a, string b)
        {
            a = a.ToLowerInvariant();
            b = b.ToLowerInvariant();
            var d = new int[a.Length + 1, b.Length + 1];
            for (int i = 0; i <= a.Length; i++) d[i, 0] = i;
            for (int j = 0; j <= b.Length; j++) d[0, j] = j;
            for (int i = 1; i <= a.Length; i++)
                for (int j = 1; j <= b.Length; j++)
                    d[i, j] = Math.Min(Math.Min(d[i - 1, j] + 1, d[i, j - 1] + 1), d[i - 1, j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1));
            int dist = d[a.Length, b.Length];
            if (a.Contains(b) || b.Contains(a)) dist = Math.Min(dist, 1);
            return dist;
        }

        // Closest name for a renamed member, or null when nothing is close enough or
        // two names are equally close (a guess there would be a coin flip).
        public static string Closest(string want, IEnumerable<string> names)
        {
            string best = null;
            int bestD = int.MaxValue;
            bool tie = false;
            var seen = new HashSet<string>();
            foreach (var n in names)
            {
                if (!seen.Add(n)) continue;
                int d = Score(want, n);
                if (d < bestD) { bestD = d; best = n; tie = false; }
                else if (d == bestD) tie = true;
            }
            return best != null && !tie && bestD <= Math.Max(2, want.Length / 3) ? best : null;
        }

        // Edit distance, but a long shared prefix ("currentHealth" and "currentHp") counts as close.
        static int Score(string a, string b)
        {
            int d = Distance(a, b);
            int p = 0;
            string la = a.ToLowerInvariant(), lb = b.ToLowerInvariant();
            while (p < la.Length && p < lb.Length && la[p] == lb[p]) p++;
            if (p >= Math.Max(4, Math.Min(la.Length, lb.Length) / 2)) d = Math.Min(d, 2);
            return d;
        }
    }
}
