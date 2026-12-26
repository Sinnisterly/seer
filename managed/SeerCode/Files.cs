// Where assemblies come from: the game's own folders, or the game's single-file exe.
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection.PortableExecutable;
using System.Text;
using System.Threading.Tasks;
using ICSharpCode.Decompiler.Metadata;

namespace Loathe.Code
{
    sealed class Files : IAssemblyResolver
    {
        const long MaxAssembly = 128 << 20;

        // The signature the .NET app host keeps next to the bundle header's offset.
        static readonly byte[] BundleMark = {
            0x8b, 0x12, 0x02, 0xb9, 0x6a, 0x61, 0x20, 0x38, 0x72, 0x7b, 0x93, 0x02, 0x14, 0xd7, 0xa0, 0x32,
            0x13, 0xf5, 0xb9, 0xe6, 0xef, 0xae, 0x33, 0x18, 0xee, 0x3b, 0x2d, 0xce, 0x24, 0xb3, 0x6a, 0xae };

        struct Entry { public long Offset, Size, Packed; }

        readonly string root;
        readonly List<string> dirs = new List<string>();
        readonly string bundle;
        readonly Dictionary<string, Entry> entries = new Dictionary<string, Entry>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<string, PEFile> loaded = new Dictionary<string, PEFile>(StringComparer.OrdinalIgnoreCase);

        public Files(string gameFolder, IEnumerable<string> folders, string exe)
        {
            root = Path.GetFullPath(gameFolder).TrimEnd('\\') + "\\";
            foreach (var d in folders)
                if (Inside(d + "\\")) dirs.Add(Path.GetFullPath(d));
            if (exe.Length > 0 && Inside(exe) && File.Exists(exe)) ReadBundle(bundle = exe);
        }

        public bool Inside(string path)
        {
            return path.Length > 1 && Path.GetFullPath(path).StartsWith(root, StringComparison.OrdinalIgnoreCase);
        }

        // By file path when the game has one, else by name from the folders or the bundle.
        public PEFile Open(string file, string name)
        {
            if (file.Length > 0 && File.Exists(file))
            {
                if (!Inside(file)) throw new InvalidOperationException("This code is not part of the game (it belongs to .NET or another program).");
                return Load(Path.GetFullPath(file));
            }
            var found = Find(name);
            if (found == null) throw new InvalidOperationException("The C# reader found no file for " + name + ". It may have been loaded from memory.");
            return found;
        }

        PEFile Find(string name)
        {
            if (string.IsNullOrEmpty(name) || name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0) return null;
            foreach (var d in dirs)
            {
                var path = Path.Combine(d, name + ".dll");
                if (File.Exists(path)) return Load(path);
            }
            PEFile file;
            if (loaded.TryGetValue("bundle:" + name, out file)) return file;
            Entry e;
            if (!entries.TryGetValue(name + ".dll", out e)) return null;
            var stream = new MemoryStream(Extract(e), false);
            return loaded["bundle:" + name] = new PEFile(name + ".dll", stream, PEStreamOptions.PrefetchEntireImage);
        }

        PEFile Load(string path)
        {
            PEFile file;
            if (loaded.TryGetValue(path, out file)) return file;
            if (new FileInfo(path).Length > MaxAssembly) throw new InvalidOperationException("That file is too big to read.");
            // Read whole, so the game's files are never held open.
            var stream = new MemoryStream(File.ReadAllBytes(path), false);
            return loaded[path] = new PEFile(path, stream, PEStreamOptions.PrefetchEntireImage);
        }

        void ReadBundle(string exe)
        {
            try
            {
                using (var f = new FileStream(exe, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                {
                    // The app host is small; the mark is in its data, well inside the first megabytes.
                    var head = new byte[(int)Math.Min(f.Length, 4 << 20)];
                    int got = 0, n;
                    while (got < head.Length && (n = f.Read(head, got, head.Length - got)) > 0) got += n;
                    int at = -1;
                    for (int i = 8; i + BundleMark.Length <= got && at < 0; i++)
                    {
                        int k = 0;
                        while (k < BundleMark.Length && head[i + k] == BundleMark[k]) k++;
                        if (k == BundleMark.Length) at = i;
                    }
                    if (at < 0) return;
                    long header = BitConverter.ToInt64(head, at - 8);
                    if (header <= 0 || header >= f.Length) return;  // an app host with nothing bundled
                    f.Position = header;
                    var r = new BinaryReader(f, Encoding.UTF8);
                    uint major = r.ReadUInt32();
                    r.ReadUInt32();
                    int count = r.ReadInt32();
                    if (major < 1 || major > 6 || count < 0 || count > 20000) return;
                    r.ReadString();  // bundle id
                    if (major >= 2) r.ReadBytes(40);  // deps.json, runtimeconfig.json, flags
                    for (int i = 0; i < count; i++)
                    {
                        var e = new Entry { Offset = r.ReadInt64(), Size = r.ReadInt64(), Packed = major >= 6 ? r.ReadInt64() : 0 };
                        r.ReadByte();  // kind
                        var path = r.ReadString();
                        long stored = e.Packed > 0 ? e.Packed : e.Size;
                        if (e.Offset > 0 && e.Size > 0 && e.Size <= MaxAssembly && stored <= f.Length - e.Offset)
                            entries[path] = e;
                    }
                }
            }
            catch (IOException) { entries.Clear(); }  // a damaged bundle: the folders still work
        }

        byte[] Extract(Entry e)
        {
            using (var f = new FileStream(bundle, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            {
                f.Position = e.Offset;
                Stream from = e.Packed > 0 ? (Stream)new DeflateStream(f, CompressionMode.Decompress) : f;
                var bytes = new byte[e.Size];
                int got = 0, n;
                while (got < bytes.Length && (n = from.Read(bytes, got, bytes.Length - got)) > 0) got += n;
                if (got != bytes.Length) throw new InvalidDataException("The game's bundle is damaged.");
                return bytes;
            }
        }

        public MetadataFile Resolve(IAssemblyReference reference)
        {
            try { return Find(reference.Name); }
            catch (Exception) { return null; }  // a missing reference only makes the code less exact
        }

        public MetadataFile ResolveModule(MetadataFile main, string module) { return null; }
        public Task<MetadataFile> ResolveAsync(IAssemblyReference reference) { return Task.FromResult(Resolve(reference)); }
        public Task<MetadataFile> ResolveModuleAsync(MetadataFile main, string module) { return Task.FromResult<MetadataFile>(null); }
    }
}
