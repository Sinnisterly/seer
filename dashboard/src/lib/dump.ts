// What the Dumper page offers for each engine, and what each dumped file is for.

export interface DumpChoice { id: string; title: string; text: string; formats: string[]; on: boolean }

// formats are the names the runtime knows (writers.hpp).
export function choicesFor(engine: string): DumpChoice[] {
  const ue = engine.startsWith("ue");
  const il2cpp = engine.startsWith("unity-il2cpp");
  const native = !ue && !engine.startsWith("unity") && !engine.startsWith("godot") && engine !== "dotnet";
  const out: DumpChoice[] = [];
  const add = (id: string, title: string, text: string, formats: string[], on = true) => out.push({ id, title, text, formats, on });
  if (ue) add("cpp", "Write C++: SDK, functions and offsets", "Headers for your own mod, with the game's functions, their addresses and the global offsets.", ["sdk", "offsets"]);
  if (!native) {
    add("code", "Read the game's code",
      ue ? "A list of every object and type in the game, easy to search."
        : engine.startsWith("godot") ? "The game's classes and scripts as text."
        : "Every class, field and method as dump.cs, easy to search.", ["code"]);
  }
  if (ue) add("ida", "Open it in IDA or Ghidra", "Scripts that put the game's function names into your disassembler.", ["ida"]);
  if (il2cpp) add("ida", "Open it in IDA or Ghidra", "Names, types and strings for your disassembler, plus the checked global-metadata.dat.", ["ida", "metadata"]);
  if (ue) add("usmap", "View Unreal assets (.usmap)", "A mappings file that lets FModel or UAssetGUI read the game's assets.", ["usmap"], false);
  add("native", "Find things in any program", "Loaded modules, exports, C++ classes, strings and a starter file of offsets.", ["native"], native);
  return out;
}

const hints: [RegExp, string][] = [
  [/(^|\/)README\.txt$/, "Any text editor. Start here: it explains the folder."],
  [/(^|\/)game\.json$/, "Any text editor: what Seer found out about the game."],
  [/dump\.cs$/, "Any code or text editor. Search it for a class or a field."],
  [/methods\.csv$/, "A spreadsheet: every method and its address."],
  [/functions\.csv$/, "A spreadsheet: every function and its address."],
  [/assemblies\.txt$/, "Any text editor: where each loaded DLL came from."],
  [/changes\.txt$/, "Any text editor: what changed since the last game version."],
  [/types\.jsonl$/, "Your own scripts: one type on each line."],
  [/objects\.txt$/, "Any text editor: every object by name."],
  [/offsets\.hpp$/, "Include it in your C++ project."],
  [/offsets\.json$/, "Your own tools or any text editor: the addresses a mod needs."],
  [/(^|\/)sdk$/, "Visual Studio: include these headers in your mod."],
  [/il2cpp\.h$/, "IDA or Ghidra: load it as a C header."],
  [/script\.json$/, "IDA or Ghidra: a script reads it to name the functions."],
  [/stringliteral\.json$/, "Any text editor: the text built into the game."],
  [/names\.idc$/, "IDA, the free one too: open it with File, Script file to name the functions."],
  [/names\.py$/, "Ghidra: run it in the Script Manager to name the functions."],
  [/example\.cpp$/, "Visual Studio: find the player, read a value and call a function. Start here."],
  [/facts\.json$/, "Any text editor: what Seer found in the engine, and what it could not find."],
  [/\.usmap$/, "FModel or UAssetGUI: load it to read the game's assets."],
  [/global-metadata[^/]*\.dat$/, "Il2CppDumper or Cpp2IL reads it."],
  [/metadata\.txt$/, "Any text editor: what kind of metadata file the game has."],
  [/offsets_scaffold\.json$/, "Any text editor: copy the entries you want into mod_offsets.json."],
  [/(^|\/)exports$/, "Any text editor: the functions each module shares."],
  [/\.(hpp|h)$/, "A code editor or a C++ project."],
  [/\.txt$/, "Any text editor."],
];

export const fileHint = (path: string): string => hints.find(([match]) => match.test(path))?.[1] ?? "";

export interface DumpFile { name: string; hint: string }

// Splits "mono/dump.cs" style paths into folders. An SDK or an exports folder is one line, not hundreds.
export function groupFiles(files: string[]): [string, DumpFile[]][] {
  const out = new Map<string, DumpFile[]>();
  const folded = new Map<string, number>();
  const put = (dir: string, name: string, hint: string) => out.set(dir, [...(out.get(dir) ?? []), { name, hint }]);
  for (const f of files) {
    const many = /^(.*?(?:^|\/)(?:sdk|exports))\//.exec(f);
    if (many) { folded.set(many[1], (folded.get(many[1]) ?? 0) + 1); continue; }
    const i = f.lastIndexOf("/");
    put(i < 0 ? "" : f.slice(0, i), f.slice(i + 1), fileHint(f));
  }
  for (const [path, n] of folded) {
    const i = path.lastIndexOf("/");
    put(i < 0 ? "" : path.slice(0, i), `${path.slice(i + 1)}/ (${n} ${n === 1 ? "file" : "files"})`, fileHint(path));
  }
  return [...out.entries()].sort((a, b) => a[0].localeCompare(b[0]));
}
