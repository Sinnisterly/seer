// Drop this file into a Unity C# mod menu to show features made in the Loathe
// dashboard. It talks to the proxy DLL (version.dll, dinput8.dll, ...) through
// its plain C exports, so it needs no extra references.
//
//   if (LoatheFeatures.Available && LoatheFeatures.Changed()) rows = LoatheFeatures.Snapshot();
//
// See SelfFoundPage.cs for a ready IMGUI tab.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

namespace Loathe
{
    public sealed class LoatheFeature
    {
        public string Id, Name, Kind, Hotkey, Reason;
        public bool Enabled, IsAvailable, HasValue, IsAction;
        public double Value, Min, Max, Step;
    }

    public static class LoatheFeatures
    {
        [StructLayout(LayoutKind.Sequential)]
        struct Raw
        {
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = 64)] public byte[] id;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = 128)] public byte[] name;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] public byte[] kind;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = 32)] public byte[] hotkey;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = 128)] public byte[] reason;
            public int enabled, available, has_value, is_action;
            public double value, min, max, step;
        }

        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate ulong RevisionFn();
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int CountFn();
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int GetFn(int index, ref Raw raw);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int IdFn(byte[] id);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int IdIntFn(byte[] id, int on);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int IdDoubleFn(byte[] id, double v);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int IdStrFn(byte[] id, byte[] s);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int OpenFn();

        [DllImport("kernel32", CharSet = CharSet.Unicode)] static extern IntPtr GetModuleHandleW(string name);
        [DllImport("kernel32", CharSet = CharSet.Ansi, BestFitMapping = false)] static extern IntPtr GetProcAddress(IntPtr module, string name);

        static readonly string[] ProxyNames = { "version.dll", "dinput8.dll", "winmm.dll", "dxgi.dll", "d3d9.dll" };

        static bool loaded;
        static IntPtr module;
        static RevisionFn revision;
        static CountFn count;
        static GetFn get;
        static IdFn toggle, trigger;
        static IdIntFn setEnabled;
        static IdDoubleFn setValue;
        static IdStrFn setHotkey;
        static OpenFn openDashboard;
        static ulong seen = ulong.MaxValue;

        // True when a Loathe proxy DLL is loaded in this game.
        public static bool Available { get { Load(); return module != IntPtr.Zero; } }

        static T Fn<T>(string name) where T : class
        {
            IntPtr p = GetProcAddress(module, name);
            return p == IntPtr.Zero ? null : Marshal.GetDelegateForFunctionPointer(p, typeof(T)) as T;
        }

        static void Load()
        {
            if (loaded) return;
            loaded = true;
            foreach (var n in ProxyNames)
            {
                IntPtr m = GetModuleHandleW(n);
                if (m != IntPtr.Zero && GetProcAddress(m, "Loathe_Version") != IntPtr.Zero) { module = m; break; }
            }
            if (module == IntPtr.Zero) return;
            revision = Fn<RevisionFn>("Loathe_FeaturesRevision");
            count = Fn<CountFn>("Loathe_FeatureCount");
            get = Fn<GetFn>("Loathe_GetFeature");
            toggle = Fn<IdFn>("Loathe_ToggleFeature");
            trigger = Fn<IdFn>("Loathe_TriggerFeature");
            setEnabled = Fn<IdIntFn>("Loathe_SetFeatureEnabled");
            setValue = Fn<IdDoubleFn>("Loathe_SetFeatureValue");
            setHotkey = Fn<IdStrFn>("Loathe_SetFeatureHotkey");
            openDashboard = Fn<OpenFn>("Loathe_OpenDashboard");
        }

        static byte[] Utf8(string s)
        {
            var b = Encoding.UTF8.GetBytes(s ?? "");
            Array.Resize(ref b, b.Length + 1);
            return b;
        }

        static string Text(byte[] b)
        {
            if (b == null) return "";
            int n = Array.IndexOf(b, (byte)0);
            return Encoding.UTF8.GetString(b, 0, n < 0 ? b.Length : n);
        }

        // Bumps on every change from the dashboard, a hotkey or another menu.
        public static ulong Revision { get { Load(); return revision != null ? revision() : 0; } }

        // True once per change. Call it every frame and rebuild your rows when it says so.
        public static bool Changed()
        {
            ulong r = Revision;
            if (r == seen) return false;
            seen = r;
            return true;
        }

        public static List<LoatheFeature> Snapshot()
        {
            var list = new List<LoatheFeature>();
            Load();
            if (count == null || get == null) return list;
            int n = count();
            for (int i = 0; i < n; i++)
            {
                var raw = new Raw();
                if (get(i, ref raw) == 0) continue;
                list.Add(new LoatheFeature
                {
                    Id = Text(raw.id), Name = Text(raw.name), Kind = Text(raw.kind), Hotkey = Text(raw.hotkey), Reason = Text(raw.reason),
                    Enabled = raw.enabled != 0, IsAvailable = raw.available != 0, HasValue = raw.has_value != 0, IsAction = raw.is_action != 0,
                    Value = raw.value, Min = raw.min, Max = raw.max, Step = raw.step,
                });
            }
            return list;
        }

        public static bool Toggle(string id) { Load(); return toggle != null && toggle(Utf8(id)) != 0; }
        public static bool SetEnabled(string id, bool on) { Load(); return setEnabled != null && setEnabled(Utf8(id), on ? 1 : 0) != 0; }
        public static bool SetValue(string id, double v) { Load(); return setValue != null && setValue(Utf8(id), v) != 0; }
        public static bool SetHotkey(string id, string key) { Load(); return setHotkey != null && setHotkey(Utf8(id), Utf8(key)) != 0; }
        public static bool Trigger(string id) { Load(); return trigger != null && trigger(Utf8(id)) != 0; }
        public static bool OpenDashboard() { Load(); return openDashboard != null && openDashboard() != 0; }
    }
}
