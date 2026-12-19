// Sample "Self-found" tab for a Unity IMGUI (OnGUI) menu. Copy it next to
// LoatheFeatures.cs and call SelfFoundPage.Draw() inside your window. Swap the
// GUILayout calls for your menu's own widgets to match its look.
using System.Collections.Generic;
using UnityEngine;

namespace Loathe
{
    public static class SelfFoundPage
    {
        static List<LoatheFeature> rows = new List<LoatheFeature>();
        static Vector2 scroll;
        static string listening;  // feature id waiting for a hotkey press

        public static void Draw()
        {
            if (!LoatheFeatures.Available)
            {
                GUILayout.Label("Loathe is not loaded in this game.");
                return;
            }
            if (LoatheFeatures.Changed()) rows = LoatheFeatures.Snapshot();

            if (GUILayout.Button("Open dashboard")) LoatheFeatures.OpenDashboard();
            if (rows.Count == 0)
            {
                GUILayout.Label("No features yet. Make one in the dashboard: Explorer, then Save as feature.");
                return;
            }

            scroll = GUILayout.BeginScrollView(scroll);
            foreach (var f in rows)
            {
                GUILayout.BeginHorizontal();
                GUI.enabled = f.IsAvailable;
                if (f.IsAction)
                {
                    if (GUILayout.Button(f.Name, GUILayout.Width(220))) LoatheFeatures.Trigger(f.Id);
                }
                else
                {
                    bool on = GUILayout.Toggle(f.Enabled, f.Name, GUILayout.Width(220));
                    if (on != f.Enabled) LoatheFeatures.SetEnabled(f.Id, on);
                }
                if (f.HasValue)
                {
                    float v = GUILayout.HorizontalSlider((float)f.Value, (float)f.Min, (float)f.Max, GUILayout.Width(140));
                    if (f.Step > 0) v = Mathf.Round(v / (float)f.Step) * (float)f.Step;
                    if (Mathf.Abs(v - (float)f.Value) > 1e-6f) LoatheFeatures.SetValue(f.Id, v);
                    GUILayout.Label(f.Value.ToString("0.##"), GUILayout.Width(50));
                }
                GUI.enabled = true;
                string key = listening == f.Id ? "Press a key..." : (f.Hotkey.Length > 0 ? f.Hotkey : "Set key");
                if (GUILayout.Button(key, GUILayout.Width(110))) listening = listening == f.Id ? null : f.Id;
                GUILayout.EndHorizontal();
                if (!f.IsAvailable) GUILayout.Label("  Unavailable: " + f.Reason);
            }
            GUILayout.EndScrollView();

            // Hotkey capture: Escape clears, any other key binds.
            var e = Event.current;
            if (listening != null && e.type == EventType.KeyDown && e.keyCode != KeyCode.None)
            {
                string mods = (e.control ? "Ctrl+" : "") + (e.shift ? "Shift+" : "") + (e.alt ? "Alt+" : "");
                LoatheFeatures.SetHotkey(listening, e.keyCode == KeyCode.Escape ? "" : mods + e.keyCode);
                listening = null;
                e.Use();
            }
        }
    }
}
