// What the code view needs to know about a type or member. The bridge only points at it; the
// C# itself is written by Seer's C# reader, a separate program that reads the file on disk.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;

namespace Loathe.Bridge
{
    public static class Code
    {
        public static object Find(Dictionary<string, object> a)
        {
            string id = J.Str(a, "id"), name = J.Str(a, "member"), view = J.Str(a, "view");
            var type = id.StartsWith("t:") ? Unity.ByName(id.Substring(2)) : id.Length > 0 ? Explorer.Resolve(id).GetType() : null;
            if (type == null) return J.Obj("note", "The game has not loaded that type right now.");
            if (type.IsGenericType) type = type.GetGenericTypeDefinition();

            MemberInfo member = type;
            if (name.Length > 0) member = Member(type, name, Bindings.Signature(a));
            var title = type.FullName + (name.Length > 0 ? "." + name : "");
            if (member == null) return J.Obj("title", title, "note", "That type has no " + name + ".");

            var owner = member as Type ?? member.DeclaringType;
            if (owner.IsGenericType) owner = owner.GetGenericTypeDefinition();
            var asm = owner.Assembly;
            string file = "";
            try { file = asm.Location ?? ""; }
            catch (NotSupportedException) { return J.Obj("title", title, "note", "This code was made while the game ran, so there is no file to read."); }

            var dirs = new List<object>();
            if (file.Length > 0) dirs.Add(Path.GetDirectoryName(file));
            var bundle = "";
#if SEER_DOTNET
            dirs.Add(AppContext.BaseDirectory);
            bundle = Process.GetCurrentProcess().MainModule.FileName;  // single-file games keep their code in the exe
#else
            var core = typeof(object).Assembly.Location;
            if (!string.IsNullOrEmpty(core)) dirs.Add(Path.GetDirectoryName(core));  // the game's Managed folder
#endif
            return J.Obj("signature", Signature(member), "spec", J.Obj(
                "file", file, "assembly", asm.GetName().Name, "dirs", dirs, "bundle", bundle,
                "token", member.MetadataToken, "mvid", member.Module.ModuleVersionId.ToString(),
                "title", title, "view", view == "il" ? "il" : "csharp"));
        }

        internal static MemberInfo Member(Type type, string name, List<object> signature)
        {
            if (name == ".ctor") return type.GetConstructors(Unity.All).FirstOrDefault(c => Takes(c, signature));
            for (var t = type; t != null; t = t.BaseType)
            {
                var found = t.GetMember(name, Unity.All);
                if (found.Length == 0) continue;
                return found.FirstOrDefault(m => !(m is MethodBase) || Takes((MethodBase)m, signature)) ?? found[0];
            }
            return null;
        }

        static bool Takes(MethodBase m, List<object> signature)
        {
            if (signature == null) return true;
            var p = m.GetParameters();
            if (p.Length != signature.Count) return false;
            for (int i = 0; i < p.Length; i++)
            {
                var want = (signature[i] as string ?? "").Split(' ')[0];  // "int amount" and "int" both work
                if (want != Unity.Friendly(p[i].ParameterType) && want != p[i].ParameterType.Name) return false;
            }
            return true;
        }

        static string Signature(MemberInfo m)
        {
            var method = m as MethodBase;
            if (method != null)
            {
                var info = m as MethodInfo;
                return (method.IsStatic ? "static " : "") + (info == null ? "" : Unity.Friendly(info.ReturnType) + " ") + m.Name + "(" +
                       string.Join(", ", method.GetParameters().Select(p => Unity.Friendly(p.ParameterType) + " " + p.Name).ToArray()) + ")";
            }
            var field = m as FieldInfo;
            if (field != null) return Unity.Friendly(field.FieldType) + " " + m.Name;
            var property = m as PropertyInfo;
            if (property != null) return Unity.Friendly(property.PropertyType) + " " + m.Name;
            var type = m as Type;
            return type == null ? m.Name : "class " + type.FullName;
        }
    }
}
