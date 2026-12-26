// Find a value: the classic memory scan, explained step by step. Works in every
// game, even ones with no names to go on.
import { useCallback, useEffect, useState, type ReactNode } from "react";
import type { EngineId, FieldStatus, Json, ScanMode, ScanResults, ScanRow, ScanStatus, ScanType } from "../protocol";
import { useEvent, useLoad, useStore } from "../lib/store";
import type { Picked } from "../lib/refs";
import { parseValue } from "../lib/num";
import { Icon } from "../ui/Icon";
import { CopyButton, Empty, IconBtn } from "../ui/controls";
import { Term } from "../ui/Term";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";
import { FeatureDialog } from "./dialogs";
import { FieldSearch, type FieldLimit } from "./Fields";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

const typeOptions: { value: ScanType; label: string; tip: string }[] = [
  { value: "int32", label: "Whole number", tip: "Gold, ammo, item counts. Try this first." },
  { value: "float", label: "Decimal number", tip: "Health, stamina, speed, timers. A bar on screen is usually this." },
  { value: "double", label: "Big decimal", tip: "Some games keep money or time this way." },
  { value: "int64", label: "Big whole number", tip: "Very large counters." },
  { value: "int16", label: "Small whole number", tip: "Values that never go past 32767." },
  { value: "int8", label: "Tiny whole number", tip: "Values that never go past 127, like a level." },
];

export const modes: { value: ScanMode; label: string; tip: string }[] = [
  { value: "exact", label: "It is now...", tip: "Type the new number you see." },
  { value: "decreased", label: "It went down", tip: "For bars without a number: take some damage, then pick this." },
  { value: "increased", label: "It went up", tip: "Heal or earn some, then pick this." },
  { value: "changed", label: "It changed", tip: "Any change at all." },
  { value: "unchanged", label: "It did not change", tip: "Use this while nothing happens, to throw out noise." },
];

function pickedOf(r: ScanRow, type: ScanType): Picked {
  const plus = r.module.indexOf("+");
  const ref: Record<string, Json> = r.static && plus > 0 ? { type: "module", module: r.module.slice(0, plus), rva: r.module.slice(plus + 1) } : { type: "address", address: r.address };
  return { engine: "native", label: r.static ? r.module : r.address, ref, valueType: type, value: r.value };
}

// A string is a 64-bit value too large for a double: show it as it is.
const shown = (v: number | string) => (typeof v === "string" ? v : String(Math.round(v * 1000) / 1000));

// "Where to look": the game's objects when the engine can read them, else (or by choice) all of memory.
export function Scanner({ limit, onAll, openInExplorer }: {
  limit: FieldLimit | null; onAll: () => void; openInExplorer: (engine: EngineId, id: string, name: string, member?: string) => void;
}) {
  const { t, hello } = useStore();
  const ids = (hello?.engines ?? []).map((e) => e.id);
  const engine = limit?.engine ?? (["unity", "dotnet", "unreal", "godot"] as const).find((e) => ids.includes(e));
  const [answer, setAnswer] = useState<{ engine: EngineId; status: FieldStatus } | null>(null);
  const [chosen, setChosen] = useState(() => sessionStorage.getItem("seer.where"));
  useLoad(() => engine && t.request<FieldStatus>("fields.status", { engine }).then((status) => setAnswer({ engine, status }))
    .catch((e) => setAnswer({ engine, status: { can: false, running: false, note: errText(e) } })), [t, engine]);
  useEffect(() => { if (limit) setChosen(null); }, [limit]);

  const can = !!answer?.status.can && answer.engine === engine;
  const objects = can && chosen !== "memory";
  const choose = (w: string) => { sessionStorage.setItem("seer.where", w); setChosen(w); };
  const where = engine && (
    <div className="row wrap" style={{ gap: 10, marginBottom: 12 }}>
      <strong id="where-h">Where to look</strong>
      <div className="seg" role="radiogroup" aria-labelledby="where-h">
        <button role="radio" aria-checked={objects} disabled={!can} onClick={() => choose("objects")}>In the game's objects (shows names)</button>
        <button role="radio" aria-checked={!objects} onClick={() => choose("memory")}>Everywhere in memory</button>
      </div>
      {!can && answer?.status.note && <span className="faint">{answer.status.note}</span>}
    </div>
  );
  if (engine && answer?.engine !== engine) return <div className="page" />;
  return objects
    ? <FieldSearch engine={engine!} limit={limit} onAll={onAll} openInExplorer={openInExplorer} where={where} />
    : <MemorySearch where={where} />;
}

function MemorySearch({ where }: { where: ReactNode }) {
  const { t } = useStore();
  const toast = useToast();
  const [type, setType] = useState<ScanType>("int32");
  const [value, setValue] = useState("");
  const [mode, setMode] = useState<ScanMode>("exact");
  const [status, setStatus] = useState<ScanStatus | null>(null);
  const [res, setRes] = useState<ScanResults | null>(null);
  const [feature, setFeature] = useState<Picked | null>(null);
  const [edit, setEdit] = useState<Record<string, string>>({});

  const loadResults = useCallback(async () => {
    try {
      setRes(await t.request<ScanResults>("scan.results", { offset: 0, limit: 100 }));
    } catch {
      /* the status line already says what happened */
    }
  }, [t]);

  useLoad(() => t.request<ScanStatus>("scan.status").then((s) => { setStatus(s); if (s.round > 0) { setType(s.type); loadResults(); } else setRes(null); }).catch(() => {}), [t, loadResults]);

  useEvent<Partial<ScanStatus>>("scan", (d) => {
    setStatus((s) => ({ ...(s ?? { busy: false, progress: 0, count: 0, round: 0, type, message: "", tooMany: false }), ...d }));
    if (d.busy === false) loadResults();
  });

  // Keep the shown values live while there are few enough to matter.
  useEffect(() => {
    if (!res || res.total > 100 || status?.busy) return;
    const id = setInterval(loadResults, 1000);
    return () => clearInterval(id);
  }, [res, status?.busy, loadResults]);

  const run = async (op: "scan.first" | "scan.next", args: Record<string, unknown>) => {
    try {
      setStatus(await t.request<ScanStatus>(op, args));
    } catch (e) {
      toast("error", "Could not scan", errText(e));
    }
  };
  const started = (status?.round ?? 0) > 0;
  const busy = !!status?.busy;
  const needValue = !started || mode === "exact";
  const num = value.trim() === "" ? NaN : Number(value);
  const canGo = !busy && (!needValue || Number.isFinite(num));

  const write = async (r: ScanRow) => {
    try {
      const v = parseValue(edit[r.address] ?? "");
      await t.request("mem.write", { address: r.address, type: res?.type ?? type, value: v });
      setEdit((e) => { const n = { ...e }; delete n[r.address]; return n; });
      loadResults();
      toast("success", `Wrote ${v}`, "Check the game. If it changed there too, you found it.");
    } catch (e) {
      toast("error", "Could not write there", errText(e));
    }
  };

  const watch = async (r: ScanRow) => {
    try {
      await t.request("watches.add", { label: r.static ? r.module : r.address, expr: r.static ? r.module : r.address, type: res?.type ?? type });
      toast("success", "Watching it", "See it on the Offsets & Log page.");
    } catch (e) {
      toast("error", "Could not add the watch", errText(e));
    }
  };

  return (
    <div className="page">
      <div className="page-head">
        <div className="grow">
          <h1>Find a value</h1>
          <p>Works in any game. Search for a number you can see, change it in game, and search again until only a few places are left.</p>
        </div>
        {started && (
          <Tip content="Forget the results and start over">
            <button className="btn" disabled={busy} onClick={async () => { try { await t.request("scan.reset"); } catch (e) { return toast("error", "Could not start over", errText(e)); } setStatus(null); setRes(null); setValue(""); setMode("exact"); }}>
              <Icon name="refresh" size={14} /> New scan
            </button>
          </Tip>
        )}
      </div>

      {where}

      <ol className="scan-steps">
        <li className={!started ? "now" : "done"}><strong>1.</strong> Look at a number in the game, like your gold, and search for it.</li>
        <li className={started && (status?.count ?? 0) > 10 ? "now" : started ? "done" : ""}><strong>2.</strong> Change it in the game (spend some, take damage), then search for the new number.</li>
        <li className={started && (status?.count ?? 0) <= 10 && (status?.count ?? 0) > 0 ? "now" : ""}><strong>3.</strong> When a few are left, change one here and see if the game follows. Then save it.</li>
      </ol>

      <section className="card">
        <form className="card-body scan-form" onSubmit={(e) => { e.preventDefault(); if (!canGo) return; const v = needValue ? parseValue(value) : undefined; run(started ? "scan.next" : "scan.first", started ? { mode, value: v } : { type, value: v }); }}>
          {!started ? (
            <label className="field" style={{ minWidth: 220 }}>
              <span>What kind of number</span>
              <select className="select" value={type} onChange={(e) => setType(e.target.value as ScanType)}>
                {typeOptions.map((o) => <option key={o.value} value={o.value}>{o.label} ({o.value})</option>)}
              </select>
              <small>{typeOptions.find((o) => o.value === type)?.tip}</small>
            </label>
          ) : (
            <label className="field" style={{ minWidth: 220 }}>
              <span>What happened to it</span>
              <select className="select" value={mode} onChange={(e) => setMode(e.target.value as ScanMode)}>
                {modes.map((o) => <option key={o.value} value={o.value}>{o.label}</option>)}
              </select>
              <small>{modes.find((o) => o.value === mode)?.tip}</small>
            </label>
          )}
          {needValue && (
            <label className="field" style={{ minWidth: 160 }}>
              <span>{started ? "The number now" : "The number you see"}</span>
              <input className="input mono" inputMode="decimal" value={value} onChange={(e) => setValue(e.target.value)} placeholder="e.g. 250" autoFocus />
              <small>&nbsp;</small>
            </label>
          )}
          <div className="field">
            <span>&nbsp;</span>
            <Tip content={started ? "Keep only the values that match" : "Look through the game's memory for this value"}>
              <button className="btn primary" type="submit" disabled={!canGo}>
                <Icon name="search" size={14} /> {started ? "Search again" : "Search"}
              </button>
            </Tip>
            <small>&nbsp;</small>
          </div>
        </form>
        {(busy || status?.message) && (
          <div className="card-body" style={{ borderTop: "1px solid var(--line)" }}>
            {busy && <progress className="progress" max={100} value={status?.progress ?? 0} aria-label="Scan progress" />}
            <p role="status" className="scan-msg">{busy ? `Searching... ${status?.progress ?? 0}%` : status?.message}</p>
          </div>
        )}
      </section>

      {started && res && (
        <section className="card" style={{ marginTop: 14 }} aria-labelledby="res-h">
          <div className="card-head">
            <h3 id="res-h" className="grow">{res.total.toLocaleString()} {res.total === 1 ? "place" : "places"}</h3>
            {res.total > res.rows.length && <span className="faint">Showing the first {res.rows.length}</span>}
          </div>
          {res.rows.length === 0 ? (
            <Empty icon="search" title="Nothing left">Start a new scan. Try the other kind of number: a bar on screen is usually a decimal number.</Empty>
          ) : (
            <div style={{ overflow: "auto" }}>
              <table className="table">
                <thead>
                  <tr>
                    <th><Tip content="Where it is in memory"><span tabIndex={0}>Address</span></Tip></th>
                    <th>Now</th>
                    <th>Before</th>
                    <th><Term k="static">Lasts</Term></th>
                    <th style={{ width: 1 }}><span className="sr-only">Actions</span></th>
                  </tr>
                </thead>
                <tbody>
                  {res.rows.map((r) => (
                    <tr key={r.address}>
                      <td className="num">{r.static ? r.module : r.address}</td>
                      <td>
                        <form className="row" style={{ gap: 6 }} onSubmit={(e) => { e.preventDefault(); write(r); }}>
                          <input className="input sm mono" style={{ width: 100, textAlign: "right" }} aria-label={`New value at ${r.address}`}
                            value={edit[r.address] ?? shown(r.value)} onChange={(e) => setEdit((x) => ({ ...x, [r.address]: e.target.value }))} />
                          {edit[r.address] != null && <button className="btn sm primary" type="submit">Set</button>}
                        </form>
                      </td>
                      <td className="num muted">{shown(r.previous)}</td>
                      <td>{r.static ? <span className="badge ok">Every run</span> : <Tip content="On the heap: the address changes every time you start the game. Fine for testing. For a mod, use it to find the object in the Explorer."><span className="badge pending" tabIndex={0}>This run</span></Tip>}</td>
                      <td>
                        <div className="row" style={{ gap: 2, flexWrap: "nowrap" }}>
                          <IconBtn icon="eye" tip="Watch it on a graph" onClick={() => watch(r)} />
                          <IconBtn icon="features" tip="Save as a feature" onClick={() => setFeature(pickedOf(r, res.type))} />
                          <CopyButton text={r.static ? r.module : r.address} label="Copy" />
                        </div>
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}
        </section>
      )}
      <FeatureDialog picked={feature} onClose={() => setFeature(null)} />
    </div>
  );
}
