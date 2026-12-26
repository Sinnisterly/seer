// One request: decompile one type or member, with links taken from the decompiler's own writer.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection.Metadata;
using System.Reflection.Metadata.Ecma335;
using System.Text;
using System.Threading;
using ICSharpCode.Decompiler;
using ICSharpCode.Decompiler.CSharp;
using ICSharpCode.Decompiler.CSharp.OutputVisitor;
using ICSharpCode.Decompiler.Disassembler;
using ICSharpCode.Decompiler.Metadata;
using ICSharpCode.Decompiler.TypeSystem;
using Loathe.Bridge;

namespace Loathe.Code
{
    static class Reader
    {
        public static Dictionary<string, object> Read(Dictionary<string, object> a)
        {
            var dirs = (a.ContainsKey("dirs") ? a["dirs"] as List<object> : null) ?? new List<object>();
            var files = new Files(J.Str(a, "root"), dirs.OfType<string>(), J.Str(a, "bundle"));
            var module = files.Open(J.Str(a, "file"), J.Str(a, "assembly"));

            long token = J.Num(a, "token");
            var table = (TableIndex)(token >> 24);
            int row = (int)(token & 0xffffff);
            if (token < 0 || token > uint.MaxValue || (table != TableIndex.TypeDef && table != TableIndex.MethodDef &&
                table != TableIndex.Field && table != TableIndex.Property && table != TableIndex.Event) ||
                row < 1 || row > module.Metadata.GetTableRowCount(table))
                throw new ArgumentException("The C# reader could not find that in the game's file.");
            var handle = MetadataTokens.EntityHandle((int)token);

            var note = "";
            var mvid = J.Str(a, "mvid");
            if (mvid.Length > 0 && mvid != module.Metadata.GetGuid(module.Metadata.GetModuleDefinition().Mvid).ToString())
                note = "The file on disk is not the one the game loaded, so this may differ.";

            using (var stop = new CancellationTokenSource(TimeSpan.FromSeconds(18)))
            {
                var settings = new DecompilerSettings { ThrowOnAssemblyResolveErrors = false };
                var decompiler = new CSharpDecompiler(module, files, settings) { CancellationToken = stop.Token };
                var output = new Listing(decompiler.TypeSystem, module);
                try
                {
                    if (J.Str(a, "view") == "il") Il(output, module, handle, stop.Token);
                    else
                    {
                        var tree = decompiler.Decompile(handle);
                        tree.AcceptVisitor(new InsertParenthesesVisitor { InsertParenthesesForReadability = true });
                        var writer = new TextTokenWriter(output, settings, decompiler.TypeSystem);
                        tree.AcceptVisitor(new CSharpOutputVisitor(writer, settings.CSharpFormattingOptions));
                    }
                }
                catch (Listing.Full) { }
                return J.Obj("text", output.Text.ToString(), "links", output.Links, "note", note, "truncated", output.Truncated);
            }
        }

        static void Il(Listing output, PEFile module, EntityHandle handle, CancellationToken stop)
        {
            var il = new ReflectionDisassembler(output, stop);
            switch (handle.Kind)
            {
                case HandleKind.TypeDefinition: il.DisassembleType(module, (TypeDefinitionHandle)handle); break;
                case HandleKind.MethodDefinition: il.DisassembleMethod(module, (MethodDefinitionHandle)handle); break;
                case HandleKind.FieldDefinition: il.DisassembleField(module, (FieldDefinitionHandle)handle); break;
                case HandleKind.PropertyDefinition: il.DisassembleProperty(module, (PropertyDefinitionHandle)handle); break;
                default: il.DisassembleEvent(module, (EventDefinitionHandle)handle); break;
            }
        }
    }

    // Collects the text and, for each name the decompiler knows, where it is and what it means.
    sealed class Listing : ITextOutput
    {
        public sealed class Full : Exception { }

        const int MaxText = 400 * 1024, MaxLinks = 5000;

        public readonly StringBuilder Text = new StringBuilder();
        public readonly List<object> Links = new List<object>();
        public bool Truncated;

        readonly IDecompilerTypeSystem types;
        readonly MetadataFile main;
        int indent;
        bool start = true;

        public Listing(IDecompilerTypeSystem types, MetadataFile main)
        {
            this.types = types;
            this.main = main;
        }

        public string IndentationString { get; set; } = "    ";

        public void Indent() { indent++; }
        public void Unindent() { indent--; }
        public void Write(char ch) { Write(ch.ToString()); }

        public void Write(string text)
        {
            Begin();
            Add(text);
        }

        public void WriteLine()
        {
            Add("\n");
            start = true;
        }

        void Begin()
        {
            if (!start) return;
            start = false;
            for (int i = 0; i < indent; i++) Add(IndentationString);
        }

        void Add(string text)
        {
            if (Text.Length + text.Length > MaxText)
            {
                Truncated = true;
                throw new Full();
            }
            Text.Append(text);
        }

        void Link(string text, IType type, string member)
        {
            Begin();
            int at = Text.Length;
            Add(text);
            var def = type == null ? null : type.GetDefinition();
            if (def == null || def.ParentModule == null || Links.Count >= MaxLinks) return;
            var to = J.Obj("type", J.Obj("name", def.Name, "ns", def.Namespace ?? "",
                "full", def.ReflectionName, "module", def.ParentModule.AssemblyName));
            if (member != null) to["member"] = member;
            Links.Add(J.Obj("start", at, "end", Text.Length, "to", to));
        }

        public void WriteReference(IType type, string text, bool isDefinition = false) { Link(text, type, null); }

        public void WriteReference(IMember member, string text, bool isDefinition = false)
        {
            // A constructor is written with the type's name, so it links to the type.
            var m = member as IMethod;
            Link(text, member.DeclaringType, m != null && (m.IsConstructor || m.IsDestructor) ? null : member.Name);
        }

        public void WriteReference(MetadataFile metadata, System.Reflection.Metadata.Handle handle, string text,
            string protocol = "decompile", bool isDefinition = false)
        {
            IEntity entity = null;
            if (metadata == main && !handle.IsNil)
                try { entity = ((MetadataModule)types.MainModule).ResolveEntity((EntityHandle)handle); }
                catch (Exception e) when (e is BadImageFormatException || e is InvalidCastException || e is ArgumentException) { }
            var member = entity as IMember;
            if (member != null) WriteReference(member, text, isDefinition);
            else Link(text, entity as IType, null);
        }

        public void WriteReference(OpCodeInfo opCode, bool omitSuffix = false)
        {
            // "ldloc.0" arrives as "ldloc." here; the number is written separately.
            Write(omitSuffix ? opCode.Name.Substring(0, opCode.Name.LastIndexOf('.') + 1) : opCode.Name);
        }
        public void WriteLocalReference(string text, object reference, bool isDefinition = false) { Write(text); }
        public void MarkFoldStart(string collapsedText = "...", bool defaultCollapsed = false, bool isDefinition = false) { }
        public void MarkFoldEnd() { }
    }
}
