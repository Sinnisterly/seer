// A tiny stand-in for a .NET game: a player that takes damage every second, some
// statics and a list. Run as an app (DotnetGame.exe <seconds>) or hosted by
// DotnetHost.exe the way Godot's exported games start .NET.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;

namespace DotnetGame
{
    public class Player
    {
        public string Name = "Hero";
        public int Health = 100;
        public float Speed = 5.5f;
        public bool GodMode;
        public int Gold { get; set; } = 50;

        public void Heal() { Health = 100; }
        public void SetGodMode(bool on) { GodMode = on; }
        public void AddGold(int amount) { Gold += amount; }
    }

    public static class World
    {
        public static Player LocalPlayer = new Player();
        public static List<Player> Players = new List<Player> { LocalPlayer, new Player { Name = "Buddy" } };
        public static int Day = 1;
    }

    public static class Program
    {
        public static int Main(string[] args)
        {
            int seconds = args.Length > 0 && int.TryParse(args[0], out var s) ? s : 20;
            return Loop(seconds);
        }

        // Called by DotnetHost.exe. size carries the number of seconds.
        public static int Run(IntPtr arg, int size) => Loop(size);

        [DllImport("version.dll")] static extern int Loathe_FeatureCount();
        [DllImport("version.dll")] static extern int Loathe_ToggleFeature(string id);

        // With a frames.flag file: plays a game with a frame loop. It runs the bridge's
        // queue once a frame, as Godot would, and uses Seer's C API on that same thread.
        static int Frames(int seconds)
        {
            Type pump = null;
            for (int i = 0; i < 600 && pump == null; i++, Thread.Sleep(100))
                foreach (var a in AppDomain.CurrentDomain.GetAssemblies())
                    pump = pump ?? a.GetType("Loathe.Bridge.Pump");
            if (pump == null) { Console.WriteLine("game: no bridge"); return 1; }
            pump.GetField("installed", BindingFlags.NonPublic | BindingFlags.Static).SetValue(null, true);
            var tick = (Action)Delegate.CreateDelegate(typeof(Action), pump.GetMethod("Tick"));
            var clock = Stopwatch.StartNew();
            long worst = 0, frames = 0, toggles = 0;
            while (clock.Elapsed.TotalSeconds < seconds)
            {
                tick();
                Thread.Sleep(16);
                if (clock.Elapsed.TotalSeconds < 3) continue;  // let the features start
                var call = Stopwatch.StartNew();
                Loathe_FeatureCount();
                if (++frames % 20 == 0) toggles += Loathe_ToggleFeature("speed");
                worst = Math.Max(worst, call.ElapsedMilliseconds);
            }
            Console.WriteLine($"game: {frames} frames, {toggles} toggles, longest C API call {worst} ms");
            return worst < 1000 && toggles > 0 ? 0 : 1;
        }
        static int Loop(int seconds)
        {
            if (File.Exists("frames.flag")) return Frames(seconds);
            var p = World.LocalPlayer;
            Console.WriteLine($"game: player {p.Name}, health {p.Health}");
            for (int i = 0; i < seconds * 10; i++)
            {
                Thread.Sleep(100);
                if (i % 10 != 9) continue;
                if (!p.GodMode) p.Health -= 3;
                if (p.Health < 40) p.Health = 100;
            }
            Console.WriteLine($"game: done, health {p.Health}, gold {p.Gold}, god {p.GodMode}");
            return 0;
        }
    }
}
