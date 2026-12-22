// Dumper: writes everything the game knows about itself into the dump folder
// next to the DLL, for reading in a text editor, dnSpy, IDA or Ghidra.
import { useEffect, useState } from "react";
import type { DumpStatus, GameInfo } from "../protocol";
import { useEvent, useStore } from "../lib/store";
import { Icon } from "../ui/Icon";
import { CopyButton } from "../ui/controls";
import { Term } from "../ui/Term";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

type Part = "engine" | "metadata" | "native";

function partsFor(engine: string): { id: Part; title: string; text: string }[] {
  const out: { id: Part; title: string; text: string }[] = [];
  if (engine.startsWith("unity-mono")) out.push({ id: "engine", title: "Game code (Mono)", text: "Every class, field and method as dump.cs, plus a list of loaded assemblies. Open the game's Managed folder in dnSpy or ILSpy for the full code." });
  else if (engine.startsWith("unity-il2cpp")) out.push({ id: "engine", title: "Game code (IL2CPP)", text: "dump.cs with field offsets and methods.csv with the address of every method." });
  else if (engine.startsWith("ue")) out.push({ id: "engine", title: "Unreal SDK", text: "objects.txt, enums.txt and one header per package with class sizes and field offsets." });
  else if (engine.startsWith("godot")) out.push({ id: "engine", title: "Godot classes", text: "C# games: every class, field and method of the game's code as dump.cs. GDScript games: the scripts in use, the scene tree and every class the engine knows." });
  else if (engine === "dotnet") out.push({ id: "engine", title: "Game code (.NET)", text: "Every class, field and method as dump.cs, plus a list of loaded assemblies. The game's DLLs open in dnSpy or ILSpy for the full code." });
  if (engine.startsWith("unity-il2cpp")) out.push({ id: "metadata", title: "global-metadata.dat", text: "Checks the metadata version, section layout and file bounds. See metadata.txt for the detected format." });
  out.push({ id: "native", title: "Native scan", text: "Modules, exports, C++ classes found by RTTI, strings, and an offsets file with anchors you can copy into mod_offsets.json. Works for any game." });
  return out;
}

export function Dumper() {
  const { t } = useStore();
  const toast = useToast();
  const [info, setInfo] = useState<GameInfo | null>(null);
  const [st, setSt] = useState<DumpStatus | null>(null);
  const [picked, setPicked] = useState<Set<Part>>(new Set(["engine", "metadata", "native"]));

  useEffect(() => {
    t.request<GameInfo>("game.info").then(setInfo).catch(() => {});
    t.request<DumpStatus>("dump.status").then(setSt).catch(() => {});
  }, [t]);
  useEvent<Partial<DumpStatus>>("dump", (d) => setSt((s) => ({ ...(s ?? { busy: false, folder: "" }), ...d })));

  const parts = partsFor(info?.engine ?? "native");
  const chosen = parts.filter((p) => picked.has(p.id)).map((p) => p.id);
  const busy = !!st?.busy;

  const run = async () => {
    try {
      setSt(await t.request<DumpStatus>("dump.run", { parts: chosen }));
    } catch (e) {
      toast("error", "Could not start the dump", errText(e));
    }
  };
  const open = async () => {
    try {
      await t.request("dump.open");
    } catch (e) {
      toast("error", "Could not open the folder", errText(e));
    }
  };

  return (
    <div className="page">
      <div className="page-head">
        <div className="grow">
          <h1>Dumper</h1>
          <p>Saves what the game knows about itself into text files, so you can search them or open them in other tools. Nothing in the game changes.</p>
        </div>
        <Tip content="Show the files in Windows Explorer"><button className="btn" onClick={open}><Icon name="download" size={14} /> Open the dump folder</button></Tip>
      </div>

      <section className="card">
        <div className="card-head"><h3 className="grow">What to save</h3>{info && <span className="faint">{info.engineName}{info.engineVersion ? ` ${info.engineVersion}` : ""}</span>}</div>
        <div className="card-body">
          <div className="dump-parts">
            {parts.map((p) => (
              <label key={p.id} className={`dump-part${picked.has(p.id) ? " on" : ""}`}>
                <input type="checkbox" checked={picked.has(p.id)} disabled={busy}
                  onChange={(e) => setPicked((s) => { const n = new Set(s); if (e.target.checked) n.add(p.id); else n.delete(p.id); return n; })} />
                <span>
                  <strong>{p.title}</strong>
                  <small>{p.text}</small>
                </span>
              </label>
            ))}
          </div>
          <div className="row" style={{ marginTop: 12 }}>
            <Tip content="Write the checked parts to the dump folder. The game keeps running.">
              <button className="btn primary" disabled={busy || chosen.length === 0} onClick={run}>
                <Icon name="play" size={14} /> {busy ? "Dumping..." : "Dump now"}
              </button>
            </Tip>
            <span className="faint">Large games can take a minute. You can keep playing.</span>
          </div>
          {busy && (
            <div style={{ marginTop: 12 }}>
              <progress className="progress" aria-label="Dump progress" />
              <p role="status" className="scan-msg">{st?.step || "Working"}...</p>
            </div>
          )}
        </div>
      </section>

      {st && !busy && (st.files?.length ?? 0) > 0 && (
        <section className="card" style={{ marginTop: 14 }}>
          <div className="card-head">
            <h3 className="grow">Last dump{st.when ? `, ${st.when.replace("T", " ")}` : ""}</h3>
            <CopyButton text={st.folder} label="Copy path" />
          </div>
          <div className="card-body">
            <p className="mono faint" style={{ marginTop: 0 }}>{st.folder}</p>
            {(st.errors?.length ?? 0) > 0 && (
              <div className="banner warn" role="alert" style={{ marginBottom: 10 }}>
                <Icon name="alert" size={16} />
                <div>{st.errors!.map((e) => <div key={e}>{e}</div>)}</div>
              </div>
            )}
            {(st.notes?.length ?? 0) > 0 && <ul className="dump-notes">{st.notes!.map((n) => <li key={n}>{n}</li>)}</ul>}
            <div className="dump-folders">
              {groupFiles(st.files!).map(([dir, names]) => (
                <div key={dir} className="dump-folder">
                  <h4><Icon name="folder" size={13} /> {dir || "dump"}</h4>
                  <ul className="dump-files">
                    {names.map((n) => <li key={n} className="mono"><Icon name="code" size={13} /> <span>{n}</span></li>)}
                  </ul>
                </div>
              ))}
            </div>
          </div>
        </section>
      )}

      <section className="card" style={{ marginTop: 14 }}>
        <div className="card-head"><h3>What next</h3></div>
        <div className="card-body steps-plain">
          <p>Search <span className="mono">dump.cs</span> or the SDK headers for a word like <em>health</em> or <em>gold</em>. The <Term k="offset">offset</Term> next to a field is where it lives inside its object.</p>
          <p>In <span className="mono">native/offsets_scaffold.json</span>, each function has an <Term k="anchor">anchor</Term> that finds it again after a game update. Copy the ones you want into <span className="mono">mod_offsets.json</span>.</p>
          <p>The README in the folder explains every file.</p>
        </div>
      </section>
    </div>
  );
}

// Splits "mono/dump.cs" style paths into folders so long names do not run into each other.
function groupFiles(files: string[]): [string, string[]][] {
  const out = new Map<string, string[]>();
  for (const f of files) {
    const i = f.lastIndexOf("/");
    const dir = i < 0 ? "" : f.slice(0, i);
    const list = out.get(dir) ?? [];
    list.push(i < 0 ? f : f.slice(i + 1));
    out.set(dir, list);
  }
  return [...out.entries()].sort((a, b) => a[0].localeCompare(b[0]));
}
