using System;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Text.Json;
using Loathe.Bridge;

// Just enough of Godot's controls for GodotMenu to build one row.
// Unity's text forms: components in the player's culture, and a prefix on colors.
namespace UnityEngine
{
    public struct Vector3
    {
        public float x, y, z;
        public Vector3(float x, float y, float z) { this.x = x; this.y = y; this.z = z; }
        public override string ToString() => $"({x}, {y}, {z})";
    }
    public struct Color
    {
        public float r, g, b, a;
        public Color(float r, float g, float b, float a) { this.r = r; this.g = g; this.b = b; this.a = a; }
        public override string ToString() => $"RGBA({r}, {g}, {b}, {a})";
    }
}

namespace Godot
{
    public class HBoxContainer
    {
        public readonly System.Collections.Generic.List<object> Children = new();
        public void AddChild(object node, bool force = false, int mode = 0) => Children.Add(node);
    }
    public class Label : HBoxContainer { public string Text { get; set; } }
    public class Button : Label
    {
        public event Action Pressed;
        public void Press() => Pressed();
    }
}

class Regression
{
    static void GodotMenuSteps()
    {
        var menu = typeof(Entry).Assembly.GetType("Loathe.Bridge.GodotMenu");
        var box = new Godot.HBoxContainer();
        menu.GetMethod("Item", BindingFlags.NonPublic | BindingFlags.Static).Invoke(null, new object[] { box,
            J.Obj("type", "feature", "id", "speed", "text", "Speed", "hasValue", true, "value", 2.5, "step", 0.5, "min", 0.0, "max", 2.75) });
        var row = ((Godot.HBoxContainer)box.Children[0]).Children;
        var shown = ((Godot.Label)row[2]).Text;
        ((Godot.Button)row[1]).Press();
        ((Godot.Button)row[3]).Press();
        var sent = Json.Write(menu.GetMethod("Poll").Invoke(null, null));
        if (shown != "2.5" || !sent.Contains("\"value\":2}") || !sent.Contains("\"value\":2.75}"))
            throw new Exception("Godot menu lost decimals: shows " + shown + ", sends " + sent);
    }

    static void Check(string member, string expected)
    {
        var request = "{\"op\":\"bindings\",\"args\":{\"bindings\":{\"test\":{\"ns\":\"DotnetGame\",\"class\":\"Player\"," + member + "}}}}";
        using var reply = JsonDocument.Parse(Entry.Handle(request));
        var status = reply.RootElement.GetProperty("result").GetProperty("targets")[0].GetProperty("status").GetString();
        if (status != expected) throw new Exception(member + " returned " + status);
    }

    public static System.Collections.Generic.Dictionary<string, DotnetGame.Player> Heroes = new();
    public static System.Collections.Generic.HashSet<DotnetGame.Player> Party = new();
    public static System.Collections.Generic.Dictionary<int, System.Collections.Generic.List<DotnetGame.Player>> Teams = new();
    static Regression Root { get; } = new Regression();
    public static object Run = new TestRun();
    readonly System.Collections.Generic.List<DotnetGame.Player> Players = new System.Collections.Generic.List<DotnetGame.Player>();

    static JsonElement Inspect(string id)
    {
        return JsonSerializer.SerializeToElement(Explorer.Inspect(J.Obj("id", id)));
    }

    // ---- values that live inside structs ----
    public struct Inner { public int Armor; }
    public struct Stats { public int Health; public Inner Inner; public void Heal() { Health = 100; } }
    public class Holder
    {
        public Stats Field;
        public Stats Property { get; set; }
        public Stats Auto { get; }
        public Stats Computed { get { return new Stats { Health = 1 }; } }
        public System.Collections.Generic.List<Stats> List = new() { new Stats(), new Stats() };
        public Stats[] Array = new Stats[2];
        public System.Collections.Generic.Dictionary<string, Stats> Map = new() { { "a.b>\u96ea", new Stats() } };
    }
    public static Holder Box = new();
    public static Stats Shared;

    static System.Collections.Generic.Dictionary<string, object> Page(string id) =>
        (System.Collections.Generic.Dictionary<string, object>)Explorer.Inspect(J.Obj("id", id));

    static System.Collections.Generic.Dictionary<string, object> Row(string id, string name)
    {
        foreach (System.Collections.Generic.Dictionary<string, object> s in (System.Collections.Generic.List<object>)Page(id)["sections"])
            foreach (System.Collections.Generic.Dictionary<string, object> m in (System.Collections.Generic.List<object>)s["members"])
                if ((string)m["name"] == name || name == "#0" && (string)s["name"] == "Items") return m;
        throw new Exception("No row " + name);
    }

    static string Open(string id, params string[] path)
    {
        foreach (var name in path) id = (string)Row(id, name)["link"];
        return id;
    }

    static void Structs()
    {
        var statics = "t:" + typeof(Regression).AssemblyQualifiedName;
        var box = Open(statics, "Box");
        var routes = new (string[] path, Func<int> health, Func<int> armor)[] {
            (new[] { "Field" }, () => Box.Field.Health, () => Box.Field.Inner.Armor),
            (new[] { "Property" }, () => Box.Property.Health, () => Box.Property.Inner.Armor),
            (new[] { "Auto" }, () => Box.Auto.Health, () => Box.Auto.Inner.Armor),
            (new[] { "List", "[1]" }, () => Box.List[1].Health, () => Box.List[1].Inner.Armor),
            (new[] { "Array", "[1]" }, () => Box.Array[1].Health, () => Box.Array[1].Inner.Armor),
            (new[] { "Map", "#0" }, () => Box.Map["a.b>\u96ea"].Health, () => Box.Map["a.b>\u96ea"].Inner.Armor),
        };
        foreach (var route in routes)
        {
            var name = string.Join(" ", route.path);
            var id = Open(box, route.path);
            if (id != Open(box, route.path)) throw new Exception("Link id changed on refresh: " + name);
            Explorer.Set(J.Obj("id", id, "member", "Health", "value", 7L));
            if (route.health() != 7) throw new Exception("Explorer lost a struct write: " + name);
            if ((int)Row(id, "Health")["value"] != 7) throw new Exception("Struct page is stale: " + name);
            Explorer.Set(J.Obj("id", Open(id, "Inner"), "member", "Armor", "value", 8L));
            if (route.armor() != 8 || route.health() != 7) throw new Exception("Nested struct write lost: " + name);
            Explorer.Invoke(J.Obj("id", id, "member", "Heal"));
            if (route.health() != 100) throw new Exception("Struct method result lost: " + name);

            // The same value through a saved feature's path.
            var segments = string.Join(".", route.path).Replace(".[", "[");
            if (route.path[0] == "Map") foreach (var entry in Refs.Entries(Box.Map, 1)) segments = "Map" + entry.Key;
            var target = J.Obj("ns", "", "class", "Regression+Stats", "field", "Health", "instance", "static:Regression::Box." + segments);
            var owner = Refs.Owner(target);
            if (owner == "" || owner != Refs.Owner(target)) throw new Exception("Unstable struct owner: " + name);
            target["_seerOwner"] = owner;
            if (!Refs.Write(target, 9) || route.health() != 9) throw new Exception("Feature lost a struct write: " + name);
            Refs.Call(J.Obj("ns", "", "class", "Regression+Stats", "method", "Heal", "instance", target["instance"]), null);
            if (route.health() != 100) throw new Exception("Feature call lost: " + name);
        }
        var shared = Open(statics, "Shared");
        Explorer.Set(J.Obj("id", shared, "member", "Health", "value", 5L));
        if (Shared.Health != 5 || shared != Open(statics, "Shared")) throw new Exception("Static struct write lost");
        try
        {
            Explorer.Set(J.Obj("id", Open(box, "Computed"), "member", "Health", "value", 5L));
            throw new Exception("A computed struct reported success");
        }
        catch (InvalidOperationException) { }
    }

    public static ulong Big;
    public static decimal Money = 12.5m;
    public static UnityEngine.Vector3 Spot = new UnityEngine.Vector3(1.5f, 2, 3);
    public static UnityEngine.Color Tint = new UnityEngine.Color(1, 0.5f, 0, 1);
    public static string Hit(int amount) => "int";
    public static string Hit(float amount) => "float";

    static void Overloads()
    {
        foreach (var type in new[] { "Single", "Int32" })
        {
            var want = type == "Int32" ? "int" : "float";
            var signature = new System.Collections.Generic.List<object> { type + " renamed" };
            var r = (System.Collections.Generic.Dictionary<string, object>)Explorer.Invoke(J.Obj("id", "t:" + typeof(Regression).AssemblyQualifiedName,
                "member", "Hit", "args", new System.Collections.Generic.List<object> { 2L }, "signature", signature));
            if ((string)r["result"] != want) throw new Exception("Explorer called the wrong overload for " + type);
            var called = Refs.Call(J.Obj("ns", "", "class", "Regression", "method", "Hit", "params", 1L, "signature", signature, "instance", "static"),
                new System.Collections.Generic.List<object> { 2L });
            if ((string)called != want) throw new Exception("A saved method called the wrong overload for " + type);
        }
    }

    // The game thread waits for a lock in native code (as main_thread::Mutex does)
    // while the lock's holder waits for a job only that thread can run.
    static void GameThreadCallsBack()
    {
        var events = new System.Collections.Generic.List<string>();
        Pump.Hook native = (what, request) => events.Add(what + ":" + request);
        Entry.Handle("{\"op\":\"gamethread\",\"args\":{\"hook\":\"" + Marshal.GetFunctionPointerForDelegate(native) + "\"}}");
        Pump.Tick();
        var features = new SemaphoreSlim(1);
        var queued = new ManualResetEventSlim();
        var holder = Task.Run(() => {
            features.Wait();
            queued.Set();
            try { return Entry.Handle("{\"op\":\"ping\",\"call\":7}"); }
            finally { features.Release(); }
        });
        queued.Wait();
        Thread.Sleep(100);
        // Only the game thread may run the queue.
        Task.Run(() => Entry.Handle("drain")).Wait();
        if (holder.IsCompleted) throw new Exception("The queue ran off the game thread");
        var clock = System.Diagnostics.Stopwatch.StartNew();
        while (!features.Wait(1)) Entry.Handle("drain");
        features.Release();
        if (clock.ElapsedMilliseconds > 1000 || !holder.Result.Contains("pong"))
            throw new Exception("The game thread stalled " + clock.ElapsedMilliseconds + " ms: " + holder.Result);
        if (string.Join(" ", events) != "0:0 1:7 2:7") throw new Exception("Wrong reports: " + string.Join(" ", events));

        // The sender gives up on a job that is running: it ends once, and later jobs still run.
        int runs = 0, later = 0;
        var slow = Task.Run(() => {
            try { Pump.Run(() => { Thread.Sleep(5500); return ++runs; }); return ""; }
            catch (TimeoutException e) { return e.Message; }
        });
        Thread.Sleep(100);
        Pump.Tick();
        var next = Task.Run(() => Pump.Run(() => ++later));
        while (!next.IsCompleted) Pump.Drain();
        Pump.Tick();
        if (!slow.Result.StartsWith("Operation already started") || runs != 1 || later != 1)
            throw new Exception("Give up failed: " + slow.Result + ", " + runs + ", " + later);
        GC.KeepAlive(native);
    }

    // ---- what Discover may offer, and what it says about the rest ----
    static void Require(bool ok, string what) { if (!ok) throw new Exception(what); }

    static void DiscoverRows()
    {
        var reply = JsonSerializer.SerializeToElement(Discover.Run(J.Obj()));
        var rows = new System.Collections.Generic.Dictionary<string, JsonElement>();
        int unusable = 0;
        foreach (var cat in reply.GetProperty("categories").EnumerateArray())
        {
            int good = 0;
            foreach (var row in cat.GetProperty("items").EnumerateArray())
            {
                if (row.GetProperty("usable").GetBoolean()) good++; else unusable++;
                rows[row.GetProperty("ref").GetProperty("class").GetString() + "." + row.GetProperty("member").GetString()] = row.Clone();
            }
            Require(good <= 10, "More than 10 usable rows in " + cat.GetProperty("id").GetString());
        }
        Require(unusable <= 40, unusable + " unusable rows");
        string Why(string name)
        {
            Require(rows.ContainsKey(name), "Discover lost " + name);
            var row = rows[name];
            var reason = row.GetProperty("reason").GetString();
            Require(row.GetProperty("usable").GetBoolean() == (reason == ""), name + " usable does not match its reason");
            return reason;
        }
        const string NoObject = "No live object. Load into the world and press Look again.";

        // Twelve read-only rows outrank these, and must not take their place.
        Require(Why("PlayerGravityLocked.GravityA") == "Read-only.", "A read-only field reads " + Why("PlayerGravityLocked.GravityA"));
        Require(Why("Gravity.GravityScale") == "", "A usable row was crowded out");

        // "Run" alone is a play session, a skill or a key. A run speed is found by "speed".
        Require(!rows.ContainsKey("RunManager.HasRunEnded"), "HasRunEnded is not a movement speed");
        Require(Why("RunManager.RunSpeed") == "", "RunSpeed is missing");

        // Forty-five rows of one dead object are one lookup, and must not hide a live one.
        Require(Why("JumpLive.JumpExtraTallBoost") == "", "A live row was not reached: " + Why("JumpLive.JumpExtraTallBoost"));

        Require(Why("DiscoverHero.Health") == "" && rows["DiscoverHero.Health"].GetProperty("target").GetString() == "DiscoverHero", "Health row");
        Require(Why("DiscoverHero.MaxHealth") == "Read-only.", "readonly field");
        Require(Why("DiscoverHero.Mana") == "Read-only.", "get-only property");
        Require(!rows.ContainsKey("DiscoverHero.BaseHealth"), "A constant was listed");
        Require(Why("DiscoverHero.Noclip") == "", "An action with a live object");
        Require(Why("DiscoverGhost.Fly") == NoObject, "An action with no object is offered");
        Require(Why("DiscoverHero.Cheat") == "Needs a value Seer cannot supply: Object.", Why("DiscoverHero.Cheat"));
        Require(Why("DiscoverHero.Debug") == "Needs a value Seer cannot supply: Int32.", Why("DiscoverHero.Debug"));

        Require(Why("DiscoverHero.GodMode") == "", "A function with simple values: " + Why("DiscoverHero.GodMode"));
        var god = rows["DiscoverHero.GodMode"];
        var shape = string.Join(" ", System.Linq.Enumerable.Select(god.GetProperty("params").EnumerateArray(),
            p => p.GetProperty("name").GetString() + ":" + p.GetProperty("type").GetString() + ":" + p.GetProperty("kind").GetString()));
        Require(shape == "on:Boolean:bool who:String:string mood:DiscoverMood:enum power:Single:number", "params " + shape);
        var choices = god.GetProperty("params")[2].GetProperty("choices").GetRawText();
        Require(choices == "[{\"name\":\"Calm\",\"value\":0},{\"name\":\"Angry\",\"value\":7}]", "choices " + choices);
        Require(god.GetProperty("score").GetInt64() < rows["DiscoverHero.Invincible"].GetProperty("score").GetInt64(),
            "A function with values ranks above one without");

        var call = (System.Collections.Generic.Dictionary<string, object>)Json.Parse(god.GetProperty("ref").GetRawText());
        Refs.Call(call, new System.Collections.Generic.List<object> { "true", "me", 7L, 2.5 });
        Require(DiscoverHero.Instance.Said == "True me Angry 2.5", "The call got " + DiscoverHero.Instance.Said);
        // Gone before the click: a message, not a crash.
        var hero = DiscoverHero.Instance;
        DiscoverHero.Instance = null;
        try { Refs.Call(call, new System.Collections.Generic.List<object> { true, "", 0L, 0L }); Require(false, "Called a missing object"); }
        catch (InvalidOperationException e) { Require(e.Message.Contains("no live"), e.Message); }
        DiscoverHero.Instance = hero;
    }

    static void DumpText()
    {
        var dir = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "seer-dump-" + Environment.ProcessId, "mono");
        Dumper.Run(J.Obj("dir", dir));
        var text = System.IO.File.ReadAllText(System.IO.Path.Combine(dir, "dump.cs"));
        System.IO.Directory.Delete(System.IO.Path.GetDirectoryName(dir), true);
        string Block(string header)
        {
            int at = text.IndexOf(header + "\n{", StringComparison.Ordinal);
            Require(at >= 0, "Dump has no \"" + header + "\"");
            return text.Substring(at, text.IndexOf("\n}\n", at, StringComparison.Ordinal) - at);
        }
        var colors = Block("enum DumpColor : byte");
        Require(colors.Contains("A = 4,") && !colors.Contains("value__"), colors);
        var thing = Block("class DumpThing : DumpBase<DumpThing>");
        foreach (var line in new[] { "const Int32 Max = 5;", "const String Greeting = \"a\\nb\";", "DumpThing(Int32 size);",
                 "static DumpThing op_Addition(DumpThing a, DumpThing b);", "event Action Changed;", "List<Int32>[] Buckets;", "Int32 Auto { get; set; }" })
            Require(thing.Contains("    " + line), "Dump misses " + line + thing);
        foreach (var junk in new[] { "k__BackingField", "add_Changed", "get_Auto", "Action Changed;\n    Action Changed", "<" + "Auto" })
            Require(!thing.Contains(junk), "Dump lists " + junk + thing);
        Require(thing.Split("Changed").Length == 2, "The event's backing field is listed" + thing);

        // Features saved before arrays of generics had readable names must still match.
        foreach (var saved in new[] { "List<Int32>[] buckets", "List`1[] buckets" })
            Require(Bindings.Member(typeof(DumpThing), "method", "Fill", -1, new System.Collections.Generic.List<object> { saved }) != null,
                "Lost the signature " + saved);
        Require(Unity.Friendly(typeof(System.Collections.Generic.List<int>[])) == "List<Int32>[]", "Friendly array");
    }

    static void Main()
    {
        Entry.Handle("{\"op\":\"set\",\"args\":{\"id\":\"t:" + typeof(Regression).AssemblyQualifiedName + "\",\"member\":\"Big\",\"value\":18446744073709551615}}");
        if (Big != ulong.MaxValue) throw new Exception("A large unsigned value arrived as " + Big);
        var culture = System.Globalization.CultureInfo.CurrentCulture;
        System.Globalization.CultureInfo.CurrentCulture = new System.Globalization.CultureInfo("de-DE");
        var shown = Row("t:" + typeof(Regression).AssemblyQualifiedName, "Money")["value"];
        if (Json.Write(shown) != "12.5") throw new Exception("A decimal reads as " + Json.Write(shown));
        foreach (var pair in new[] { new[] { "Spot", "1.5, 2, 3" }, new[] { "Tint", "1, 0.5, 0, 1" } })
        {
            var id = "t:" + typeof(Regression).AssemblyQualifiedName;
            var text = (string)Row(id, pair[0])["value"];
            if (text != pair[1]) throw new Exception(pair[0] + " reads as " + text);
            Explorer.Set(J.Obj("id", id, "member", pair[0], "value", text));
        }
        System.Globalization.CultureInfo.CurrentCulture = culture;
        Structs();
        Overloads();
        GodotMenuSteps();
        DiscoverRows();
        DumpText();
        Check("\"field\":\"Health\",\"type\":\"Int32\"", "ok");
        Check("\"field\":\"Health\",\"type\":\"String\"", "broken");
        Check("\"field\":\"Healt\",\"type\":\"Int32\"", "pending");
        foreach (var pair in new[] { "godMode|e", "GetMaxHp|SetMaxHp", "maxSpeed|minSpeed" })
            if (Unity.Closest(pair.Split('|')[0], new[] { pair.Split('|')[1] }) != null) throw new Exception("Guessed " + pair);
        Check("\"method\":\"Heal\",\"params\":2", "broken");
        Check("\"method\":\"Heall\",\"params\":2", "broken");
        var r = new System.Collections.Generic.Dictionary<string, object> {
            {"ns", "DotnetGame"}, {"class","Player"}, {"field","Health"},
            {"instance","static:DotnetGame.World::LocalPlayer"}
        };
        var root = Inspect("t:DotnetGame.World");
        string players = null;
        foreach (var row in root.GetProperty("sections")[0].GetProperty("members").EnumerateArray())
            if (row.GetProperty("name").GetString() == "Players") players = row.GetProperty("link").GetString();
        var items = Inspect(players).GetProperty("sections")[0].GetProperty("members");
        var second = Inspect(items[1].GetProperty("link").GetString()).GetProperty("instance").GetString();
        var selected = new System.Collections.Generic.Dictionary<string, object>(r);
        selected["instance"] = second;
        if (second != "static:DotnetGame.World::Players[1]" || !Refs.Write(selected, 65) ||
            DotnetGame.World.Players[1].Health != 65 || DotnetGame.World.Players[0].Health != 100)
            throw new Exception("Explorer lost the selected player");
        var discovered = new System.Collections.Generic.List<System.Collections.Generic.Dictionary<string, object>>();
        Discover.Nested(new[] { typeof(DotnetGame.World).GetField("Players") }, discovered);
        if (!discovered.Exists(h => (string)h["member"] == "Health" &&
            (string)((System.Collections.Generic.Dictionary<string,object>)h["ref"])["instance"] == second))
            throw new Exception("Discovery missed the second player");
        discovered.Clear();
        Discover.Nested(new[] { typeof(Regression).GetField("Run") }, discovered);
        var routes = discovered.ConvertAll(h => (string)((System.Collections.Generic.Dictionary<string,object>)h["ref"])["instance"]);
        if (!discovered.Exists(h => (string)h["member"] == "_gold")) throw new Exception("Discovery lost the gold");
        if (!discovered.Exists(h => (string)h["member"] == "_currentHp")) throw new Exception("Discovery missed the creature's health");
        if (discovered.Exists(h => (string)h["member"] == "_concurrencyLimit")) throw new Exception("Discovery took concurrency for a currency");
        if (routes.Exists(x => x.Contains("Units["))) throw new Exception("Discovery walked a whole list of units");
        var hero = new DotnetGame.Player();
        foreach (var field in new[] { "Heroes", "Party", "Teams" })
        {
            Heroes["a.b[]:\u96ea"] = hero;
            Party.Add(hero);
            Teams[7] = new() { hero };
            discovered.Clear();
            Discover.Nested(new[] { typeof(Regression).GetField(field) }, discovered);
            var health = discovered.Find(h => (string)h["member"] == "Health");
            if (health == null) throw new Exception("Missing collection " + field);
            var target = (System.Collections.Generic.Dictionary<string,object>)health["ref"];
            target["_seerOwner"] = Refs.Owner(target);
            if (!Refs.Write(target, 67) || hero.Health != 67) throw new Exception("Write failed " + field);
            Heroes.Clear(); Party.Clear(); Teams.Clear();
            Heroes["a.b[]:\u96ea"] = new DotnetGame.Player();
            Party.Add(new DotnetGame.Player());
            Teams[7] = new() { new DotnetGame.Player() };
            if (Refs.Write(target, 68)) throw new Exception("Retargeted " + field);
            target.Remove("_seerOwner");
            if (field == "Party" && Refs.Owner(target) != "") throw new Exception("Set position reused");
            Heroes.Clear(); Party.Clear(); Teams.Clear();
        }
        var nested = new System.Collections.Generic.Dictionary<string, object>(r);
        nested["instance"] = "static:Regression::Root.Players[only]";
        if (Refs.Owner(nested) != "") throw new Exception("Empty list resolved");
        Root.Players.Add(new DotnetGame.Player());
        if (!Refs.Write(nested, 71) || Root.Players[0].Health != 71) throw new Exception("Nested write failed");
        Root.Players.Add(new DotnetGame.Player());
        if (Refs.Owner(nested) != "" || Refs.Write(nested, 72)) throw new Exception("Ambiguous player resolved");
        nested["instance"] = "static:Regression::Root.Players[1]";
        if (!Refs.Write(nested, 72) || Root.Players[1].Health != 72 || Root.Players[0].Health != 71)
            throw new Exception("Second player selection failed");
        nested["_seerOwner"] = Refs.Owner(nested);
        Root.Players.Reverse();
        if (Refs.Write(nested, 73)) throw new Exception("Stale index write accepted");
        nested.Remove("_seerOwner");
        foreach (var index in new[] { "-1", "2", "", "999999999999" })
        {
            nested["instance"] = "static:Regression::Root.Players[" + index + "]";
            if (Refs.Owner(nested) != "") throw new Exception("Invalid index accepted");
        }
        var token = Refs.Owner(r);
        if (string.IsNullOrEmpty(token) || token != Refs.Owner(r)) throw new Exception("Missing stable owner");
        r["_seerOwner"] = token;
        if (!Refs.Write(r, 77)) throw new Exception("Current owner rejected");
        DotnetGame.World.LocalPlayer = null;
        if (Refs.Owner(r) != "" || Refs.Write(r, 44)) throw new Exception("Missing player accepted");
        DotnetGame.World.LocalPlayer = new DotnetGame.Player();
        if (token == Refs.Owner(r) || Refs.Write(r, 44) || DotnetGame.World.LocalPlayer.Health != 100)
            throw new Exception("Stale write reached a replacement player");
        r["_seerOwner"] = Refs.Owner(r);
        if (!Refs.Write(r, 55) || DotnetGame.World.LocalPlayer.Health != 55) throw new Exception("Rebind failed");
        // A null value (what the dashboard's NaN turns into) must not become 0.
        try { Refs.Write(r, null); throw new Exception("Null was written as a number"); }
        catch (ArgumentException) { }
        if (DotnetGame.World.LocalPlayer.Health != 55) throw new Exception("Null changed the value");
        typeof(Pump).GetField("installed", BindingFlags.NonPublic | BindingFlags.Static).SetValue(null, true);
        Pump.Tick();
        int count = 0;
        Task.Run(() => {
            try { Pump.Run(() => ++count); }
            catch (TimeoutException) { return; }
            throw new Exception("Expected a timeout");
        }).GetAwaiter().GetResult();
        Pump.Tick();
        if (count != 0) throw new Exception("Expired work ran on the next frame");
        GameThreadCallsBack();
        Console.WriteLine("Passed binding, player replacement, stale write, queued timeout and game thread tests.");
    }
}

// A run held like a Godot C# deck builder's: the player's health is on a creature object.
class TestRun { public System.Collections.Generic.List<TestSeat> _players = new() { new TestSeat() }; }
class TestSeat
{
    public int _gold = 99;
    public int _concurrencyLimit = 4;
    public TestBody Creature { get; } = new();
    public System.Collections.Generic.List<TestBody> Units = new() { new TestBody(), new TestBody() };
}
class TestBody { public int _currentHp = 40; public int _maxHp = 80; }

// ---- Discover fixtures ----
public enum DiscoverMood { Calm = 0, Angry = 7 }
public class DiscoverHero
{
    public static DiscoverHero Instance = new DiscoverHero();
    public string Said;
    public int Health = 5;
    public readonly int MaxHealth = 9;
    public const int BaseHealth = 1;
    public int Mana { get { return 3; } }
    public void GodMode(bool on, string who, DiscoverMood mood, float power) { Said = on + " " + who + " " + mood + " " + power.ToString(System.Globalization.CultureInfo.InvariantCulture); }
    public void Invincible() { }
    public void Noclip() { }
    public void Cheat(object thing) { }
    public void Debug(int a, int b, int c, int d, int e, int f, int g) { }
}
public class DiscoverGhost { public static DiscoverGhost Instance; public void Fly() { } }
public static class PlayerGravityLocked
{
    public static readonly float GravityA = 1, GravityB = 1, GravityC = 1, GravityD = 1, GravityE = 1, GravityF = 1,
        GravityG = 1, GravityH = 1, GravityI = 1, GravityJ = 1, GravityK = 1, GravityL = 1;
}
public static class Gravity { public static float GravityScale = 1; }

public class JumpDead
{
    public static JumpDead Instance;
    public float Jump_aa = 1, Jump_ab = 1, Jump_ac = 1, Jump_ad = 1, Jump_ae = 1, Jump_af = 1, Jump_ag = 1, Jump_ah = 1, Jump_ai = 1, Jump_aj = 1, Jump_ak = 1, Jump_al = 1, Jump_am = 1, Jump_an = 1, Jump_ao = 1, Jump_ba = 1, Jump_bb = 1, Jump_bc = 1, Jump_bd = 1, Jump_be = 1, Jump_bf = 1, Jump_bg = 1, Jump_bh = 1, Jump_bi = 1, Jump_bj = 1, Jump_bk = 1, Jump_bl = 1, Jump_bm = 1, Jump_bn = 1, Jump_bo = 1, Jump_ca = 1, Jump_cb = 1, Jump_cc = 1, Jump_cd = 1, Jump_ce = 1, Jump_cf = 1, Jump_cg = 1, Jump_ch = 1, Jump_ci = 1, Jump_cj = 1, Jump_ck = 1, Jump_cl = 1, Jump_cm = 1, Jump_cn = 1, Jump_co = 1;
}
public static class RunManager { public static bool HasRunEnded; public static float RunSpeed = 3; }
public class JumpLive { public float JumpExtraTallBoost = 2; }
public static class Shelf { public static JumpLive Kept = new JumpLive(); }  // a name Discover's object walk ignores

// ---- Dump fixtures ----
public enum DumpColor : byte { A = 4 }
public class DumpBase<T> { }
public class DumpThing : DumpBase<DumpThing>
{
    public const int Max = 5;
    public const string Greeting = "a\nb";
    public System.Collections.Generic.List<int>[] Buckets;
    public int Auto { get; set; }
    public event Action Changed;
    public DumpThing(int size) { Changed?.Invoke(); }
    public static DumpThing operator +(DumpThing a, DumpThing b) => a;
    public void Fill(System.Collections.Generic.List<int>[] buckets) { }
}
