// Find a value in the game's objects: the same three steps as the memory scan, but
// each result says which class and field it is.
import { Fragment, useCallback, useEffect, useState, type ReactNode } from "react";
import type { EngineId, FieldKind, FieldResults, FieldRow, FieldStatus, ScanMode } from "../protocol";
import { useEvent, useLoad, useStore } from "../lib/store";
import type { Picked } from "../lib/refs";
import { parseValue } from "../lib/num";
import { Icon } from "../ui/Icon";
import { Empty, IconBtn } from "../ui/controls";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";
import { FeatureDialog } from "./dialogs";
import { modes } from "./Scanner";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

const kinds: { value: FieldKind; label: string; tip: string }[] = [
  { value: "any", label: "Any number", tip: "Not sure? Keep this one." },
  { value: "whole", label: "Whole number", tip: "Gold, ammo, item counts." },
  { value: "decimal", label: "Decimal number", tip: "Health, stamina, speed, timers. A bar on screen is usually this." },
  { value: "bool", label: "On or off", tip: "Things like god mode or a door being open." },
];

export interface FieldLimit { engine: EngineId; id: string; name: string }

export function pickedField(engine: EngineId, r: FieldRow): Picked {
  return { engine, label: `${r.class}.${r.field}`, ref: r.ref, valueType: r.type, value: r.value };
}

const shown = (v: number | boolean) => (typeof v === "boolean" ? (v ? "on" : "off") : String(Math.round(v * 1000) / 1000));

export function typed(text: string) {
  const s = text.trim().toLowerCase();
  return s === "on" || s === "true" ? true : s === "off" || s === "false" ? false : parseValue(text);
}

export function FieldSearch({ engine, limit, onAll, openInExplorer, where }: {
  engine: EngineId; limit: FieldLimit | null; onAll: () => void;
  openInExplorer: (engine: EngineId, id: string, name: string, member?: string) => void; where: ReactNode;
}) {
  const { t } = useStore();
  const toast = useToast();
  const [kind, setKind] = useState<FieldKind>("any");
  const [value, setValue] = useState("");
  const [mode, setMode] = useState<ScanMode>("exact");
  const [status, setStatus] = useState<FieldStatus | null>(null);
  const [res, setRes] = useState<FieldResults | null>(null);
  const [feature, setFeature] = useState<Picked | null>(null);
  const [edit, setEdit] = useState<Record<number, string>>({});
  const [open, setOpen] = useState<Set<string>>(new Set());

  const loadResults = useCallback(async () => {
    try {
      setRes(await t.request<FieldResults>("fields.results", { engine, offset: 0, limit: 100 }));
    } catch {
      /* the status line already says what happened */
    }
  }, [t, engine]);

  const load = useCallback(() => t.request<FieldStatus>("fields.status", { engine }).then((s) => {
    setStatus(s);
    if (s.first_done && !s.running) loadResults(); else setRes(null);
  }).catch(() => {}), [t, engine, loadResults]);
  useLoad(load, [load]);

  useEvent<Partial<FieldStatus>>("fields", (d) => {
    setStatus((s) => (s ? { ...s, ...d } : s));
    if (d.running === false) { setEdit({}); loadResults(); }
  });

  const running = !!status?.running;
  const started = !!status?.first_done;
  const count = status?.count ?? 0;

  // Keep the shown values live while there are few enough to matter.
  useEffect(() => {
    if (!res || res.count > 100 || running) return;
    const id = setInterval(loadResults, 1000);
    return () => clearInterval(id);
  }, [res, running, loadResults]);

  const needValue = !started || mode === "exact";
  const onOff = !started && kind === "bool";
  const canGo = !running && (!needValue || onOff || Number.isFinite(Number(value.trim() || "x")));

  const go = async () => {
    const v = !needValue ? undefined : onOff ? value !== "off" : parseValue(value);
    try {
      await t.request(started ? "fields.next" : "fields.first", started ? { engine, mode, value: v } : { engine, kind, value: v, type: limit?.id });
      // Ask again: a short search can be over before its "done" message is heard.
      setEdit({});
      await load();
    } catch (e) {
      toast("error", "Could not search", errText(e));
    }
  };

  const reset = async () => {
    try {
      setStatus(await t.request<FieldStatus>("fields.reset", { engine }));
    } catch (e) {
      return toast("error", "Could not start over", errText(e));
    }
    setRes(null); setValue(""); setMode("exact"); setOpen(new Set()); setEdit({});
  };

  const write = async (r: FieldRow) => {
    try {
      await t.request("fields.set", { engine, row: r.row, value: typed(edit[r.row] ?? "") });
      setEdit((e) => { const n = { ...e }; delete n[r.row]; return n; });
      loadResults();
      toast("success", "Value set", "Check the game. If it changed there too, you found it.");
    } catch (e) {
      toast("error", "Could not set it", errText(e));
    }
  };

  const watch = async (r: FieldRow) => {
    try {
      await t.request("watches.add", { label: `${r.class}.${r.field}`, type: r.type, engineRef: r.ref });
      toast("success", "Watching it", "See it on the Offsets & Log page.");
    } catch (e) {
      toast("error", "Could not add the watch", errText(e));
    }
  };

  // Rows with the same class and field arrive together.
  const groups: FieldRow[][] = [];
  for (const r of res?.rows ?? []) {
    const last = groups[groups.length - 1];
    if (last && last[0].class === r.class && last[0].field === r.field) last.push(r);
    else groups.push([r]);
  }

  return (
    <div className="page">
      <div className="page-head">
        <div className="grow">
          <h1>Find a value</h1>
          <p>Search for a number you can see, change it in game, and search again until only a few places are left.</p>
        </div>
        {started && (
          <Tip content="Forget the results and start over">
            <button className="btn" disabled={running} onClick={reset}><Icon name="refresh" size={14} /> New scan</button>
          </Tip>
        )}
      </div>
      {where}
      {limit && (
        <p className="row wrap" style={{ gap: 8, marginTop: 0 }}>
          <span className="badge">Only in {limit.name}</span>
          <button className="btn ghost sm" disabled={running} onClick={() => { onAll(); reset(); }}>Search all objects instead</button>
        </p>
      )}

      <ol className="scan-steps">
        <li className={!started ? "now" : "done"}><strong>1.</strong> Look at a number in the game, like your gold, and search for it.</li>
        <li className={started && count > 10 ? "now" : started ? "done" : ""}><strong>2.</strong> Change it in the game (spend some, take damage), then search for the new number.</li>
        <li className={started && count <= 10 && count > 0 ? "now" : ""}><strong>3.</strong> When a few are left, change one here and see if the game follows. Then save it.</li>
      </ol>

      <section className="card">
        <form className="card-body scan-form" onSubmit={(e) => { e.preventDefault(); if (canGo) go(); }}>
          {!started ? (
            <label className="field" style={{ minWidth: 220 }}>
              <span>What kind of number</span>
              <select className="select" value={kind} onChange={(e) => { setKind(e.target.value as FieldKind); setValue(""); }}>
                {kinds.map((o) => <option key={o.value} value={o.value}>{o.label}</option>)}
              </select>
              <small>{kinds.find((o) => o.value === kind)?.tip}</small>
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
              {onOff ? (
                <select className="select" value={value || "on"} onChange={(e) => setValue(e.target.value)}>
                  <option value="on">On</option>
                  <option value="off">Off</option>
                </select>
              ) : (
                <input className="input mono" inputMode="decimal" value={value} onChange={(e) => setValue(e.target.value)} placeholder="e.g. 250" autoFocus />
              )}
              <small>&nbsp;</small>
            </label>
          )}
          <div className="field">
            <span>&nbsp;</span>
            <Tip content={started ? "Keep only the values that match" : "Look through the game's objects for this value"}>
              <button className="btn primary" type="submit" disabled={!canGo}>
                <Icon name="search" size={14} /> {started ? "Search again" : "Search"}
              </button>
            </Tip>
            <small>&nbsp;</small>
          </div>
        </form>
        {(running || status?.message) && (
          <div className="card-body" style={{ borderTop: "1px solid var(--line)" }}>
            {running && <progress className="progress" max={100} value={status?.progress ?? 0} aria-label="Search progress" />}
            <p role="status" className="scan-msg">{running ? `Searching... ${status?.progress ?? 0}%` : status?.message}</p>
          </div>
        )}
      </section>

      {started && res && !running && (
        <section className="card" style={{ marginTop: 14 }} aria-labelledby="field-h">
          <div className="card-head">
            <h3 id="field-h" className="grow">{res.count.toLocaleString()} {res.count === 1 ? "value" : "values"}</h3>
            {res.total > res.rows.length && <span className="faint">Showing the first {res.rows.length}</span>}
          </div>
          {res.rows.length === 0 ? (
            <Empty icon="search" title="Nothing left">Start a new scan. You can also try Everywhere in memory.</Empty>
          ) : (
            <div style={{ overflow: "auto" }}>
              <table className="table">
                <thead>
                  <tr>
                    <th>Class and field</th>
                    <th>Value</th>
                    <th>Before</th>
                    <th style={{ width: 1 }}><span className="sr-only">Actions</span></th>
                  </tr>
                </thead>
                <tbody>
                  {groups.map((g) => {
                    const key = `${g[0].class}.${g[0].field}`;
                    const all = open.has(key);
                    return (
                      <Fragment key={g[0].row}>
                        {(all ? g : g.slice(0, 1)).map((r) => (
                          <tr key={r.row}>
                            <td>
                              <div><span className="muted">{r.class}</span> <strong>{r.field}</strong></div>
                              <small className="faint">
                                {r.object}
                                {r.picked && <Tip content="A feature made from this works until you close the game."><span tabIndex={0}> (this run only)</span></Tip>}
                              </small>
                              {r === g[0] && r.same > 1 && (
                                <button className="btn ghost sm" aria-expanded={all} onClick={() => setOpen((o) => { const n = new Set(o); if (!n.delete(key)) n.add(key); return n; })}>
                                  {all ? "Show one" : `${r.same.toLocaleString()} like this`}
                                </button>
                              )}
                            </td>
                            <td>
                              <form className="row" style={{ gap: 6 }} onSubmit={(e) => { e.preventDefault(); write(r); }}>
                                <input className="input sm mono" style={{ width: 100, textAlign: "right" }} aria-label={`New value for ${key} on ${r.object}`}
                                  value={edit[r.row] ?? shown(r.value)} onChange={(e) => setEdit((x) => ({ ...x, [r.row]: e.target.value }))} />
                                {edit[r.row] != null && <button className="btn sm primary" type="submit">Set</button>}
                              </form>
                            </td>
                            <td className="num muted">{shown(r.previous)}</td>
                            <td>
                              <div className="row" style={{ gap: 2, flexWrap: "nowrap" }}>
                                <button className="btn sm" onClick={() => setFeature(pickedField(engine, r))}>Make a feature</button>
                                <IconBtn icon="eye" tip="Watch it on a graph" onClick={() => watch(r)} />
                                <IconBtn icon="explorer" tip="Show in Explorer" onClick={() => openInExplorer(engine, r.id, r.object, r.field)} />
                              </div>
                            </td>
                          </tr>
                        ))}
                      </Fragment>
                    );
                  })}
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
