// Games lock the cursor to the middle of the screen, so clicks would never reach a menu.
// Frees it while a menu is open and gives back what the game wanted. Main thread only.
using System;
using System.Collections.Generic;
using System.Reflection;

namespace Loathe.Bridge
{
    internal static class GameCursor
    {
        sealed class Setting
        {
            public PropertyInfo Property;
            public object Free, Wanted;
            public bool Held;
        }

        static List<Setting> settings;

        public static object Set(bool free)
        {
            if (settings == null)
            {
                var found = new List<Setting>();
                Add(found, "UnityEngine.Cursor", "lockState", 0);    // CursorLockMode.None
                Add(found, "UnityEngine.Cursor", "visible", true);
                Add(found, "Godot.Input", "MouseMode", 0);           // MouseModeEnum.Visible
                if (found.Count > 0) settings = found;
            }
            foreach (var s in settings ?? new List<Setting>())
            {
                try
                {
                    if (!free && !s.Held) continue;
                    var now = s.Property.GetValue(null, null);
                    if (free)
                    {
                        // Anything else than what Seer set is the game's newest wish.
                        if (!s.Held || !Equals(now, s.Free)) s.Wanted = now;
                        s.Property.SetValue(null, s.Free, null);
                    }
                    else if (Equals(now, s.Free)) s.Property.SetValue(null, s.Wanted, null);
                    s.Held = free;
                }
                catch { }
            }
            return J.Obj("ok", true);
        }

        static void Add(List<Setting> into, string type, string name, object free)
        {
            var p = Unity.T(type)?.GetProperty(name, BindingFlags.Public | BindingFlags.Static);
            if (p == null || !p.CanRead || !p.CanWrite) return;
            into.Add(new Setting { Property = p, Free = p.PropertyType.IsEnum ? Enum.ToObject(p.PropertyType, free) : free });
        }
    }
}
