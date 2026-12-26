// The world layer: the camera, the player, objects of chosen classes, game lists and
// their pictures, for Unity and Godot C#. Everything here runs on the game's thread.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;

namespace Loathe.Bridge
{
    internal static class World
    {
        const int MaxThings = 200, MaxRows = 5000;

        // ---- reflection helpers ---------------------------------------------

        // Reflection is resolved once per (type, name): these run for every thing on every read.
        static readonly Dictionary<KeyValuePair<Type, string>, Func<object, object>> Getters = new Dictionary<KeyValuePair<Type, string>, Func<object, object>>();
        static readonly Dictionary<KeyValuePair<Type, string>, MethodInfo> Methods = new Dictionary<KeyValuePair<Type, string>, MethodInfo>();

        static Func<object, object> Typed<T, V>(MethodInfo get)
        {
            var d = (Func<T, V>)Delegate.CreateDelegate(typeof(Func<T, V>), get);
            return o => d((T)o);
        }

        static Func<object, object> Resolve(Type type, string name)
        {
            for (var t = type; t != null; t = t.BaseType)
            {
                var f = t.GetField(name, Unity.All);
                if (f != null) return o => f.GetValue(f.IsStatic ? null : o);
                var p = t.GetProperty(name, Unity.All);
                if (p == null || p.GetIndexParameters().Length != 0) continue;
                var get = p.GetGetMethod(true);
                if (get == null) continue;
                if (!get.IsStatic && !t.IsValueType)
                {
                    try
                    {
                        var make = typeof(World).GetMethod("Typed", BindingFlags.Static | BindingFlags.NonPublic).MakeGenericMethod(t, get.ReturnType);
                        return (Func<object, object>)make.Invoke(null, new object[] { get });
                    }
                    catch { }
                }
                return o => get.Invoke(get.IsStatic ? null : o, null);
            }
            return null;
        }

        static object Member(object o, string name)
        {
            if (o == null) return null;
            var key = new KeyValuePair<Type, string>(o.GetType(), name);
            Func<object, object> get;
            if (!Getters.TryGetValue(key, out get)) Getters[key] = get = Resolve(key.Key, name);
            return get == null ? null : get(o);
        }

        // A public instance method picked by name and parameter count, resolved once.
        static object Invoke(object o, string name, params object[] args)
        {
            if (o == null) return null;
            var key = new KeyValuePair<Type, string>(o.GetType(), name + "/" + args.Length);
            MethodInfo method;
            if (!Methods.TryGetValue(key, out method))
            {
                foreach (var m in key.Key.GetMethods(BindingFlags.Public | BindingFlags.Instance))
                    if (m.Name == name && !m.IsGenericMethod && m.GetParameters().Length == args.Length) { method = m; break; }
                Methods[key] = method;
            }
            return method == null ? null : method.Invoke(o, args);
        }

        static MethodInfo godotValid;

        static bool Alive(object o)
        {
            if (o == null) return false;
            if (!GodotApi.IsObject(o)) return !o.Equals(null);
            if (godotValid == null)
                foreach (var m in GodotApi.GObject.GetMethods(BindingFlags.Public | BindingFlags.Static))
                    if (m.Name == "IsInstanceValid" && m.GetParameters().Length == 1) godotValid = m;
            return godotValid != null && (bool)godotValid.Invoke(null, new[] { o });
        }

        // Neither Unity nor Godot: there is no camera or world to read.
        static bool NoWorld { get { return !GodotApi.Present && Unity.T("UnityEngine.Camera") == null; } }

        static object Path(object o, string path)
        {
            foreach (var part in path.Split('.'))
            {
                if (o == null || (Unity.IsUnityObject(o) && !Unity.Alive(o))) return null;
                o = Member(o, part);
            }
            return o;
        }

        static void SetProp(object o, string name, object value)
        {
            var p = o.GetType().GetProperty(name, BindingFlags.Public | BindingFlags.Instance);
            if (p != null) p.SetValue(o, value, null);
        }

        static object Component(object o, Type type, string method = "GetComponent")
        {
            if (o == null || type == null) return null;
            var key = new KeyValuePair<Type, string>(o.GetType(), method + "(Type)");
            MethodInfo get;
            if (!Methods.TryGetValue(key, out get))
            {
                foreach (var m in key.Key.GetMethods(BindingFlags.Public | BindingFlags.Instance))
                {
                    var ps = m.GetParameters();
                    if (m.Name == method && !m.IsGenericMethod && ps.Length == 1 && ps[0].ParameterType == typeof(Type)) { get = m; break; }
                }
                Methods[key] = get;
            }
            var found = get == null ? null : get.Invoke(o, new object[] { type });
            return Alive(found) ? found : null;
        }

        static double D(object v) { return Convert.ToDouble(v, CultureInfo.InvariantCulture); }

        static double[] Vec(object v)
        {
            if (v == null) return null;
            bool godot = Member(v, "X") != null;
            var z = Member(v, godot ? "Z" : "z");
            return new[] { D(Member(v, godot ? "X" : "x")), D(Member(v, godot ? "Y" : "y")), z == null ? 0.0 : D(z) };
        }

        static List<object> L(double[] v) { return new List<object> { v[0], v[1], v[2] }; }

        static double[] Array3(object list)
        {
            var l = list as List<object>;
            if (l == null || l.Count != 3) return null;
            var v = new[] { D(l[0]), D(l[1]), D(l[2]) };
            foreach (var n in v)
                if (double.IsNaN(n) || double.IsInfinity(n)) return null;
            return v;
        }

        // ---- object keys ----------------------------------------------------

        sealed class Key { public long Id; }
        static readonly Dictionary<long, WeakReference> Known = new Dictionary<long, WeakReference>();
        static readonly System.Runtime.CompilerServices.ConditionalWeakTable<object, Key> Plain =
            new System.Runtime.CompilerServices.ConditionalWeakTable<object, Key>();
        static long nextPlain = 1L << 40;

        public static long KeyOf(object o)
        {
            long id;
            if (GodotApi.IsObject(o)) id = unchecked((long)Convert.ToUInt64(Invoke(o, "GetInstanceId"), CultureInfo.InvariantCulture));
            else if (Unity.IsUnityObject(o)) id = Convert.ToInt64(Invoke(o, "GetInstanceID"), CultureInfo.InvariantCulture);
            else id = Plain.GetValue(o, _ => new Key { Id = nextPlain++ }).Id;
            if (Known.Count > 20000) Known.Clear();
            Known[id] = new WeakReference(o);
            return id;
        }

        // Null once the object is gone.
        public static object FromKey(long id)
        {
            WeakReference w;
            if (!Known.TryGetValue(id, out w)) return null;
            var o = w.Target;
            if (o == null) return null;
            return (Unity.IsUnityObject(o) || GodotApi.IsObject(o)) && !Unity.Alive(o) ? null : o;
        }

        // A list value of the form {object:key}, turned into what a parameter of type t takes.
        public static object Argument(Dictionary<string, object> v, Type t)
        {
            var o = FromKey(J.Num(v, "object"));
            if (o != null && !t.IsInstanceOfType(o) && Unity.Component != null && Unity.Component.IsAssignableFrom(t)) o = Component(GameObjectOf(o), t);
            if (o == null || !t.IsInstanceOfType(o)) throw new ArgumentException("the picked thing is gone or is not a " + t.Name);
            return o;
        }

        // ---- camera ---------------------------------------------------------

        static object Viewport()
        {
            var root = GodotApi.Root();
            return root == null ? null : Invoke(root, "GetViewport");
        }

        static Func<object, object> mainCamera, allCameras;
        static object chosenCamera;
        static DateTime chosenAt;
        static string cameraChoice, cameraLog;

        // Camera.main is not enough: a game can tag a camera that only draws a cutscene layer.
        static object UnityCamera()
        {
            if (chosenCamera != null && DateTime.UtcNow - chosenAt < TimeSpan.FromMilliseconds(500) && Usable(chosenCamera)) return chosenCamera;
            var type = Unity.T("UnityEngine.Camera");
            if (type == null) return null;
            if (mainCamera == null) mainCamera = Resolve(type, "main");
            if (allCameras == null) allCameras = Resolve(type, "allCameras");
            var main = mainCamera != null ? mainCamera(null) : null;
            var list = allCameras != null ? allCameras(null) as Array : null;
            object best = null;
            long bestLayers = 0;
            bool bestFlat = false, bestMain = false;
            double bestDepth = 0;
            var seen = new System.Text.StringBuilder();
            if (list != null)
                foreach (var c in list)
                {
                    if (!Alive(c)) continue;
                    var texture = Member(c, "targetTexture");
                    int mask = Convert.ToInt32(Member(c, "cullingMask") ?? -1);
                    double depth = D(Member(c, "depth") ?? 0.0);
                    seen.Append(" [").Append(Member(c, "name")).Append(" mask=0x").Append(mask.ToString("X8")).Append(" depth=")
                        .Append(depth.ToString(CultureInfo.InvariantCulture)).Append(" targetTexture=").Append(texture != null && Alive(texture) ? "yes" : "no").Append(']');
                    var rect = Member(c, "rect");
                    if ((texture != null && Alive(texture)) || mask == 0 || !Usable(c)) continue;
                    if (rect != null && (D(Member(rect, "width")) <= 0 || D(Member(rect, "height")) <= 0)) continue;
                    long layers = 0;
                    for (int bit = 0; bit < 32; bit++) layers += (mask >> bit) & 1;
                    bool flat = Member(c, "orthographic") as bool? == true, isMain = ReferenceEquals(c, main);
                    // Most layers, then perspective, then Camera.main, then depth.
                    bool better = best == null || (layers != bestLayers ? layers > bestLayers : flat != bestFlat ? !flat
                        : isMain != bestMain ? isMain : depth > bestDepth);
                    if (!better) continue;
                    best = c; bestLayers = layers; bestFlat = flat; bestMain = isMain; bestDepth = depth;
                }
            if (best == null && Alive(main)) best = main;
            chosenCamera = best;
            chosenAt = DateTime.UtcNow;
            var choice = best == null ? "no camera" : "picked " + Member(best, "name") + " from" + seen;
            if (choice != cameraChoice) cameraChoice = cameraLog = choice;
            return best;
        }

        static bool Usable(object camera) { return Alive(camera) && Member(camera, "isActiveAndEnabled") as bool? != false; }

        static object Camera()
        {
            if (GodotApi.Present) return GodotCamera();
            var cam = UnityCamera();
            if (cam == null) return null;
            var tr = Member(cam, "transform");
            bool ortho = (bool)Member(cam, "orthographic");
            var result = J.Obj("pos", L(Vec(Member(tr, "position"))), "right", L(Vec(Member(tr, "right"))), "up", L(Vec(Member(tr, "up"))),
                "forward", L(Vec(Member(tr, "forward"))), "fov_y", D(Member(cam, "fieldOfView")), "ortho", ortho,
                "ortho_height", ortho ? D(Member(cam, "orthographicSize")) * 2 : 0.0);
            // The runtime writes this to Seer's log: which camera was picked, once per change.
            if (cameraLog != null) { result["log"] = "Camera: " + cameraLog; cameraLog = null; }
            return result;
        }

        static object GodotCamera()
        {
            var view = Viewport();
            if (view == null) return null;
            var size = Vec(Member(Invoke(view, "GetVisibleRect"), "Size"));
            if (size == null || size[1] <= 0) return null;
            var cam = Invoke(view, "GetCamera3D");
            if (Unity.Alive(cam))
            {
                var tf = Member(cam, "GlobalTransform");
                var basis = Member(tf, "Basis");
                var x = Unit(Vec(Member(basis, "X") ?? Member(basis, "Column0")));
                var y = Unit(Vec(Member(basis, "Y") ?? Member(basis, "Column1")));
                var z = Unit(Vec(Member(basis, "Z") ?? Member(basis, "Column2")));
                if (x == null || y == null || z == null) return null;
                bool keepWidth = Convert.ToInt32(Member(cam, "KeepAspect")) == 0;
                bool ortho = Convert.ToInt32(Member(cam, "Projection")) == 1;
                double fov = D(Member(cam, "Fov"));
                if (keepWidth) fov = 2 * Math.Atan(Math.Tan(fov * Math.PI / 360) * size[1] / size[0]) * 180 / Math.PI;
                double height = D(Member(cam, "Size"));
                if (keepWidth) height *= size[1] / size[0];
                return J.Obj("pos", L(Vec(Member(tf, "Origin"))), "right", L(x), "up", L(y), "forward", L(new[] { -z[0], -z[1], -z[2] }),
                    "fov_y", fov, "ortho", ortho, "ortho_height", ortho ? height : 0.0);
            }
            // 2D: the canvas transform maps the world to the screen.
            var canvas = Invoke(view, "GetCanvasTransform");
            var ax = Vec(Member(canvas, "X"));
            var ay = Vec(Member(canvas, "Y"));
            var o = Vec(Member(canvas, "Origin"));
            if (ax == null || ay == null || o == null) return null;
            double det = ax[0] * ay[1] - ay[0] * ax[1];
            if (det == 0) return null;
            double dx = size[0] / 2 - o[0], dy = size[1] / 2 - o[1];
            var centre = new[] { (ay[1] * dx - ay[0] * dy) / det, (ax[0] * dy - ax[1] * dx) / det, -1.0 };
            // The screen's right and down, written in world directions.
            var right = Unit(new[] { ay[1] / det, -ax[1] / det, 0 });
            var down = Unit(new[] { -ay[0] / det, ax[0] / det, 0 });
            if (right == null || down == null) return null;
            double scale = Math.Sqrt(ay[0] * ay[0] + ay[1] * ay[1]);
            return J.Obj("pos", L(centre), "right", L(right), "up", L(new[] { -down[0], -down[1], 0 }), "forward", L(new double[] { 0, 0, 1 }),
                "fov_y", 60.0, "ortho", true, "ortho_height", size[1] / scale);
        }

        static double[] Unit(double[] v)
        {
            if (v == null) return null;
            double n = Math.Sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            return n > 1e-9 ? new[] { v[0] / n, v[1] / n, v[2] / n } : null;
        }

        // ---- player and map -------------------------------------------------

        static readonly string[] PlayerNames = { "Player", "PlayerController", "PlayerCharacter", "PlayerMovement", "FirstPersonController", "ThirdPersonController", "PlayerMove" };
        static Type playerType;
        static DateTime playerSearch;

        static object GameObjectOf(object o)
        {
            if (o == null || GodotApi.IsObject(o)) return o;
            if (Unity.GameObject != null && Unity.GameObject.IsInstanceOfType(o)) return o;
            return Unity.Component != null && Unity.Component.IsInstanceOfType(o) ? Unity.Get(o, "gameObject") : null;
        }

        // A class named like a player, resolved the way features find "the" live object; then Unity's Player tag.
        static object Player()
        {
            if (player != null && DateTime.UtcNow - playerAt < TimeSpan.FromSeconds(1) && Alive(player.Target)) return player.Target;
            var now = FindPlayer();
            player = now == null ? null : new WeakReference(now);
            playerAt = DateTime.UtcNow;
            return now;
        }

        static WeakReference player;
        static DateTime playerAt;

        static object FindPlayer()
        {
            if (playerType == null && DateTime.UtcNow - playerSearch > TimeSpan.FromSeconds(60))
            {
                playerSearch = DateTime.UtcNow;
                var types = new List<Type>(GameTypes());
                foreach (var name in PlayerNames)
                {
                    playerType = types.Find(t => t.Name == name && Unity.Findable(t));
                    if (playerType != null) break;
                }
            }
            if (playerType != null)
            {
                var found = Refs.Instance(playerType, new Dictionary<string, object>());
                if (found != null && Unity.Alive(found)) return found;
            }
            if (GodotApi.Present || Unity.GameObject == null) return null;
            try
            {
                var tagged = Unity.CallStatic(Unity.GameObject, "FindWithTag", "Player");
                return Unity.Alive(tagged) ? tagged : null;
            }
            catch { return null; }
        }

        static IEnumerable<Type> GameTypes()
        {
            foreach (var a in AppDomain.CurrentDomain.GetAssemblies())
            {
                string n = a.GetName().Name;
                if (!GodotApi.Present && !n.StartsWith("Assembly-", StringComparison.Ordinal)) continue;
                if (GodotApi.Present && (n.StartsWith("System") || n.StartsWith("Godot") || n.StartsWith("Microsoft") || n == "LoatheBridge")) continue;
                Type[] types;
                try { types = a.GetTypes(); }
                catch (ReflectionTypeLoadException e) { types = e.Types; }
                catch { continue; }
                foreach (var t in types)
                    if (t != null) yield return t;
            }
        }

        static string Map()
        {
            if (GodotApi.Present)
            {
                var scene = Member(GodotApi.Tree(), "CurrentScene");
                return scene == null ? "" : Convert.ToString(Member(scene, "SceneFilePath"));
            }
            var sm = Unity.T("UnityEngine.SceneManagement.SceneManager");
            return sm == null ? "" : Unity.SceneName(Unity.CallStatic(sm, "GetActiveScene"));
        }

        // The object's own origin, or null when it has no place in the world.
        static double[] Position(object o)
        {
            if (GodotApi.IsObject(o)) return Vec(Member(o, "GlobalPosition"));
            var tr = Member(o, "transform") ?? Member(GameObjectOf(o), "transform");
            return tr == null ? null : Vec(Member(tr, "position"));
        }

        static object PlayerInfo()
        {
            if (NoWorld) return null;
            var p = Player();
            var pos = p == null ? null : Position(p);
            bool flat = GodotApi.Present && !Unity.Alive(Invoke(Viewport(), "GetCamera3D"));
            var r = J.Obj("map", Map(), "flat", flat, "units_per_meter", flat ? 100.0 : 1.0, "up", L(new[] { 0.0, flat ? -1.0 : 1.0, 0.0 }));
            if (pos != null) r["pos"] = L(pos);
            if (!GodotApi.Present) r["look"] = J.Obj("needed", true, "suggestions", LookSuggestions());
            return r;
        }

        // ---- things ---------------------------------------------------------

        sealed class Found
        {
            public object Object;
            public int Group;
            public double Height, Lift;  // Lift: from the object's origin up to its middle
            public long Id;
            public string Name = "";
            public bool Measured;
            public Func<double?> Health, HealthMax;
        }

        static List<Found> found = new List<Found>(), building;
        static Dictionary<long, Found> known = new Dictionary<long, Found>();  // measured once, kept across refreshes
        static readonly Queue<KeyValuePair<object, int>> Pending = new Queue<KeyValuePair<object, int>>();
        static readonly Stack<object> Walk = new Stack<object>();  // Godot: nodes still to visit
        static Type[] healthTypes = new Type[0];  // two per group. Finding a type searches every assembly, so not once per thing.
        static string foundFor;
        static DateTime foundAt;
        static double refreshMs, refreshing;
        // Game time one read may spend beyond the positions themselves.
        const double BudgetMs = 2;

        static void Measure(Found f)
        {
            f.Measured = true;
            f.Name = Unity.Name(f.Object);
            if (GodotApi.IsObject(f.Object)) return;
            var go = GameObjectOf(f.Object);
            var box = Component(go, Unity.T("UnityEngine.Collider"))
                ?? Component(go, Unity.T("UnityEngine.Renderer"), "GetComponentInChildren");
            var bounds = box == null ? null : Member(box, "bounds");
            if (bounds == null) return;
            var size = Vec(Member(bounds, "size"));
            var middle = Vec(Member(bounds, "center"));
            var origin = Position(f.Object);
            if (size == null || middle == null || origin == null) return;
            f.Height = size[1];
            f.Lift = middle[1] - origin[1];
        }

        // A health value named by a ref, on this object or a component next to it. Resolved once per thing.
        static Func<double?> Health(object o, Dictionary<string, object> r, Type t)
        {
            if (t == null) return null;
            var owner = t.IsInstanceOfType(o) ? o : Component(GameObjectOf(o), t);
            if (owner == null) return null;
            string getter = J.Str(r, "getter");
            var get = getter.Length > 0 ? Bindings.Member(t, "method", getter, 0) as MethodInfo : null;
            if (getter.Length > 0 && get == null) return null;
            string member = getter.Length > 0 ? null : J.Str(r, Bindings.Kind(r));
            return () =>
            {
                if (!Alive(owner)) return null;
                var v = get != null ? get.Invoke(owner, null) : Member(owner, member);
                return v == null ? (double?)null : D(v);
            };
        }

        // Lists what is wanted. Unity asks the game once per class; a Godot scene is walked over several reads.
        static void StartRefresh(List<object> groups)
        {
            building = new List<Found>();
            Pending.Clear();
            Walk.Clear();
            refreshing = 0;
            healthTypes = new Type[groups.Count * 2];
            for (int i = 0; i < healthTypes.Length; i++)
            {
                var r = J.Sub(groups[i / 2] as Dictionary<string, object>, i % 2 == 0 ? "health" : "health_max");
                if (r.Count > 0) healthTypes[i] = Bindings.FindType(r);
            }
            if (GodotApi.Present)
            {
                var root = GodotApi.Root();
                if (root != null) Walk.Push(root);
                return;
            }
            for (int g = 0; g < groups.Count && g < 8; g++)
            {
                var r = J.Sub(groups[g] as Dictionary<string, object>, "ref");
                var t = r == null ? null : Bindings.FindType(r);
                if (t == null || !Unity.Findable(t)) continue;
                var all = Unity.FindAll(t);
                if (all == null) continue;
                foreach (var o in all)
                    if (Pending.Count < 1000) Pending.Enqueue(new KeyValuePair<object, int>(o, g));
            }
        }

        static void Add(object o, int group, List<object> groups)
        {
            if (building.Count >= 1000 || !Alive(o)) return;
            if (GodotApi.IsObject(o) && !GodotApi.Visible(o)) return;
            long id = KeyOf(o);
            Found f;
            if (!known.TryGetValue(id, out f) || !ReferenceEquals(f.Object, o) || f.Group != group)
            {
                var g = groups[group] as Dictionary<string, object>;
                f = new Found { Object = o, Group = group, Id = id };
                try
                {
                    f.Health = Health(o, J.Sub(g, "health"), healthTypes[group * 2]);
                    f.HealthMax = Health(o, J.Sub(g, "health_max"), healthTypes[group * 2 + 1]);
                }
                catch { }
            }
            building.Add(f);
        }

        // Goes on with a refresh until the budget is spent. True when it is finished.
        static bool ContinueRefresh(List<object> groups, System.Diagnostics.Stopwatch clock)
        {
            Type[] types = null;
            while ((Pending.Count > 0 || Walk.Count > 0) && clock.Elapsed.TotalMilliseconds < BudgetMs)
            {
                try
                {
                    if (Pending.Count > 0)
                    {
                        var next = Pending.Dequeue();
                        Add(next.Key, next.Value, groups);
                        continue;
                    }
                    var node = Walk.Pop();
                    if (!Alive(node)) continue;
                    if (types == null)
                    {
                        types = new Type[Math.Min(groups.Count, 8)];
                        for (int g = 0; g < types.Length; g++)
                        {
                            var r = J.Sub(groups[g] as Dictionary<string, object>, "ref");
                            types[g] = r == null ? null : Bindings.FindType(r);
                        }
                    }
                    for (int g = 0; g < types.Length; g++)
                        if (types[g] != null && types[g].IsInstanceOfType(node)) { Add(node, g, groups); break; }
                    foreach (var child in GodotApi.Children(node)) Walk.Push(child);
                }
                catch { }
            }
            return Pending.Count == 0 && Walk.Count == 0;
        }

        static object Things(Dictionary<string, object> a)
        {
            if (NoWorld) return null;
            var groups = a.ContainsKey("groups") ? a["groups"] as List<object> : null;
            var things = new List<object>();
            if (groups == null) return J.Obj("things", things);
            var clock = System.Diagnostics.Stopwatch.StartNew();
            string want = Json.Write(groups);
            if (want != foundFor)
            {
                foundFor = want;
                found = new List<Found>();
                known.Clear();
                StartRefresh(groups);
            }
            else if (building == null && DateTime.UtcNow - foundAt > TimeSpan.FromMilliseconds(500)) StartRefresh(groups);
            if (building != null)
            {
                bool done = ContinueRefresh(groups, clock);
                refreshing += clock.Elapsed.TotalMilliseconds;
                // The first list shows as it fills; later ones replace the old list when complete.
                if (found.Count == 0 || done) found = building;
                if (done)
                {
                    building = null;
                    foundAt = DateTime.UtcNow;
                    refreshMs = refreshing;
                    known.Clear();
                    foreach (var f in found) known[f.Id] = f;
                }
            }
            var cam = GodotApi.Present ? null : UnityCamera();
            var from = cam == null ? null : Position(cam);
            var near = new List<KeyValuePair<double, object>>();
            foreach (var f in found)
            {
                try
                {
                    if (!Alive(f.Object)) continue;
                    var pos = Position(f.Object);
                    if (pos == null) continue;
                    pos[1] += f.Lift;
                    double d = 0;
                    if (from != null)
                    {
                        for (int i = 0; i < 3; i++) d += (pos[i] - from[i]) * (pos[i] - from[i]);
                        double range = J.Dbl(groups[f.Group] as Dictionary<string, object>, "range", 0);
                        if (range > 0 && d > range * range) continue;
                    }
                    // Only what is shown is measured, a little at a time.
                    if (!f.Measured && clock.Elapsed.TotalMilliseconds < BudgetMs)
                    {
                        Measure(f);
                        pos[1] += f.Lift;
                    }
                    var o = J.Obj("key", f.Id, "group", f.Group, "pos", L(pos), "height", f.Height, "name", f.Name);
                    try
                    {
                        var h = f.Health == null ? null : f.Health();
                        if (h != null) o["health"] = h.Value;
                        var m = f.HealthMax == null ? null : f.HealthMax();
                        if (m != null) o["health_max"] = m.Value;
                    }
                    catch { }
                    near.Add(new KeyValuePair<double, object>(d, o));
                }
                catch { }
            }
            if (near.Count > MaxThings) near.Sort((x, y) => x.Key.CompareTo(y.Key));
            for (int i = 0; i < near.Count && i < MaxThings; i++) things.Add(near[i].Value);
            return J.Obj("things", things, "cost", J.Obj("read", clock.Elapsed.TotalMilliseconds, "refresh", refreshMs));
        }

        // ---- moving and looking ---------------------------------------------

        static object Refuse(string why) { return J.Obj("ok", false, "why", why); }

        static object Move(Dictionary<string, object> a)
        {
            var pos = Array3(a.ContainsKey("pos") ? a["pos"] : null);
            var p = Player();
            if (pos == null || p == null) return Refuse("Seer cannot find the player right now.");
            if (GodotApi.IsObject(p))
            {
                var current = Member(p, "GlobalPosition");
                if (current == null) return Refuse("This player has no position Seer can set.");
                var v = current.GetType().GetField("Z") != null
                    ? Activator.CreateInstance(current.GetType(), (float)pos[0], (float)pos[1], (float)pos[2])
                    : Activator.CreateInstance(current.GetType(), (float)pos[0], (float)pos[1]);
                SetProp(p, "GlobalPosition", v);
                return J.Obj("ok", true);
            }
            var go = GameObjectOf(p);
            var tr = Unity.Get(go, "transform");
            if (tr == null) return Refuse("This player has no position Seer can set.");
            var to = Activator.CreateInstance(Unity.T("UnityEngine.Vector3"), (float)pos[0], (float)pos[1], (float)pos[2]);
            // A character controller puts the player back unless it is off during the move.
            var cc = Component(go, Unity.T("UnityEngine.CharacterController"));
            bool on = cc != null && (bool)Member(cc, "enabled");
            if (on) SetProp(cc, "enabled", false);
            try
            {
                SetProp(tr, "position", to);
                var body = Component(go, Unity.T("UnityEngine.Rigidbody"));
                if (body != null) SetProp(body, "position", to);
            }
            finally { if (on) SetProp(cc, "enabled", true); }
            return J.Obj("ok", true);
        }

        static double Wrap(double degrees) { return degrees - 360 * Math.Floor((degrees + 180) / 360); }

        static object Look(Dictionary<string, object> a)
        {
            var point = Array3(a.ContainsKey("point") ? a["point"] : null);
            double smooth = Math.Max(1, J.Dbl(a, "smooth", 1));
            if (point == null) return Refuse("That target is not a valid place.");
            if (NoWorld) return Refuse("Seer cannot aim in this game.");
            if (GodotApi.Present)
            {
                var cam = Invoke(Viewport(), "GetCamera3D");
                if (!Unity.Alive(cam)) return Refuse("Aiming needs a 3D camera.");
                var at = Vec(Member(cam, "GlobalPosition"));
                var rot = Member(cam, "GlobalRotation");
                var r = Vec(rot);
                double dx = point[0] - at[0], dy = point[1] - at[1], dz = point[2] - at[2];
                double yaw = Math.Atan2(-dx, -dz), pitch = Math.Atan2(dy, Math.Sqrt(dx * dx + dz * dz));
                double turn = yaw - r[1];
                turn -= 2 * Math.PI * Math.Floor((turn + Math.PI) / (2 * Math.PI));
                SetProp(cam, "GlobalRotation", Activator.CreateInstance(rot.GetType(),
                    (float)(r[0] + (pitch - r[0]) / smooth), (float)(r[1] + turn / smooth), (float)r[2]));
                return J.Obj("ok", true);
            }
            var look = J.Sub(a, "look");
            var yawRef = J.Sub(look, "yaw");
            var pitchRef = J.Sub(look, "pitch");
            if (yawRef == null || pitchRef == null) return Refuse("Choose which values turn the camera in this game.");
            var camera = UnityCamera();
            if (camera == null) return Refuse("Seer cannot see the game's camera right now.");
            var tr = Unity.Get(camera, "transform");
            var from = Vec(Member(tr, "position"));
            var fwd = Vec(Member(tr, "forward"));
            double x = point[0] - from[0], y = point[1] - from[1], z = point[2] - from[2];
            double turnYaw = Wrap((Math.Atan2(x, z) - Math.Atan2(fwd[0], fwd[2])) * 180 / Math.PI);
            // Unity's way: a positive pitch looks down.
            double down = -Math.Asin(Math.Max(-1, Math.Min(1, fwd[1]))) * 180 / Math.PI;
            double turnPitch = -Math.Atan2(y, Math.Sqrt(x * x + z * z)) * 180 / Math.PI - down;
            double nowYaw, nowPitch;
            if (!Number(yawRef, out nowYaw) || !Number(pitchRef, out nowPitch)) return Refuse("The values that turn the camera cannot be read right now.");
            // Some scripts count up as positive; the value then has the opposite sign of the view.
            if (Math.Abs(down) > 3 && Math.Abs(Wrap(nowPitch) + down) < Math.Abs(Wrap(nowPitch) - down)) turnPitch = -turnPitch;
            if (!Refs.Write(yawRef, nowYaw + turnYaw / smooth) || !Refs.Write(pitchRef, nowPitch + turnPitch / smooth))
                return Refuse("The values that turn the camera cannot be changed.");
            return J.Obj("ok", true);
        }

        static bool Number(Dictionary<string, object> r, out double value)
        {
            value = 0;
            var t = Bindings.FindType(r);
            if (t == null) return false;
            var inst = Refs.Instance(t, r);
            var v = inst == null ? null : Member(inst, J.Str(r, Bindings.Kind(r)));
            if (v == null) return false;
            value = D(v);
            return true;
        }

        static List<object> looks;
        static DateTime looksAt;

        // Float fields that look like a camera's turn and tilt, for the maker to pick from.
        static List<object> LookSuggestions()
        {
            if (looks != null && (looks.Count > 0 || DateTime.UtcNow - looksAt < TimeSpan.FromMinutes(1))) return looks;
            looks = new List<object>();
            looksAt = DateTime.UtcNow;
            foreach (var t in GameTypes())
            {
                if (looks.Count >= 20) break;
                if (!Unity.Findable(t)) continue;
                string yaw = null, pitch = null, x = null, y = null;
                try
                {
                    foreach (var f in t.GetFields(Unity.All))
                    {
                        if (f.IsStatic || f.FieldType != typeof(float)) continue;
                        string n = f.Name.ToLowerInvariant();
                        if (n.Contains("sens") || n.Contains("speed") || n.Contains("min") || n.Contains("max") || n.Contains("clamp") || n.Contains("limit")) continue;
                        if (n.Contains("yaw")) yaw = yaw ?? f.Name;
                        if (n.Contains("pitch")) pitch = pitch ?? f.Name;
                        if (n.EndsWith("rotationx")) x = f.Name;
                        if (n.EndsWith("rotationy")) y = f.Name;
                    }
                }
                catch { continue; }
                if (yaw == null || pitch == null) { yaw = x; pitch = y; }
                if (yaw == null || pitch == null) continue;
                Func<string, object> reference = field => J.Obj("engine", "unity", "assembly", t.Assembly.GetName().Name, "ns", t.Namespace ?? "", "class", t.Name, "field", field, "instance", "first");
                looks.Add(J.Obj("label", t.Name + ": " + yaw + " and " + pitch, "yaw", reference(yaw), "pitch", reference(pitch)));
            }
            return looks;
        }

        // ---- other players ----------------------------------------------------

        static object Static(string type, string name)
        {
            var t = Unity.T(type);
            if (t == null) return null;
            var key = new KeyValuePair<Type, string>(t, name);
            Func<object, object> get;
            if (!Getters.TryGetValue(key, out get)) Getters[key] = get = Resolve(t, name);
            return get == null ? null : get(null);
        }

        static bool Yes(object v) { return v is bool && (bool)v; }
        static int Count(object list)
        {
            int n = 0;
            var all = list as IEnumerable;
            var map = list as IDictionary;
            if (map != null) all = map.Values;
            if (all != null)
                foreach (var x in all)
                    if (x != null) n++;
            return n;
        }

        // What one networking library says, or -1 when the game does not have it.
        static int Netcode()
        {
            if (Unity.T("Unity.Netcode.NetworkManager") == null) return -1;
            var m = Static("Unity.Netcode.NetworkManager", "Singleton");
            if (m == null || !Alive(m) || !Yes(Member(m, "IsListening"))) return 0;
            bool client = Yes(Member(m, "IsClient"));
            if (!Yes(Member(m, "IsServer"))) return client ? 1 : 0;
            return Math.Max(0, Count(Member(m, "ConnectedClientsIds")) - (client ? 1 : 0));
        }

        static int Mirror()
        {
            if (Unity.T("Mirror.NetworkClient") == null) return -1;
            bool client = Yes(Static("Mirror.NetworkClient", "active"));
            if (Yes(Static("Mirror.NetworkServer", "active"))) return Math.Max(0, Count(Static("Mirror.NetworkServer", "connections")) - (client ? 1 : 0));
            return client ? 1 : 0;
        }

        static int Photon()
        {
            const string photon = "Photon.Pun.PhotonNetwork";
            if (Unity.T(photon) == null) return -1;
            if (!Yes(Static(photon, "InRoom"))) return 0;
            var room = Static(photon, "CurrentRoom");
            return room == null ? 0 : Math.Max(0, (int)D(Member(room, "PlayerCount")) - 1);
        }

        static int FishNet()
        {
            const string finder = "FishNet.InstanceFinder";
            if (Unity.T(finder) == null) return -1;
            bool client = Yes(Static(finder, "IsClient")) || Yes(Static(finder, "IsClientStarted"));
            if (Yes(Static(finder, "IsServer")) || Yes(Static(finder, "IsServerStarted")))
                return Math.Max(0, Count(Member(Static(finder, "ServerManager"), "Clients")) - (client ? 1 : 0));
            return client ? Math.Max(1, Count(Member(Static(finder, "ClientManager"), "Clients")) - 1) : 0;
        }

        static int UNet()
        {
            if (Unity.T("UnityEngine.Networking.NetworkServer") == null) return -1;
            bool client = Yes(Static("UnityEngine.Networking.NetworkClient", "active"));
            if (Yes(Static("UnityEngine.Networking.NetworkServer", "active")))
                return Math.Max(0, Count(Static("UnityEngine.Networking.NetworkServer", "connections")) - (client ? 1 : 0));
            return client ? 1 : 0;
        }

        static object Others()
        {
            if (GodotApi.Present)
            {
                var api = Member(GodotApi.Root(), "Multiplayer");
                if (api == null) return -1;
                var peer = Member(api, "MultiplayerPeer");
                if (peer == null || peer.GetType().Name == "OfflineMultiplayerPeer") return 0;
                var peers = Invoke(api, "GetPeers") as Array;
                return peers == null ? -1 : peers.Length;
            }
            int most = -1;
            foreach (var library in new Func<int>[] { Netcode, Mirror, Photon, FishNet, UNet })
            {
                try { most = Math.Max(most, library()); }
                catch { }
            }
            return most;
        }

        // ---- lists ----------------------------------------------------------

        static readonly Dictionary<string, Dictionary<string, WeakReference>> Icons = new Dictionary<string, Dictionary<string, WeakReference>>();

        static object Simple(object v)
        {
            if (v == null) return null;
            if (v is string) return v;
            if (v is Enum) return v.ToString();
            if (v is float || v is double || v is decimal) return D(v);
            if (v.GetType().IsPrimitive && !(v is bool) && !(v is char)) return Convert.ToInt64(v, CultureInfo.InvariantCulture);
            return null;
        }

        static string ValueId(object value)
        {
            var d = value as Dictionary<string, object>;
            return d != null ? "o" + J.Num(d, "object") : Convert.ToString(value, CultureInfo.InvariantCulture);
        }

        // Each element with its dictionary key, or null outside a dictionary.
        static List<KeyValuePair<object, object>> Elements(Dictionary<string, object> source, ref string note)
        {
            var list = new List<KeyValuePair<object, object>>();
            var r = J.Sub(source, "ref");
            var t = r == null ? null : Bindings.FindType(r);
            if (t == null) { note = "The class of this list was not found."; return list; }
            if (J.Str(source, "kind") == "objects")
            {
                if (!Unity.Findable(t)) { note = "Seer cannot find live objects of " + t.Name + "."; return list; }
                // Item definitions (ScriptableObject) are loaded but in no scene.
                var scriptable = Unity.T("UnityEngine.ScriptableObject");
                var all = scriptable != null && scriptable.IsAssignableFrom(t)
                    ? Unity.CallStatic(Unity.T("UnityEngine.Resources"), "FindObjectsOfTypeAll", t) as Array
                    : Unity.FindAll(t);
                var player = J.Bool(source, "skip_player") ? GameObjectOf(Player()) : null;
                if (all != null)
                    foreach (var o in all)
                        if (Unity.Alive(o) && (player == null || !player.Equals(GameObjectOf(o))))
                            list.Add(new KeyValuePair<object, object>(null, o));
                return list;
            }
            object collection = null;
            string kind = Bindings.Kind(r);
            var m = Bindings.Member(t, kind, J.Str(r, kind), kind == "method" ? 0 : -1);
            var f = m as FieldInfo;
            var p = m as PropertyInfo;
            var get = m as MethodInfo;
            bool isStatic = f != null ? f.IsStatic : p != null ? p.GetGetMethod(true).IsStatic : get != null && get.IsStatic;
            var owner = m == null || isStatic ? null : Refs.Instance(t, r);
            if (m != null && (isStatic || owner != null))
                collection = f != null ? f.GetValue(owner) : p != null ? p.GetValue(owner, null) : get.Invoke(owner, null);
            var dict = collection as IDictionary;
            if (dict != null)
                foreach (DictionaryEntry e in dict)
                {
                    if (list.Count >= MaxRows) break;
                    list.Add(new KeyValuePair<object, object>(e.Key, e.Value));
                }
            else if (collection is IEnumerable && !(collection is string))
                foreach (var e in (IEnumerable)collection)
                {
                    if (list.Count >= MaxRows) break;
                    list.Add(new KeyValuePair<object, object>(null, e));
                }
            else note = "The list is not there right now. Some lists fill only after a save is loaded.";
            return list;
        }

        static object Rows(Dictionary<string, object> a)
        {
            var source = J.Sub(a, "source");
            var rows = new List<object>();
            string note = "";
            if (J.Str(source, "kind") == "enum")
            {
                var r = J.Sub(source, "ref");
                var t = r == null ? null : Bindings.FindType(r);
                if (t != null && !t.IsEnum)
                {
                    var m = Bindings.Member(t, Bindings.Kind(r), J.Str(r, Bindings.Kind(r)), -1);
                    t = m is FieldInfo ? ((FieldInfo)m).FieldType : m is PropertyInfo ? ((PropertyInfo)m).PropertyType : null;
                }
                if (t != null && t.IsEnum)
                {
                    foreach (var n in Enum.GetNames(t))
                        if (rows.Count < MaxRows) rows.Add(J.Obj("name", n, "value", n));
                }
                else note = "That is not a list of choices.";
                return J.Obj("rows", rows, "note", note);
            }
            var icons = new Dictionary<string, WeakReference>();
            string namePath = J.Str(source, "name"), valuePath = J.Str(source, "value"), iconPath = J.Str(source, "icon");
            foreach (var pair in Elements(source, ref note))
            {
                if (rows.Count >= MaxRows) break;
                try
                {
                    var element = pair.Value;
                    if (element == null || (Unity.IsUnityObject(element) && !Unity.Alive(element))) continue;
                    object raw = valuePath.Length > 0 ? Path(element, valuePath) : pair.Key ?? element;
                    object value = Simple(raw);
                    if (value == null && raw != null && !raw.GetType().IsValueType) value = J.Obj("object", KeyOf(raw));
                    if (value == null) continue;
                    var named = namePath.Length > 0 ? Path(element, namePath) : null;
                    string name = named != null ? named.ToString()
                        : Unity.IsUnityObject(element) || GodotApi.IsObject(element) ? Unity.Name(element)
                        : pair.Key != null ? pair.Key.ToString() : element.ToString();
                    var row = J.Obj("name", name, "value", value);
                    var icon = iconPath.Length > 0 ? Path(element, iconPath) : null;
                    if (icon != null)
                    {
                        icons[ValueId(value)] = new WeakReference(icon);
                        row["icon"] = true;
                    }
                    rows.Add(row);
                }
                catch { }
            }
            Icons[Json.Write(source)] = icons;
            return J.Obj("rows", rows, "note", note);
        }

        static object Picture(Dictionary<string, object> a)
        {
            var source = J.Sub(a, "source");
            if (source == null || !a.ContainsKey("value")) return J.Obj("note", "No picture.");
            string key = Json.Write(source), id = ValueId(a["value"]);
            Dictionary<string, WeakReference> icons;
            WeakReference w;
            if (!Icons.TryGetValue(key, out icons) || !icons.TryGetValue(id, out w) || w.Target == null)
            {
                Rows(a);
                if (!Icons.TryGetValue(key, out icons) || !icons.TryGetValue(id, out w)) return J.Obj("note", "No picture.");
            }
            var picture = w.Target;
            if (picture == null || !Unity.Alive(picture)) return J.Obj("note", "No picture.");
            var png = GodotApi.IsObject(picture) ? GodotPng(picture) : UnityPng(picture);
            return png == null ? J.Obj("note", "This picture cannot be read.") : J.Obj("png", Convert.ToBase64String(png));
        }

        static void Fit(double w, double h, out int outW, out int outH)
        {
            double k = Math.Min(1, 128 / Math.Max(w, h));
            outW = Math.Max(1, (int)(w * k));
            outH = Math.Max(1, (int)(h * k));
        }

        static byte[] GodotPng(object texture)
        {
            var image = Unity.Call(texture, "GetImage");
            if (image == null) return null;
            if ((bool)Unity.Call(image, "IsCompressed")) Unity.Call(image, "Decompress");
            int w, h;
            Fit(D(Unity.Call(image, "GetWidth")), D(Unity.Call(image, "GetHeight")), out w, out h);
            foreach (var m in image.GetType().GetMethods())
                if (m.Name == "Resize" && m.GetParameters().Length == 3)
                    m.Invoke(image, new object[] { w, h, Enum.ToObject(m.GetParameters()[2].ParameterType, 1) });
            return Unity.Call(image, "SavePngToBuffer") as byte[];
        }

        // Unity textures are usually not readable, so they are drawn to a small render texture and read back.
        static byte[] UnityPng(object picture)
        {
            var texture2D = Unity.T("UnityEngine.Texture2D");
            var renderTexture = Unity.T("UnityEngine.RenderTexture");
            var vector2 = Unity.T("UnityEngine.Vector2");
            var rectType = Unity.T("UnityEngine.Rect");
            object texture = picture;
            double x = 0, y = 0, width = 0, height = 0;
            var sprite = Unity.T("UnityEngine.Sprite");
            if (sprite != null && sprite.IsInstanceOfType(picture))
            {
                texture = Member(picture, "texture");
                var rect = Member(picture, "textureRect");
                x = D(Member(rect, "x"));
                y = D(Member(rect, "y"));
                width = D(Member(rect, "width"));
                height = D(Member(rect, "height"));
            }
            if (!Unity.Alive(texture)) return null;
            double tw = D(Member(texture, "width")), th = D(Member(texture, "height"));
            if (width <= 0 || height <= 0) { width = tw; height = th; }
            int w, h;
            Fit(width, height, out w, out h);
            var active = renderTexture.GetProperty("active");
            var before = active.GetValue(null, null);
            var small = Unity.CallStatic(renderTexture, "GetTemporary", w, h);
            object copy = null;
            try
            {
                var scale = Activator.CreateInstance(vector2, (float)(width / tw), (float)(height / th));
                var offset = Activator.CreateInstance(vector2, (float)(x / tw), (float)(y / th));
                Unity.CallStatic(Unity.T("UnityEngine.Graphics"), "Blit", texture, small, scale, offset);
                active.SetValue(null, small, null);
                copy = Activator.CreateInstance(texture2D, w, h);
                Unity.Call(copy, "ReadPixels", Activator.CreateInstance(rectType, 0f, 0f, (float)w, (float)h), 0, 0);
                var conversion = Unity.T("UnityEngine.ImageConversion");
                return (conversion != null ? Unity.CallStatic(conversion, "EncodeToPNG", copy) : Unity.Call(copy, "EncodeToPNG")) as byte[];
            }
            finally
            {
                active.SetValue(null, before, null);
                Unity.CallStatic(renderTexture, "ReleaseTemporary", small);
                if (copy != null) Unity.CallStatic(Unity.UObject, "Destroy", copy);
            }
        }

        // ---- requests -------------------------------------------------------

        // Names of a class ref's base classes, nearest first.
        static object Bases(Dictionary<string, object> a)
        {
            var list = new List<object>();
            var r = J.Sub(a, "ref");
            var t = r == null ? null : Bindings.FindType(r);
            for (var b = t == null ? null : t.BaseType; b != null && b != typeof(object); b = b.BaseType) list.Add(b.Name);
            return list;
        }

        public static object Run(string op, Dictionary<string, object> a)
        {
            switch (op)
            {
                case "world.camera": return NoWorld ? null : Camera();
                case "world.bases": return Bases(a);
                case "world.others": return Others();
                case "world.things": return Things(a);
                case "world.player": return PlayerInfo();
                case "world.move": return Move(a);
                case "world.look": return Look(a);
                case "world.rows": return Rows(a);
                case "world.picture": return Picture(a);
                default: return null;
            }
        }
    }
}
