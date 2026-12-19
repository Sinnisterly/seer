// What the running game says about itself: its version, name, company and the
// graphics API Unity picked. Runs on the main thread (Unity's Application and
// SystemInfo calls want it).
using System;
using System.Collections.Generic;
using System.Reflection;

namespace Loathe.Bridge
{
    public static class GameInfo
    {
        public static object Read()
        {
            if (GodotApi.Present)
            {
                string gv = "", gfrom = "";
                gv = FromCode(out gfrom);
                string setting = GodotApi.Setting("application/config/version");
                if (gv.Length == 0 && setting.Length > 0) { gv = setting; gfrom = "the project's application/config/version"; }
                return J.Obj("version", gv, "versionFrom", gfrom, "product", GodotApi.Setting("application/config/name"), "company", "",
                             "graphics", "", "graphicsDevice", "");
            }
            var app = Unity.T("UnityEngine.Application");
            var sys = Unity.T("UnityEngine.SystemInfo");
            string appVersion = Prop(app, "version"), product = Prop(app, "productName"), company = Prop(app, "companyName");
            string device = Prop(sys, "graphicsDeviceType");
            string from = "";
            string version = FromCode(out from);
            if (version.Length == 0 && appVersion.Length > 0) { version = appVersion; from = "Application.version"; }
            return J.Obj("version", version, "versionFrom", from, "product", product, "company", company,
                         "graphics", Api(device), "graphicsDevice", device);
        }

        static string Prop(Type t, string name)
        {
            try
            {
                var p = t != null ? t.GetProperty(name, BindingFlags.Public | BindingFlags.Static) : null;
                var v = p != null ? p.GetValue(null, null) : null;
                return v != null ? v.ToString() : "";
            }
            catch { return ""; }
        }

        static string Api(string device)
        {
            switch (device)
            {
                case "Direct3D11": return "dx11";
                case "Direct3D12": return "dx12";
                case "Vulkan": return "vulkan";
                case "OpenGLCore":
                case "OpenGLES2":
                case "OpenGLES3": return "opengl";
                case "Direct3D9": return "dx9";
                default: return "";
            }
        }

        // Many games keep their real version in code, not in Application.version: a class named
        // like Version with GetVersionString() or CurrentVersion. Only read-only looking members
        // are tried, and only ones that return text or a small value.
        static string FromCode(out string from)
        {
            from = "";
            foreach (var t in Discover.GameTypes())
            {
                string n = t.Name;
                if (n != "Version" && n != "GameVersion" && n != "BuildInfo" && n != "AppVersion" && n != "VersionInfo") continue;
                foreach (var m in t.GetMethods(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static))
                {
                    if (m.ReturnType != typeof(string) || m.IsGenericMethod || !m.Name.StartsWith("Get") || m.Name.IndexOf("Version", StringComparison.Ordinal) < 0) continue;
                    var ps = m.GetParameters();
                    bool optional = true;
                    foreach (var p in ps) if (!p.IsOptional) optional = false;
                    if (!optional) continue;
                    var args = new object[ps.Length];
                    for (int i = 0; i < ps.Length; i++) args[i] = ps[i].DefaultValue;
                    string v = Safe(() => m.Invoke(null, args));
                    if (Looks(v)) { from = t.Name + "." + m.Name + "()"; return v; }
                }
                foreach (var name in new[] { "CurrentVersion", "Current", "version", "Version", "VERSION" })
                {
                    var f = t.GetField(name, BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
                    var p = t.GetProperty(name, BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
                    string v = f != null ? Safe(() => f.GetValue(null)) : p != null && p.GetGetMethod(true) != null ? Safe(() => p.GetValue(null, null)) : "";
                    if (Looks(v)) { from = t.Name + "." + name; return v; }
                }
            }
            return "";
        }

        static string Safe(Func<object> get)
        {
            try { var v = get(); return v != null ? v.ToString() : ""; }
            catch { return ""; }
        }

        // "0.220.5", "1.0.32": short, has a digit and a dot, and is not a type name.
        static bool Looks(string v)
        {
            if (string.IsNullOrEmpty(v) || v.Length > 40 || v.IndexOf('.') < 0) return false;
            bool digit = false;
            foreach (char c in v) if (char.IsDigit(c)) digit = true;
            return digit && v.IndexOf("Version", StringComparison.Ordinal) < 0;
        }
    }
}
