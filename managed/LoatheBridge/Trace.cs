// Call tracing: finds the native code behind C# methods, so Seer can watch it.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace Loathe.Bridge
{
    public static class Trace
    {
        public static object Targets(Dictionary<string, object> a)
        {
            var rows = new List<object>();
            int limit = (int)J.Num(a, "limit", 200);
            object list;
            if (a.TryGetValue("functions", out list) && list is List<object>)
            {
                foreach (Dictionary<string, object> f in (List<object>)list)
                {
                    var type = TypeOf(J.Str(f, "id"));
                    string name = J.Str(f, "member");
                    var found = type == null ? null : Code.Member(type, name, Bindings.Signature(f));
                    if (found == null) continue;
                    var property = found as PropertyInfo;
                    var methods = property != null ? property.GetAccessors(true) : found is MethodBase
                        ? found.DeclaringType.GetMethods(Unity.All | BindingFlags.DeclaredOnly).Where(m => m.Name == name).Cast<MethodBase>().ToArray()
                        : new MethodBase[0];
                    foreach (var m in methods) Add(rows, type, m, limit);
                }
            }
            else
            {
                var type = TypeOf(J.Str(a, "id"));
                if (type == null) throw new ArgumentException("The game has not loaded that class right now.");
                foreach (var m in type.GetMethods(Unity.All | BindingFlags.DeclaredOnly)) Add(rows, type, m, limit);
            }
            return rows;
        }

        static Type TypeOf(string id)
        {
            if (id.StartsWith("t:")) return Unity.ByName(id.Substring(2));
            return id.Length > 0 ? Explorer.Resolve(id).GetType() : null;
        }

        static void Add(List<object> rows, Type type, MethodBase m, int limit)
        {
            if (rows.Count >= limit) return;
            var parameters = m.GetParameters();
            var id = "t:" + type.AssemblyQualifiedName;
            var row = J.Obj("key", m.DeclaringType.FullName + "/" + m, "title", type.Name + "." + m.Name, "id", id,
                            "type", type.FullName, "member", m.Name, "self", !m.IsStatic);
#if SEER_DOTNET
            row["moves"] = true;  // .NET compiles a busy method again, somewhere else
#else
            row["stack"] = true;  // 32-bit Mono passes everything on the stack
#endif
            var why = Why(m);
            if (why == null)
            {
                try
                {
                    RuntimeHelpers.PrepareMethod(m.MethodHandle);
                    row["address"] = "0x" + m.MethodHandle.GetFunctionPointer().ToInt64().ToString("X");
                }
                catch (Exception) { why = "The game could not prepare its code."; }
            }
            if (why != null) row["why"] = why;
            // A struct result comes back through a hidden argument, which would shift all the others.
            var info = m as MethodInfo;
            if (info == null || Kind(info.ReturnType) != "value") row["params"] = parameters.Select(p => (object)Kind(p.ParameterType)).ToList();
            rows.Add(row);
        }

        static string Why(MethodBase m)
        {
            if (m.IsAbstract) return "It is abstract, so it has no code.";
            if (m.ContainsGenericParameters || m.IsGenericMethod || m.DeclaringType.IsGenericType)
                return "It is generic, so one piece of code may serve many functions.";
            if (m.DeclaringType.Assembly == typeof(object).Assembly || m.DeclaringType.FullName == "UnityEngine.Object")
                return "It belongs to the game's core library, which Seer itself uses.";
            if ((m.Attributes & MethodAttributes.PinvokeImpl) != 0 || (m.GetMethodImplementationFlags() & MethodImplAttributes.InternalCall) != 0)
                return "It has no code of its own.";
            return null;
        }

        static string Kind(Type t)
        {
            if (t.IsByRef || t.IsPointer) return "object";
            if (t.IsEnum) return "int";
            if (t == typeof(bool)) return "bool";
            if (t == typeof(int) || t == typeof(short) || t == typeof(sbyte) || t == typeof(byte) || t == typeof(ushort) || t == typeof(char)) return "int";
            if (t == typeof(uint)) return "uint";
            if (t == typeof(long) || t == typeof(ulong)) return "long";
            if (t == typeof(float)) return "float";
            if (t == typeof(double)) return "double";
            return t.IsValueType && t != typeof(void) ? "value" : "object";
        }
    }
}
