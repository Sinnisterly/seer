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
        static string dragging;   // feature id whose slider has a value not sent yet
        static float dragged;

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
                    float shown = dragging == f.Id ? dragged : (float)f.Value;
                    bool changed = GUI.changed;
                    GUI.changed = false;
                    float v = GUILayout.HorizontalSlider(shown, (float)f.Min, (float)f.Max, GUILayout.Width(140));
                    // Only a drag counts. A value outside the range or off the step grid is left alone.
                    if (GUI.changed)
                    {
                        if (f.Step > 0) v = Mathf.Round(v / (float)f.Step) * (float)f.Step;
                        dragging = f.Id;
                        dragged = shown = v;
                    }
                    GUI.changed |= changed;
                    GUILayout.Label(shown.ToString("0.##"), GUILayout.Width(50));
                }
                GUI.enabled = true;
                string key = listening == f.Id ? "Press a key..." : (f.Hotkey.Length > 0 ? f.Hotkey : "Set key");
                if (GUILayout.Button(key, GUILayout.Width(110))) listening = listening == f.Id ? null : f.Id;
                GUILayout.EndHorizontal();
                if (!f.IsAvailable) GUILayout.Label("  Unavailable: " + f.Reason);
            }
            GUILayout.EndScrollView();

            // Send a slider's value once, when the mouse lets go.
            if (dragging != null && GUIUtility.hotControl == 0)
            {
                LoatheFeatures.SetValue(dragging, dragged);
                dragging = null;
            }

            // Hotkey capture: Escape clears, any key the runtime knows binds.
            var e = Event.current;
            if (listening != null && e.type == EventType.KeyDown && e.keyCode != KeyCode.None)
            {
                string name = e.keyCode == KeyCode.Escape ? "" : KeyName(e.keyCode.ToString());
                if (name != null)
                {
                    string mods = name.Length == 0 ? "" : (e.control ? "Ctrl+" : "") + (e.shift ? "Shift+" : "") + (e.alt ? "Alt+" : "");
                    LoatheFeatures.SetHotkey(listening, mods + name);
                    listening = null;
                }
                e.Use();
            }
        }

        // Unity's key name as the runtime spells it. Null for modifiers, which are
        // still being held for the real key, and for keys the runtime can not bind.
        static string KeyName(string key)
        {
            if (key.Length == 1) return key;
            if (key.StartsWith("Alpha")) return key.Substring(5);
            if (key == "Return" || key == "KeypadEnter") return "Enter";
            if (key.StartsWith("Keypad")) return key.Length == 7 ? "Num" + key[6] : null;
            if (key.EndsWith("Arrow")) return key.Substring(0, key.Length - 5);
            if (key[0] == 'F' && char.IsDigit(key[1])) return key;
            switch (key)
            {
                case "Space": case "Tab": case "Backspace": case "Insert": case "Delete":
                case "Home": case "End": case "PageUp": case "PageDown": return key;
                default: return null;
            }
        }
    }
}
