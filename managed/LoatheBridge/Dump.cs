// Writes every game type to dump/mono (or dump/dotnet): dump.cs (fields, properties, methods) and
// assemblies.txt (where each assembly came from). Runs off the main thread; it only
// uses reflection, which Unity allows from any thread.
using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Text;

namespace Loathe.Bridge
{
    public static class Dumper
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly;

        public static object Run(Dictionary<string, object> a)
        {
            string dir = J.Str(a, "dir");
            if (dir.Length == 0) throw new ArgumentException("no folder given");
            Directory.CreateDirectory(dir);
            string folder = Path.GetFileName(dir.TrimEnd('\\', '/'));
            var files = new List<object>();
            var notes = new List<object>();

            var asm = new StringBuilder("# name | version | file on disk (empty means it was loaded from memory)\n");
            int fromMemory = 0;
            foreach (var x in AppDomain.CurrentDomain.GetAssemblies())
            {
                string loc = "";
                try { loc = x.Location ?? ""; } catch { }
                if (loc.Length == 0) fromMemory++;
                asm.Append(x.GetName().Name).Append(" | ").Append(x.GetName().Version).Append(" | ").Append(loc).Append('\n');
            }
            File.WriteAllText(Path.Combine(dir, "assemblies.txt"), asm.ToString());
            files.Add(folder + "/assemblies.txt");
            if (fromMemory > 0)
                notes.Add(GodotApi.Present ? fromMemory + " assemblies have no file on disk. Godot loads the game's own code from memory, so this is normal."
                                           : fromMemory + " assemblies have no file on disk. They were loaded from memory, often by other mods.");

            var cs = new StringBuilder("// Dumped by Seer (loathe-boilerplate). Game code only, engine and system assemblies are left out.\n\n");
            int types = 0, members = 0;
            foreach (var t in Discover.GameTypes())
            {
                types++;
                cs.Append("// ").Append(t.Assembly.GetName().Name).Append('\n');
                cs.Append(t.IsValueType ? "struct " : t.IsInterface ? "interface " : t.IsEnum ? "enum " : "class ").Append(t.FullName);
                if (t.BaseType != null && t.BaseType != typeof(object) && t.BaseType != typeof(ValueType)) cs.Append(" : ").Append(t.BaseType.FullName);
                cs.Append("\n{\n");
                if (t.IsEnum)
                {
                    try { foreach (var n in Enum.GetNames(t)) cs.Append("    ").Append(n).Append(",\n"); } catch { }
                }
                else
                {
                    try
                    {
                        foreach (var f in t.GetFields(All))
                        {
                            members++;
                            cs.Append("    ").Append(f.IsStatic ? "static " : "").Append(Unity.Friendly(f.FieldType)).Append(' ').Append(f.Name).Append(";\n");
                        }
                        foreach (var p in t.GetProperties(All))
                        {
                            members++;
                            cs.Append("    ").Append(Unity.Friendly(p.PropertyType)).Append(' ').Append(p.Name).Append(" {")
                              .Append(p.CanRead ? " get;" : "").Append(p.CanWrite ? " set;" : "").Append(" }\n");
                        }
                        foreach (var m in t.GetMethods(All))
                        {
                            if (m.IsSpecialName) continue;
                            members++;
                            var ps = m.GetParameters();
                            var parts = new string[ps.Length];
                            for (int i = 0; i < ps.Length; i++) parts[i] = Unity.Friendly(ps[i].ParameterType) + " " + ps[i].Name;
                            cs.Append("    ").Append(m.IsStatic ? "static " : "").Append(Unity.Friendly(m.ReturnType)).Append(' ')
                              .Append(m.Name).Append('(').Append(string.Join(", ", parts)).Append(");\n");
                        }
                    }
                    catch (Exception e) { cs.Append("    // could not read this type: ").Append(e.Message).Append('\n'); }
                }
                cs.Append("}\n\n");
            }
            File.WriteAllText(Path.Combine(dir, "dump.cs"), cs.ToString());
            files.Add(folder + "/dump.cs");
            notes.Add(types + " game types, " + members + " members");
            notes.Add(Unity.GameObject != null ? "The game's own DLLs are already readable: open the Managed folder in dnSpy or ILSpy for the full code."
                                               : "The game's own DLLs are already readable: open them in dnSpy or ILSpy for the full code.");
            return J.Obj("files", files, "notes", notes);
        }
    }
}
