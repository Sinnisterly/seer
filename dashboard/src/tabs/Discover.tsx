// Discover: values and switches Seer found by name (health, money, speed, debug
// cheats), grouped so a beginner can try them without knowing the game's code.
import { useEffect, useMemo, useState } from "react";
import type { DiscoverItem, DiscoverReply, EngineId, Json } from "../protocol";
import { useRequest, useStore } from "../lib/store";
import { valueTypeOf, type Picked } from "../lib/refs";
import { parseValue } from "../lib/num";
import { Icon } from "../ui/Icon";
import { Empty, IconBtn , Seg } from "../ui/controls";
import { Term } from "../ui/Term";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";
import { CodeDialog, type CodeTarget } from "./CodeDialog";
import { FindByDoing, WatchDialog } from "./Trace";
import { FeatureDialog } from "./dialogs";
import { CallDialog, show } from "./CallDialog";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

function pickedOf(engine: EngineId, it: DiscoverItem): (Picked & { params?: DiscoverItem["params"] }) | null {
  if (!it.ref) return null;
  const { engine: _e, ...entry } = it.ref as Record<string, Json>;
  return {
    engine, label: `${it.owner}.${it.member}`, ref: { engine, ...it.ref }, valueType: it.action ? "float" : valueTypeOf(engine, it.type),
    value: it.value, isMethod: it.action, boolArg: it.action && takesBool(it), params: it.action ? it.params : undefined, choices: it.action ? undefined : it.params?.[0]?.choices, pin: { section: engine === "unity" ? "unity" : engine, name: `${it.owner}.${it.member}`, entry },
  };
}

const keyOf = (it: DiscoverItem) => JSON.stringify([it.owner, it.member, it.ref]);

// A function with one true or false parameter gets On and Off buttons instead of a dialog.
const takesBool = (it: DiscoverItem) => it.argType === "bool" || (it.params?.length === 1 && it.params[0].kind === "bool");

// "t:Player, assembly_valheim": what the Explorer and the bridge use to find a class.
export function classIdOf(it: DiscoverItem) {
  if (it.classId) return it.classId;
  const r = it.ref ?? {};
  const full = (r.ns ? `${r.ns}.` : "") + String(r.class ?? it.owner);
  return `t:${full}${r.assembly ? `, ${r.assembly}` : ""}`;
}

function Value({ engine, it, live }: { engine: EngineId; it: DiscoverItem; live: Json | undefined }) {
  const { t } = useStore();
  const toast = useToast();
  const [v, setV] = useState<Json | undefined>(it.value);
  const [draft, setDraft] = useState<string | null>(null);
  // Follow the game while the user is not typing.
  useEffect(() => { if (live !== undefined) setV(live); }, [live]);
  if (!it.ref || it.action) return null;
  const isBool = it.type === "Boolean" || it.type === "bool" || typeof v === "boolean";
  const write = async (value: Json) => {
    try {
      const r = await t.request<{ value: Json }>("ref.write", { ref: { engine, ...it.ref }, value });
      setV(r.value);
      setDraft(null);
      toast("success", `${it.label} is now ${String(r.value)}`, "Check the game. Save it as a feature to keep it.");
    } catch (e) {
      toast("error", "Could not change it", errText(e));
    }
  };
  if (isBool) {
    return (
      <Tip content="Flip it in the game right now. It follows the game while this page is open.">
        <button className={`chip ${v ? "on" : ""}`} onClick={() => write(!v)} aria-pressed={!!v}>{v ? "On" : "Off"}</button>
      </Tip>
    );
  }
  return (
    <form className="row" style={{ gap: 6 }} onSubmit={(e) => { e.preventDefault(); if (draft == null) return; try { write(parseValue(draft)); } catch (err) { toast("error", "Could not change it", errText(err)); } }}>
      <input
        className="input sm mono"
        style={{ width: 92, textAlign: "right" }}
        value={draft ?? (v == null ? "" : String(typeof v === "number" ? Math.round(v * 1000) / 1000 : v))}
        placeholder={it.live ? "" : "no value"}
        aria-label={`New value for ${it.label}`}
        onChange={(e) => setDraft(e.target.value)}
      />
      {draft != null && <button className="btn sm primary" type="submit">Set</button>}
    </form>
  );
}

function Action({ engine, it }: { engine: EngineId; it: DiscoverItem }) {
  const { t } = useStore();
  const toast = useToast();
  const [asking, setAsking] = useState(false);
  const call = async (args: Json[]) => {
    try {
      const r = await t.request<{ result?: Json } | null>("ref.call", { ref: { engine, ...it.ref }, args });
      toast("success", `Ran ${it.member}${args.length ? `(${args.join(", ")})` : ""}`, r?.result == null ? "Check the game." : `It returned ${show(r.result)}.`);
    } catch (e) {
      toast("error", `Could not run ${it.member}`, errText(e));
    }
  };
  if (takesBool(it)) {
    return (
      <div className="seg" role="group" aria-label={it.label}>
        <Tip content={`Call ${it.member}(true)`}><button onClick={() => call([true])}>On</button></Tip>
        <Tip content={`Call ${it.member}(false)`}><button onClick={() => call([false])}>Off</button></Tip>
      </div>
    );
  }
  if (it.params?.length) {
    return (
      <>
        <Tip content="Type the values, then run it in the game">
          <button className="btn sm" onClick={() => setAsking(true)} aria-label={`Run ${it.label} with values`}><Icon name="play" size={12} /> Run...</button>
        </Tip>
        {asking && <CallDialog name={it.member} params={it.params} onCall={call} onClose={() => setAsking(false)} />}
      </>
    );
  }
  return (
    <Tip content="Run it once in the game">
      <button className="btn sm" onClick={() => call([])}><Icon name="play" size={12} /> Run</button>
    </Tip>
  );
}

// Rows Seer found but cannot change or run yet, each with why. Closed until asked for.
export function Unusable({ items, onOpen }: { items: DiscoverItem[]; onOpen?: (it: DiscoverItem) => void }) {
  if (!items.length) return null;
  return (
    <details className="card unusable">
      <summary>Not usable right now ({items.length})</summary>
      <ul className="disc-list">
        {items.map((it, i) => (
          <li key={i} className="disc-row">
            <div className="grow" style={{ minWidth: 0 }}>
              <div className="disc-label ellipsis">{it.label}</div>
              <div className="disc-where mono ellipsis">{it.owner}.{it.member}</div>
              <div className="muted">{it.reason}</div>
            </div>
            {onOpen && (it.classId || it.ref) && <IconBtn icon="explorer" tip={`Open ${it.owner}.${it.member} in the Explorer`} onClick={() => onOpen(it)} />}
          </li>
        ))}
      </ul>
    </details>
  );
}

export function Discover({ openInExplorer, go }: { openInExplorer: (engine: EngineId, id: string, name: string, member?: string) => void; go: (tab: string) => void }) {
  const { hello, t } = useStore();
  const engines = (hello?.engines ?? []).filter((e) => e.id !== "native");
  const [engine, setEngine] = useState<EngineId>(engines[0]?.id ?? "native");
  const r = useRequest<DiscoverReply>("discover", engine === "native" ? {} : { engine }, [engine]);
  const [feature, setFeature] = useState<Picked | null>(null);
  const [code, setCode] = useState<CodeTarget | null>(null);
  const [calls, setCalls] = useState<CodeTarget | null>(null);
  const [mode, setMode] = useState<"likely" | "find">("likely");
  const [open, setOpen] = useState<Record<string, boolean>>({});
  const cats = useMemo(() => (r.data?.categories ?? []).filter((c) => c.items.length > 0), [r.data]);
  const empty = (r.data?.categories ?? []).filter((c) => c.items.length === 0).map((c) => c.label);

  // Keep the shown values live: one batched read every 2 seconds while the page is visible.
  const unusable = r.data?.unusable ?? [];
  const openRow = (it: DiscoverItem) => openInExplorer(engine, classIdOf(it), it.owner, it.kind === "accessor" ? undefined : it.member);
  const [live, setLive] = useState<Record<string, Json>>({});
  const shownItems = useMemo(
    () => cats.flatMap((c) => (open[c.id] ? c.items : c.items.slice(0, 4))).filter((it) => it.ref && !it.action),
    [cats, open],
  );
  useEffect(() => {
    if (!shownItems.length) return;
    let alive = true;
    const tick = async () => {
      if (document.visibilityState !== "visible") return;
      try {
        const res = await t.request<{ values: Json[] }>("ref.many", { refs: shownItems.map((it) => ({ engine, ...it.ref })) });
        if (!alive) return;
        const next: Record<string, Json> = {};
        shownItems.forEach((it, i) => { next[keyOf(it)] = res.values[i]; });
        setLive(next);
      } catch {
        /* the game may be loading; try again next tick */
      }
    };
    const id = setInterval(tick, 2000);
    return () => { alive = false; clearInterval(id); };
  }, [t, engine, shownItems]);

  return (
    <div className="page">
      <div className="page-head">
        <div className="grow">
          <h1>Discover</h1>
          <p>Seer read the names of everything in the game's code and picked out the ones that usually matter. Change a value to try it, then save the ones that work.</p>
        </div>
        {engines.length > 1 && (
          <select className="select" value={engine} onChange={(e) => setEngine(e.target.value as EngineId)} aria-label="Engine">
            {engines.map((e) => <option key={e.id} value={e.id}>{e.label}</option>)}
          </select>
        )}
        <Tip content="Look again, for example after loading into the world">
          <button className="btn" onClick={() => r.reload()} disabled={r.loading}><Icon name="refresh" size={14} className={r.loading ? "spin" : ""} /> Look again</button>
        </Tip>
      </div>

      {engine !== "native" && (
        <div style={{ marginBottom: 12 }}>
          <Seg label="How to look" value={mode} onChange={setMode} options={[{ value: "likely", label: "Likely cheats" }, { value: "find", label: "Find by doing" }]} />
        </div>
      )}

      {mode === "find" && engine !== "native" ? <FindByDoing engine={engine} /> : r.error ? (
        <Empty icon="alert" title="Could not look through the game">{r.error}</Empty>
      ) : r.loading && !r.data ? (
        <div className="discover-grid">{Array.from({ length: 4 }, (_, i) => <div key={i} className="card skeleton" style={{ height: 180 }} />)}</div>
      ) : cats.length === 0 && unusable.length > 0 ? (
        <>
          <Empty icon="search" title="Nothing here can be used yet" action={<button className="btn primary" onClick={() => r.reload()} disabled={r.loading}><Icon name="refresh" size={14} /> Look again</button>}>
            Seer found things in the game, but none can be changed or run right now. That is normal on the main menu. Load into the world, then press Look again.
          </Empty>
          <Unusable items={unusable} onOpen={openRow} />
        </>
      ) : cats.length === 0 ? (
        <Empty icon="search" title="Nothing found by name" action={<button className="btn primary" onClick={() => go("scanner")}>Find a value instead</button>}>
          {r.data?.note ?? "This game uses names Seer does not recognize, or it has not loaded the world yet. Load into the game and press Look again, or find a value by its number."}
        </Empty>
      ) : (
        <>
          <div className="tipline">
            <Icon name="info" size={14} />
            <span>
              Values show what is live in the game right now. Some only exist once you are in the world. A <Term k="feature" /> keeps the change and gives it a hotkey.
              {r.data?.partial && " This engine is matched by name only, so open a row in the Explorer to see its value."}
            </span>
          </div>
          <div className="discover-grid">
            {cats.map((c) => {
              const shown = open[c.id] ? c.items : c.items.slice(0, 4);
              return (
                <section key={c.id} className="card" aria-labelledby={`cat-${c.id}`}>
                  <div className="card-head">
                    <div className="grow">
                      <h3 id={`cat-${c.id}`}>{c.label}</h3>
                      <div className="faint" style={{ fontSize: 12.5 }}>{c.hint}</div>
                    </div>
                    <span className="nav-count">{c.items.length}</span>
                  </div>
                  <ul className="disc-list">
                    {shown.map((it, i) => (
                      <li key={`${it.owner}.${it.member}.${i}`} className="disc-row">
                        <Tip content={<>{it.label}<br /><span className="mono">{it.owner}.{it.member}{!it.action && ` (${it.type})`}</span></>}>
                          <div className="grow" style={{ minWidth: 0 }} tabIndex={0}>
                            <div className="disc-label ellipsis">{it.label}{i === 0 && <span className="badge ok best">Best match</span>}</div>
                            <div className="disc-where mono ellipsis">{it.owner}.{it.member} <span className="faint">{it.action ? (takesBool(it) ? "on or off" : "action") : it.type}</span></div>
                            {it.target && <div className="faint ellipsis" style={{ fontSize: 12 }}>{it.target === "static" ? "Shared by the whole game" : `On ${it.target}`}</div>}
                          </div>
                        </Tip>
                        <Value engine={engine} it={it} live={live[keyOf(it)]} />
                        {it.action && it.ref && <Action engine={engine} it={it} />}
                        {it.ref && <IconBtn icon="features" tip={takesBool(it) ? "Save as an on/off feature" : "Save as a feature"} onClick={() => setFeature(pickedOf(engine, it))} />}
                        {it.action && engine !== "native" && (
                          <IconBtn icon="code" tip="See what it does" onClick={() => setCode({ engine, name: `${it.owner}.${it.member}`, on: it.classId ? { id: it.classId } : { type: { full: it.owner } }, member: it.member, isFunction: true })} />
                        )}
                        {it.action && engine !== "native" && (
                          <IconBtn icon="eye" tip="Watch calls" onClick={() => setCalls({ engine, name: `${it.owner}.${it.member}`, on: it.classId ? { id: it.classId } : { type: { full: it.owner } }, member: it.member })} />
                        )}
                        {(it.classId || it.ref) && (
                          <IconBtn icon="explorer" tip="Open it in the Explorer" onClick={() => openRow(it)} />
                        )}
                      </li>
                    ))}
                  </ul>
                  {c.items.length > 4 && (
                    <button className="btn ghost sm more" onClick={() => setOpen((o) => ({ ...o, [c.id]: !o[c.id] }))} aria-expanded={!!open[c.id]}>
                      {open[c.id] ? "Show fewer" : `Show ${c.items.length - 4} more`}
                    </button>
                  )}
                </section>
              );
            })}
          </div>
          {empty.length > 0 && <p className="faint" style={{ marginTop: 14 }}>Nothing found for: {empty.join(", ")}. Try Find a value for those.</p>}
          <Unusable items={unusable} onOpen={openRow} />
          <p className="faint">Looked through {r.data?.scanned ?? 0} classes.</p>
        </>
      )}
      <FeatureDialog picked={feature} onClose={() => setFeature(null)} />
      <CodeDialog target={code} onClose={() => setCode(null)} />
      <WatchDialog target={calls} onClose={() => setCalls(null)} />
    </div>
  );
}

