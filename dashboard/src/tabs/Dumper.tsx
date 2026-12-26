// Dumper: writes everything the game knows about itself into the dump folder
// next to the DLL, for reading in a text editor, dnSpy, IDA or Ghidra.
import { useState } from "react";
import type { DumpChange, DumpChanges, DumpStatus, GameInfo } from "../protocol";
import { choicesFor, groupFiles, type DumpChoice } from "../lib/dump";
import { useEvent, useLoad, useStore } from "../lib/store";
import { Icon } from "../ui/Icon";
import { CopyButton } from "../ui/controls";
import { Term } from "../ui/Term";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

// The changes to what the user's features and bindings use, then the rest.
export function Changes({ results }: { results: DumpChanges[] }) {
  const line = (c: DumpChange) => {
    const name = c.member ? `${c.type}.${c.member}` : c.type;
    return c.from && c.to ? `${name} ${c.what} from ${c.from} to ${c.to}` : `${name} ${c.what}`;
  };
  return (
    <>
      {results.filter((r) => r.state !== "unavailable" || results.length === 1).map((r) => {
        const yours = (r.items ?? []).filter((c) => c.yours);
        const others = (r.items ?? []).filter((c) => !c.yours);
        return (
          <section className="card" key={r.folder} style={{ marginTop: 14 }} aria-label={`What changed: ${r.engine}`}>
            <div className="card-head">
              <h3 className="grow">{r.since ? `What changed since version ${r.since}` : "What changed"}</h3>
              <span className="faint">{r.engine}</span>
            </div>
            <div className="card-body col dump-changes">
              {r.note && <div className={r.state === "damaged" ? undefined : "muted"}>{r.note}</div>}
              {r.counts && <div>{r.counts.added} added, {r.counts.removed} removed, {r.counts.moved} moved, {r.counts.changed} changed.</div>}
              {yours.length > 0 && (
                <>
                  <h4>Your features and bindings</h4>
                  <ul>{yours.map((c, i) => <li key={i}><strong>{c.yours}</strong>: <span className="mono">{line(c)}</span></li>)}</ul>
                </>
              )}
              {r.state === "changed" && yours.length === 0 && <div className="muted">Nothing your features or bindings use changed.</div>}
              {others.length > 0 && (
                <details>
                  <summary>{yours.length > 0 ? "Everything else" : "Show the changes"} ({others.length})</summary>
                  <ul>{others.map((c, i) => <li key={i} className="mono">{line(c)}</li>)}</ul>
                </details>
              )}
              {(r.state === "changed" || r.state === "same") && <a href="#diff">See every change</a>}
              {(r.total ?? 0) > yours.length + others.length && <div className="faint">The full list is in <span className="mono">{r.folder}/changes.txt</span>.</div>}
            </div>
          </section>
        );
      })}
    </>
  );
}

export function FileList({ files }: { files: string[] }) {
  return (
    <div className="dump-folders">
      {groupFiles(files).map(([dir, list]) => (
        <div key={dir} className="dump-folder">
          <h4><Icon name="folder" size={13} /> {dir || "dump"}</h4>
          <ul className="dump-files">
            {list.map((f) => (
              <li key={f.name}>
                <Icon name="code" size={13} />
                <span><span className="mono">{f.name}</span>{f.hint && <small>{f.hint}</small>}</span>
              </li>
            ))}
          </ul>
        </div>
      ))}
    </div>
  );
}

export function Dumper() {
  const { t } = useStore();
  const toast = useToast();
  const [info, setInfo] = useState<GameInfo | null>(null);
  const [st, setSt] = useState<DumpStatus | null>(null);
  const [picked, setPicked] = useState<Record<string, boolean>>({});

  useLoad(() => {
    t.request<GameInfo>("game.info").then(setInfo).catch(() => {});
    t.request<DumpStatus>("dump.status").then(setSt).catch(() => {});
  }, [t]);
  useEvent<Partial<DumpStatus>>("dump", (d) => setSt((s) => ({ ...(s ?? { busy: false, folder: "" }), ...d })));

  const choices = info ? choicesFor(info.engine) : [];
  const isOn = (c: DumpChoice) => picked[c.id] ?? c.on;
  const formats = choices.filter(isOn).flatMap((c) => c.formats);
  const busy = !!st?.busy;
  const searchIn = formats.includes("sdk") ? "the SDK headers" : <span className="mono">{info?.engine.startsWith("unity") || info?.engine.startsWith("dotnet") ? "dump.cs" : "types.jsonl"}</span>;

  const run = async () => {
    try {
      setSt(await t.request<DumpStatus>("dump.run", { formats }));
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
        <div className="card-head"><h3 className="grow">What do you want to do?</h3>{info && <span className="faint">{info.engineName}{info.engineVersion ? ` ${info.engineVersion}` : ""}</span>}</div>
        <div className="card-body">
          <div className="dump-parts">
            {choices.map((c) => (
              <label key={c.id} className={`dump-part${isOn(c) ? " on" : ""}`}>
                <input type="checkbox" checked={isOn(c)} disabled={busy}
                  onChange={(e) => setPicked((p) => ({ ...p, [c.id]: e.target.checked }))} />
                <span>
                  <strong>{c.title}</strong>
                  <small>{c.text}</small>
                </span>
              </label>
            ))}
          </div>
          <div className="row" style={{ marginTop: 12 }}>
            <Tip content="Write the files for what you checked to the dump folder. The game keeps running.">
              <button className="btn primary" disabled={busy || formats.length === 0} onClick={run}>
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

      {st && !busy && <Changes results={st.changes ?? []} />}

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
            <FileList files={st.files!} />
          </div>
        </section>
      )}

      <section className="card" style={{ marginTop: 14 }}>
        <div className="card-head"><h3>What next</h3></div>
        <div className="card-body steps-plain">
          <p>Search {searchIn} for a word like <em>health</em> or <em>gold</em>. The <Term k="offset">offset</Term> next to a field is where it lives inside its object.</p>
          {formats.includes("sdk") && <p>For a C++ mod, start with <span className="mono">unreal/example.cpp</span>. It finds the player, reads a value and calls a function.</p>}
          {formats.includes("native") && <p>In <span className="mono">native/offsets_scaffold.json</span>, each function has an <Term k="anchor">anchor</Term> that finds it again after a game update. Copy the ones you want into <span className="mono">mod_offsets.json</span>.</p>}
          <p>The README in the folder explains every file.</p>
        </div>
      </section>
    </div>
  );
}
