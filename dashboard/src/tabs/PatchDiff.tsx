// Patch Diff & Codegen: compare two offset sets and export them for menus.
import { useMemo, useState } from "react";
import type { Target, TargetList } from "../protocol";
import { useEvent, useLoad, useStore } from "../lib/store";
import { diff, offsetsCs, offsetsHpp, rowsFromDoc, rowsFromLive, type Change, type Row } from "../lib/offsets";
import { Icon } from "../ui/Icon";
import { CopyButton, Empty, Seg, download } from "../ui/controls";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";
import { Versions } from "./Versions";

type Source = "file" | "live" | "upload";
type Doc = Record<string, unknown>;
const changeText: Record<Change, string> = { same: "Same", moved: "Moved", renamed: "Renamed", added: "Added", removed: "Removed", broken: "Broken" };
const changeTip: Record<Change, string> = {
  same: "No change.",
  moved: "Found at a new spot.",
  renamed: "The member was found under a new name.",
  added: "Only on the right side.",
  removed: "Only on the left side.",
  broken: "Could not be found on the right side.",
};

function SourcePick({ label, value, onChange, upload, onUpload }: { label: string; value: Source; onChange: (s: Source) => void; upload: { name: string } | null; onUpload: (name: string, doc: Doc) => void }) {
  const toast = useToast();
  const [over, setOver] = useState(false);
  const read = async (f: File | undefined) => {
    if (!f) return;
    try {
      const doc = JSON.parse(await f.text());
      if (!doc || typeof doc !== "object") throw new Error("not a JSON object");
      onUpload(f.name, doc);
      onChange("upload");
    } catch (e) {
      toast("error", `Could not read ${f.name}`, e instanceof Error ? e.message : String(e));
    }
  };
  return (
    <div className="card col" style={{ padding: 12, gap: 10, flex: 1, minWidth: 260 }}>
      <div className="section-title">{label}</div>
      <Seg
        label={label}
        value={value}
        onChange={onChange}
        options={[
          { value: "file", label: "Saved file", tip: "mod_offsets.json as it is on disk now" },
          { value: "live", label: "This session", tip: "What the DLL found this run, repairs included" },
          { value: "upload", label: upload ? "Uploaded" : "Upload", tip: "A JSON file from your computer, for example an old dump", disabled: !upload },
        ]}
      />
      <label
        className={`drop ${over ? "over" : ""}`}
        onDragOver={(e) => { e.preventDefault(); setOver(true); }}
        onDragLeave={() => setOver(false)}
        onDrop={(e) => { e.preventDefault(); setOver(false); read(e.dataTransfer.files[0]); }}
        style={{ cursor: "pointer" }}
      >
        <input type="file" accept=".json,application/json" className="sr-only" onChange={(e) => read(e.target.files?.[0])} />
        <Icon name="upload" size={15} /> {upload ? <span className="mono">{upload.name}</span> : "Drop a mod_offsets JSON here or click to pick one"}
      </label>
    </div>
  );
}

function Codegen({ targets, doc }: { targets: Target[]; doc: Doc | null }) {
  const { hello } = useStore();
  const [kind, setKind] = useState<"json" | "hpp" | "cs">("json");
  const game = hello?.game?.id ?? "game";
  const build = hello?.build ?? "";
  const text = useMemo(() => {
    if (kind === "hpp") return offsetsHpp(targets, game, build);
    if (kind === "cs") return offsetsCs(targets, game, build);
    return JSON.stringify(doc ?? {}, null, 2);
  }, [kind, targets, doc, game, build]);
  const file = kind === "hpp" ? "offsets.hpp" : kind === "cs" ? "Offsets.cs" : "mod_offsets.json";
  return (
    <div className="card">
      <div className="card-head wrap">
        <h2 className="grow">Codegen</h2>
        <Seg
          label="Output"
          value={kind}
          onChange={setKind}
          options={[
            { value: "json", label: "mod_offsets.json", tip: "The live document, repairs and pins included. Same as Save writes." },
            { value: "hpp", label: "offsets.hpp", tip: "C++ constants for native menus. RVAs are for this build only." },
            { value: "cs", label: "Offsets.cs", tip: "C# constants for Unity menus" },
          ]}
        />
        <CopyButton text={text} label={`Copy ${file}`} />
        <Tip content={`Download ${file}`}>
          <button className="btn sm" onClick={() => download(file, text, kind === "json" ? "application/json" : "text/plain")}><Icon name="download" size={13} /> Download</button>
        </Tip>
      </div>
      {kind !== "json" && (
        <p className="muted" style={{ margin: 0, padding: "10px 14px 0", fontSize: 12.5 }}>
          Constants do not heal. Prefer <span className="mono">loathe::targets::get("Name")</span> in code, and use these for quick tests or menus that can not link the SDK.
        </p>
      )}
      <pre className="code" style={{ margin: 12, maxHeight: 420 }}>{text}</pre>
    </div>
  );
}

type Mode = "versions" | "offsets";

export function PatchDiff() {
  const [mode, setMode] = useState<Mode>("versions");
  return (
    <div className="page">
      <div className="page-head">
        <div className="grow">
          <h1>Patch Diff &amp; Codegen</h1>
          <p>{mode === "versions" ? "See what a game update added, removed, moved or changed." : "See what a game update moved, renamed or broke, then export offsets for your menu."}</p>
        </div>
        <Seg<Mode> label="What to compare" value={mode} onChange={setMode} options={[{ value: "versions", label: "Game versions" }, { value: "offsets", label: "Offsets files" }]} />
      </div>
      {mode === "versions" ? <Versions /> : <OffsetFiles />}
    </div>
  );
}

function OffsetFiles() {
  const { t } = useStore();
  const [left, setLeft] = useState<Source>("file");
  const [right, setRight] = useState<Source>("live");
  const [file, setFile] = useState<{ exists: boolean; path: string; doc: Doc | null } | null>(null);
  const [live, setLive] = useState<Target[]>([]);
  const [liveDoc, setLiveDoc] = useState<Doc | null>(null);
  type Upload = { name: string; doc: Doc } | null;
  const [leftUp, setLeftUp] = useState<Upload>(null);
  const [rightUp, setRightUp] = useState<Upload>(null);
  const [onlyChanges, setOnlyChanges] = useState(true);

  const load = () => {
    t.request<{ exists: boolean; path: string; doc: Doc | null }>("offsets.file").then(setFile).catch(() => setFile({ exists: false, path: "", doc: null }));
    t.request<TargetList>("targets.list").then((r) => setLive(r.targets)).catch(() => {});
    t.request<Doc>("offsets.get").then(setLiveDoc).catch(() => {});
  };
  useLoad(load, [t]);
  useEvent("targets", load);

  const rows = (s: Source, upload: Upload): Map<string, Row> => (s === "file" ? rowsFromDoc(file?.doc) : s === "live" ? rowsFromLive(live) : rowsFromDoc(upload?.doc));
  const all = useMemo(() => diff(rows(left, leftUp), rows(right, rightUp)), [left, right, file, live, leftUp, rightUp]); // eslint-disable-line react-hooks/exhaustive-deps
  const shown = onlyChanges ? all.filter((r) => r.change !== "same") : all;
  const count = (c: Change) => all.filter((r) => r.change === c).length;

  return (
    <>
      <div className="row wrap" style={{ gap: 12, alignItems: "stretch", marginBottom: 14 }}>
        <SourcePick label="Before" value={left} onChange={setLeft} upload={leftUp} onUpload={(name, doc) => setLeftUp({ name, doc })} />
        <div style={{ alignSelf: "center" }} className="faint"><Icon name="chevron" size={22} /></div>
        <SourcePick label="After" value={right} onChange={setRight} upload={rightUp} onUpload={(name, doc) => setRightUp({ name, doc })} />
      </div>
      {file && !file.exists && (left === "file" || right === "file") && (
        <div className="banner" style={{ margin: "0 0 14px" }}><Icon name="info" size={15} />No mod_offsets.json on disk yet. The built-in defaults are in use. Press Save to write one.</div>
      )}
      <div className="card" style={{ marginBottom: 14 }}>
        <div className="card-head wrap">
          <h2 className="grow">Changes</h2>
          {(["moved", "renamed", "broken", "added", "removed"] as Change[]).map((c) => (
            <Tip key={c} content={changeTip[c]}><span className={`badge diff-${c === "renamed" ? "moved" : c}`} tabIndex={0}>{count(c)} {changeText[c].toLowerCase()}</span></Tip>
          ))}
          <Seg label="Rows" value={onlyChanges ? "changes" : "all"} onChange={(v) => setOnlyChanges(v === "changes")} options={[{ value: "changes", label: "Changes", tip: "Hide rows that are the same in both files" }, { value: "all", label: "All", tip: "Every row, unchanged ones too" }]} />
        </div>
        {shown.length === 0 ? (
          <Empty icon="check" title={all.length ? "No differences" : "Nothing to compare"}>{all.length ? "Both sides hold the same offsets." : "Pick two sources above."}</Empty>
        ) : (
          <div style={{ overflow: "auto", maxHeight: 460 }}>
            <table className="table">
              <thead><tr><th>Name</th><th>Section</th><th>Before</th><th>After</th><th>Change</th></tr></thead>
              <tbody>
                {shown.map((r) => (
                  <tr key={r.section + r.name}>
                    <td style={{ fontWeight: 600 }}>{r.name}</td>
                    <td className="muted">{r.section}</td>
                    <td className="num">{r.before ?? <span className="faint">-</span>}</td>
                    <td className="num">{r.after ?? <span className="faint">-</span>}</td>
                    <td className={`diff-${r.change === "renamed" ? "moved" : r.change}`} style={{ fontWeight: 600 }}>{changeText[r.change]}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </div>
      <Codegen targets={live} doc={liveDoc} />
    </>
  );
}
