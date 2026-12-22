using System;
using System.Reflection;
using System.Threading.Tasks;
using System.Text.Json;
using Loathe.Bridge;

class Regression
{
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
    readonly System.Collections.Generic.List<DotnetGame.Player> Players = new System.Collections.Generic.List<DotnetGame.Player>();

    static JsonElement Inspect(string id)
    {
        return JsonSerializer.SerializeToElement(Explorer.Inspect(J.Obj("id", id)));
    }

    static void Main()
    {
        Check("\"field\":\"Health\",\"type\":\"Int32\"", "ok");
        Check("\"field\":\"Health\",\"type\":\"String\"", "broken");
        Check("\"field\":\"Healt\",\"type\":\"Int32\"", "healed");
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
        Console.WriteLine("Passed binding, player replacement, stale write and queued timeout tests.");
    }
}
