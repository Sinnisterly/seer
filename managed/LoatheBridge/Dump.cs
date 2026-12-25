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

        // One unreadable member (a type from a missing DLL) must not hide the rest.
        static void Guard(StringBuilder cs, string name, Action write)
        {
            int start = cs.Length;
            try { write(); }
            catch (Exception e)
            {
                cs.Length = start;
                cs.Append("    // could not read ").Append(name).Append(": ").Append(e.Message).Append('\n');
            }
        }

        static void Each<T>(StringBuilder cs, Func<T[]> list, Action<T> write) where T : MemberInfo
        {
            Guard(cs, typeof(T).Name, () => { foreach (var m in list()) Guard(cs, m.Name, () => write(m)); });
        }

        static bool CompilerMade(MemberInfo m)
        {
            return m.Name.StartsWith("<") || m.IsDefined(typeof(System.Runtime.CompilerServices.CompilerGeneratedAttribute), false);
        }

        static string Keyword(Type t)
        {
            return t == typeof(byte) ? "byte" : t == typeof(sbyte) ? "sbyte" : t == typeof(short) ? "short" : t == typeof(ushort) ? "ushort" :
                   t == typeof(uint) ? "uint" : t == typeof(long) ? "long" : t == typeof(ulong) ? "ulong" : "int";
        }

        static string Literal(object v)
        {
            if (v == null) return "null";
            if (v is string || v is char) return Json.Write(v.ToString());
            if (v is bool) return (bool)v ? "true" : "false";
            return Convert.ToString(v, System.Globalization.CultureInfo.InvariantCulture);
        }

        static string Arguments(MethodBase m)
        {
            var ps = m.GetParameters();
            var parts = new string[ps.Length];
            for (int i = 0; i < ps.Length; i++) parts[i] = Unity.Friendly(ps[i].ParameterType) + " " + ps[i].Name;
            return "(" + string.Join(", ", parts) + ");";
        }

        static int Members(StringBuilder cs, Type t)
        {
            int count = 0;
            if (t.IsEnum)
            {
                Each(cs, () => t.GetFields(BindingFlags.Public | BindingFlags.Static), f =>
                    cs.Append("    ").Append(f.Name).Append(" = ").Append(Literal(f.GetRawConstantValue())).Append(",\n"));
                return count;
            }
            var events = new HashSet<string>();
            Each(cs, () => t.GetEvents(All), e =>
            {
                events.Add(e.Name);
                var add = e.GetAddMethod(true);
                cs.Append("    ").Append(add != null && add.IsStatic ? "static " : "").Append("event ")
                  .Append(Unity.Friendly(e.EventHandlerType)).Append(' ').Append(e.Name).Append(";\n");
                count++;
            });
            Each(cs, () => t.GetFields(All), f =>
            {
                if (CompilerMade(f) || events.Contains(f.Name)) return;  // an event keeps its handlers in a field of the same name
                cs.Append("    ").Append(f.IsLiteral ? "const " : f.IsStatic ? "static " : "")
                  .Append(Unity.Friendly(f.FieldType)).Append(' ').Append(f.Name);
                if (f.IsLiteral) cs.Append(" = ").Append(Literal(f.GetRawConstantValue()));
                cs.Append(";\n");
                count++;
            });
            Each(cs, () => t.GetProperties(All), p =>
            {
                if (p.Name.StartsWith("<")) return;
                cs.Append("    ").Append(Unity.Friendly(p.PropertyType)).Append(' ').Append(p.Name).Append(" {")
                  .Append(p.CanRead ? " get;" : "").Append(p.CanWrite ? " set;" : "").Append(" }\n");
                count++;
            });
            Each(cs, () => t.GetConstructors(All), c =>
            {
                if (c.IsStatic || CompilerMade(c)) return;
                cs.Append("    ").Append(t.Name.Split('`')[0]).Append(Arguments(c)).Append('\n');
                count++;
            });
            Each(cs, () => t.GetMethods(All), m =>
            {
                // Property and event accessors are special names; so are operators, which stay.
                if (m.IsSpecialName && !m.Name.StartsWith("op_") || CompilerMade(m)) return;
                cs.Append("    ").Append(m.IsStatic ? "static " : "").Append(Unity.Friendly(m.ReturnType)).Append(' ')
                  .Append(m.Name).Append(Arguments(m)).Append('\n');
                count++;
            });
            return count;
        }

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

            var cs = new StringBuilder("// Dumped by Seer. Game code only, engine and system assemblies are left out.\n\n");
            int types = 0, members = 0;
            foreach (var t in Discover.GameTypes())
            {
                types++;
                cs.Append("// ").Append(t.Assembly.GetName().Name).Append('\n');
                Guard(cs, t.Name, () =>
                {
                    cs.Append(t.IsEnum ? "enum " : t.IsValueType ? "struct " : t.IsInterface ? "interface " : "class ").Append(t.FullName);
                    if (t.IsEnum) cs.Append(" : ").Append(Keyword(Enum.GetUnderlyingType(t)));
                    else if (t.BaseType != null && t.BaseType != typeof(object) && t.BaseType != typeof(ValueType))
                        cs.Append(" : ").Append(t.BaseType.IsGenericType ? Unity.Friendly(t.BaseType) : t.BaseType.FullName);
                });
                cs.Append("\n{\n");
                members += Members(cs, t);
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
