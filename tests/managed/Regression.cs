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

    static void Main()
    {
        Check("\"field\":\"Health\",\"type\":\"Int32\"", "ok");
        Check("\"field\":\"Health\",\"type\":\"String\"", "broken");
        Check("\"field\":\"Healt\",\"type\":\"Int32\"", "healed");
        Check("\"method\":\"Heal\",\"params\":2", "broken");
        Check("\"method\":\"Heall\",\"params\":2", "broken");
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
        Console.WriteLine("Passed five binding checks and the queued timeout test.");
    }
}
