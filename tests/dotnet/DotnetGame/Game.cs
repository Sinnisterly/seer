// A tiny stand-in for a .NET game: a player that takes damage every second, some
// statics and a list. Run as an app (DotnetGame.exe <seconds>) or hosted by
// DotnetHost.exe the way Godot's exported games start .NET.
using System;
using System.Collections.Generic;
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

        static int Loop(int seconds)
        {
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
