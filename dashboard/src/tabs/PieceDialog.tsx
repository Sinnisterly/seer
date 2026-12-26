// Guided setup for the ready-made menu pieces: items, teleport, ESP, radar and
// aim assist. Each asks as little as it can and shows real results straight away.
import { useEffect, useState } from "react";
import type { ClassRow, EngineId, FeatureDef, FeatureView, Inspection, Json, LookRefs, MenuItem, RowsReply, SearchReply, SearchResult, WorldFrame, WorldStatus } from "../protocol";
import { pickMember } from "../lib/refs";
import { classRef } from "../lib/usedby";
import { useOptionalStore, useStore } from "../lib/store";
import { AIM_KEYS, COLORS, RANGE, looksLikePlayer, pieceKinds, pieceProblem, typedRows, typedText } from "../lib/pieces";
import { Dialog } from "../ui/Dialog";
import { HotkeyInput } from "../ui/controls";
import { Term } from "../ui/Term";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));
type Set = (patch: Partial<MenuItem>) => void;

function Num({ label, value, min, max, step = 1, onChange }: { label: string; value: number; min: number; max: number; step?: number; onChange: (n: number) => void }) {
  return (
    <label className="field"><span>{label}</span>
      <input className="input" type="number" min={min} max={max} step={step} value={value}
        onChange={(e) => { const n = Number(e.target.value); if (e.target.value !== "" && Number.isFinite(n)) onChange(Math.min(max, n)); }}
        onBlur={() => onChange(Math.min(max, Math.max(min, value)))} />
    </label>
  );
}

function useEngines() {
  const { t } = useStore();
  const [list, setList] = useState<{ id: EngineId; label: string }[]>([]);
  useEffect(() => {
    t.request<{ id: EngineId; label: string; ready: boolean }[]>("engines").then((r) => setList(r.filter((e) => e.ready && e.id !== "native"))).catch(() => {});
  }, [t]);
  return list;
}

function EngineSelect({ engines, value, onChange }: { engines: { id: EngineId; label: string }[]; value: string; onChange: (id: EngineId) => void }) {
  if (engines.length < 2) return null;
  return (
    <label className="field"><span>Where to look</span>
      <select className="select" value={value} onChange={(e) => onChange(e.target.value as EngineId)}>
        {engines.map((e) => <option key={e.id} value={e.id}>{e.label}</option>)}
      </select>
    </label>
  );
}

// Type part of a name, pick a result.
function Picker<T>({ label, placeholder, ask, name, detail, onPick }: {
  label: string; placeholder: string; ask: (q: string) => Promise<T[]>; name: (r: T) => string; detail?: (r: T) => string; onPick: (r: T) => void;
}) {
  const [q, setQ] = useState("");
  const [rows, setRows] = useState<T[] | null>(null);
  const [error, setError] = useState("");
  useEffect(() => {
    setError("");
    if (!q.trim()) { setRows(null); return; }
    let alive = true;
    const id = setTimeout(() => ask(q.trim()).then((r) => { if (alive) setRows(r); }).catch((e) => { if (alive) setError(errText(e)); }), 200);
    return () => { alive = false; clearTimeout(id); };
    // ask changes on every render, so only the typed text restarts the search.
  }, [q]);
  return (
    <div>
      <label className="field"><span>{label}</span><input className="input" value={q} placeholder={placeholder} onChange={(e) => setQ(e.target.value)} /></label>
      {error && <p className="faint" role="alert">{error}</p>}
      {rows && (rows.length === 0 ? <p className="faint" role="status">Nothing found. Try a shorter word.</p> : (
        <ul className="piece-results" aria-label={`${label} results`}>
          {rows.slice(0, 30).map((r, i) => (
            <li key={i}>
              <button type="button" className="search-hit" onClick={() => { onPick(r); setQ(""); }}>
                <span className="grow"><strong>{name(r)}</strong>{detail && <small>{detail(r)}</small>}</span>
              </button>
            </li>
          ))}
        </ul>
      ))}
    </div>
  );
}

export function ClassPicker({ engine, label, onPick }: { engine: EngineId; label: string; onPick: (name: string, ref: Record<string, Json>) => void }) {
  const { t } = useStore();
  return (
    <Picker<ClassRow> key={engine} label={label} placeholder="Type part of a name, like Enemy"
      ask={(q) => t.request<{ classes: ClassRow[] }>("explorer.classes", { engine, filter: q }).then((r) => r.classes)}
      name={(c) => c.name} detail={(c) => c.ns} onPick={(c) => onPick(c.name, { engine, class: c.name, ...(c.ns ? { ns: c.ns } : {}) })} />
  );
}

// A value in the game (a list, a setting), found by name and turned into a ref.
function ValuePicker({ engine, label, onPick }: { engine: EngineId; label: string; onPick: (label: string, ref: Record<string, Json>) => void }) {
  const { t } = useStore();
  const [error, setError] = useState("");
  const pick = async (r: SearchResult) => {
    setError("");
    try {
      const at = await t.request<{ id: string }>("explorer.locate", { engine, ...classRef(r), member: r.member });
      const data = await t.request<Inspection>("explorer.inspect", { engine, id: at.id });
      const m = data.sections.flatMap((s) => s.members).find((x) => x.name === r.member && x.kind !== "method");
      const picked = m && pickMember(engine, data, m);
      if (!picked) throw new Error("Seer cannot read that value by name. Try another one.");
      onPick(picked.label, picked.ref);
    } catch (e) {
      setError(errText(e));
    }
  };
  return (
    <>
      <Picker<SearchResult> key={engine} label={label} placeholder="Type part of a name, like items"
        ask={(q) => t.request<SearchReply>("explorer.search", { engine, query: q, kinds: ["value"], limit: 30 }).then((r) => r.results)}
        name={(r) => r.title} detail={(r) => r.subtitle} onPick={pick} />
      {error && <p className="faint" role="alert">{error}</p>}
    </>
  );
}

// The picture Seer gets from the game for one row, when the game has one.
export function RowPicture({ source, value }: { source: MenuItem["source"]; value: Json }) {
  const t = useOptionalStore()?.t;
  const [src, setSrc] = useState("");
  const key = JSON.stringify([source, value]);
  useEffect(() => {
    let alive = true;
    setSrc("");
    t?.request<{ png?: string }>("list.icon", { source, value } as unknown as Record<string, Json>).then((r) => { if (alive && r.png) setSrc(`data:image/png;base64,${r.png}`); }).catch(() => {});
    return () => { alive = false; };
  }, [t, key]);
  return src ? <img className="row-picture" src={src} alt="" /> : null;
}

function RowsSample({ source }: { source: NonNullable<MenuItem["source"]> }) {
  const { t } = useStore();
  const [reply, setReply] = useState<RowsReply | null>(null);
  const [error, setError] = useState("");
  const key = JSON.stringify(source);
  useEffect(() => {
    let alive = true;
    setReply(null);
    setError("");
    const id = setTimeout(() => t.request<RowsReply>("list.rows", { source: JSON.parse(key), limit: 12 })
      .then((r) => { if (alive) setReply(r); }).catch((e) => { if (alive) setError(errText(e)); }), 200);
    return () => { alive = false; clearTimeout(id); };
  }, [t, key]);
  if (error) return <p className="banner-inline" role="alert">{error}</p>;
  if (!reply) return <p className="faint" role="status">Reading the list...</p>;
  return (
    <div>
      <p className="faint" role="status">{reply.total.toLocaleString("en-US")} {reply.total === 1 ? "row" : "rows"}{reply.note ? `. ${reply.note}` : ""}</p>
      <ul className="piece-rows" aria-label="Rows found">
        {reply.rows.map((r, i) => (
          <li key={i}>{r.icon && <RowPicture source={source} value={r.value} />}<span className="ellipsis">{r.name}</span></li>
        ))}
      </ul>
    </div>
  );
}

function GridFields({ it, set, feats, defs }: { it: MenuItem; set: Set; feats: FeatureView[]; defs: FeatureDef[] }) {
  const engines = useEngines();
  const source = it.source ?? { kind: "typed" as const, rows: [] };
  const [engine, setEngine] = useState<EngineId>(source.kind === "typed" ? "unity" : (source.engine as EngineId));
  const at = engines.some((e) => e.id === engine) ? engine : engines[0]?.id ?? engine;
  const [typed, setTyped] = useState(source.kind === "typed" ? typedText(source.rows) : "");
  const [label, setLabel] = useState("");
  // Only features that call something and ask the player for an input can take a picked row.
  const usable = feats.map((f) => ({ f, ask: (defs.find((d) => d.id === f.id)?.params ?? []).filter((p) => p.ask) })).filter((x) => x.ask.length);
  const inputs = usable.find((x) => x.f.id === it.feature)?.ask ?? [];
  const found = source.kind !== "typed" && !!source.ref.engine;
  const kinds: [string, string][] = [["typed", "Names I type"], ["game", "A list in the game"], ["objects", "Every object of one kind"], ["enum", "The choices of a setting"]];
  return (
    <>
      <label className="field"><span>Which feature gets the picked item?</span>
        <select className="select" value={it.feature ?? ""} onChange={(e) => {
          // Start on the value that names the item, not the one that says how many.
          const ask = usable.find((x) => x.f.id === e.target.value)?.ask ?? [];
          set({ feature: e.target.value, input: Math.max(0, ask.findIndex((p) => p.kind !== "bool" && !/amount|count|quantity|number/i.test(p.name))) });
        }}>
          <option value="">Pick a feature</option>
          {usable.map(({ f }) => <option key={f.id} value={f.id}>{f.name}</option>)}
        </select>
        {!usable.length && <small>You need a feature that calls a function and asks the player for a value. Make one in the Explorer: press Feature on a function and tick "Ask the player".</small>}
      </label>
      {inputs.length > 1 && (
        <label className="field"><span>Which value does the item fill in?</span>
          <select className="select" value={it.input ?? 0} onChange={(e) => set({ input: Number(e.target.value) })}>
            {inputs.map((p, i) => <option key={i} value={i}>{p.name}</option>)}
          </select>
        </label>
      )}
      <label className="field"><span>Where does the list come from?</span>
        <select className="select" value={source.kind} onChange={(e) => {
          const kind = e.target.value as typeof source.kind;
          setLabel("");
          set({ source: kind === "typed" ? { kind, rows: typedRows(typed) } : { kind, engine: at, ref: {} } });
        }}>
          {kinds.map(([v, l]) => <option key={v} value={v}>{l}</option>)}
        </select>
      </label>
      {source.kind === "typed" ? (
        <label className="field"><span>One item per line, as Name = value</span>
          <textarea className="input piece-typed" rows={5} value={typed} placeholder={"Potion = 1\nElixir = 2"}
            onChange={(e) => { setTyped(e.target.value); set({ source: { kind: "typed", rows: typedRows(e.target.value) } }); }} />
        </label>
      ) : (
        <>
          <EngineSelect engines={engines} value={at} onChange={(id) => { setEngine(id); setLabel(""); set({ source: { kind: source.kind, engine: id, ref: {} } }); }} />
          {source.kind === "objects"
            ? <ClassPicker engine={at} label="Kind of object" onPick={(name, ref) => { setLabel(name); set({ source: { kind: "objects", engine: at, ref } }); }} />
            : <ValuePicker engine={at} label={source.kind === "game" ? "Find the list" : "Find the setting"} onPick={(name, ref) => { setLabel(name); set({ source: { kind: source.kind as "game" | "enum", engine: at, ref } }); }} />}
          {found && <p className="faint">Using {label || [source.ref.class, source.ref.field ?? source.ref.property].filter(Boolean).join(".") || "the one picked before"}.</p>}
          {source.kind === "game" && (
            <details className="more-options">
              <summary>More options</summary>
              <p className="faint">Seer guesses which part of each item is its name, value and picture. If the rows look wrong, type the names of those parts here.</p>
              {(["name", "value", "icon"] as const).map((k) => (
                <label key={k} className="field"><span>{{ name: "Name part", value: "Value part", icon: "Picture part" }[k]}</span>
                  <input className="input mono" value={source[k] ?? ""} onChange={(e) => set({ source: { ...source, [k]: e.target.value || undefined } })} />
                </label>
              ))}
            </details>
          )}
        </>
      )}
      {(source.kind === "typed" ? source.rows.length > 0 : found) && <RowsSample source={source} />}
      <Num label="Items side by side" value={it.columns ?? 3} min={1} max={4} onChange={(columns) => set({ columns })} />
    </>
  );
}

// What the game sees right now, so a wrong class shows up before the piece is added.
function Found({ groups }: { groups: NonNullable<MenuItem["groups"]> }) {
  const { t } = useStore();
  const [frame, setFrame] = useState<WorldFrame | null>(null);
  const [error, setError] = useState("");
  const key = JSON.stringify(groups.map(({ ref, health, health_max }) => ({ ref, health, health_max })));
  useEffect(() => {
    let alive = true;
    const ask = () => t.request<WorldFrame>("world.preview", { groups: JSON.parse(key) })
      .then((f) => { if (alive) { setFrame(f); setError(""); } }).catch((e) => { if (alive) setError(errText(e)); });
    ask();
    const id = setInterval(ask, 1000);
    return () => { alive = false; clearInterval(id); };
  }, [t, key]);
  if (error) return <p className="banner-inline" role="alert">{error}</p>;
  if (!frame) return <p className="faint" role="status">Looking around the game...</p>;
  const unit = frame.units_per_meter || 1;
  const away = (p: number[]) => (frame.player ? Math.round(Math.hypot(p[0] - frame.player[0], p[1] - frame.player[1], p[2] - frame.player[2]) / unit) : null);
  return (
    <div>
      <p className="faint" role="status">{frame.things.length} found in the game right now.{frame.note ? ` ${frame.note}` : ""}</p>
      <ul className="piece-rows" aria-label="Found in the game">
        {frame.things.slice(0, 12).map((x) => (
          <li key={x.key}>
            <span className="swatch" style={{ background: groups[x.group]?.color }} />
            <span className="ellipsis">{x.name}</span>
            {away(x.pos) !== null && <span className="faint">{away(x.pos)} m</span>}
          </li>
        ))}
      </ul>
    </div>
  );
}

function Groups({ it, set, aim }: { it: MenuItem; set: Set; aim: boolean }) {
  const engines = useEngines();
  const [engine, setEngine] = useState<EngineId>((it.groups?.[0]?.engine as EngineId) ?? "unity");
  const at = engines.some((e) => e.id === engine) ? engine : engines[0]?.id ?? engine;
  const groups = it.groups ?? [];
  const patch = (i: number, p: object) => set({ groups: groups.map((g, n) => (n === i ? { ...g, ...p } : g)) });
  return (
    <>
      {groups.map((g, i) => (
        <fieldset key={i} className="piece-group">
          <legend>{String(g.ref.class ?? g.label)}</legend>
          <div className="row wrap">
            <label className="field grow"><span>Name in the menu</span><input className="input" value={g.label} maxLength={40} onChange={(e) => patch(i, { label: e.target.value })} /></label>
            {!aim && <label className="field"><span>Color</span><input type="color" value={g.color} onChange={(e) => patch(i, { color: e.target.value })} /></label>}
            <button type="button" className="btn sm" aria-label={`Remove ${g.label}`} onClick={() => set({ groups: groups.filter((_, n) => n !== i) })}>Remove</button>
          </div>
          {aim && looksLikePlayer(String(g.ref.class ?? "")) && <p className="banner-inline" role="alert">Aim assist does not aim at players.</p>}
          {!aim && (
            <details className="more-options">
              <summary>More options</summary>
              <p className="faint">For a health bar, type the name of the value that holds health on this kind of thing.</p>
              <div className="row wrap">
                <label className="field"><span>Health value</span><input className="input mono" value={g.health ?? ""} onChange={(e) => patch(i, { health: e.target.value || undefined })} /></label>
                <label className="field"><span>Full health value</span><input className="input mono" value={g.health_max ?? ""} onChange={(e) => patch(i, { health_max: e.target.value || undefined })} /></label>
              </div>
            </details>
          )}
        </fieldset>
      ))}
      {groups.length < 8 && (
        <>
          <EngineSelect engines={engines} value={at} onChange={setEngine} />
          <ClassPicker engine={at} label={aim ? "What should it aim at?" : "What should it show?"}
            onPick={(name, ref) => set({ groups: [...groups, { engine: at, ref, label: name, color: COLORS[groups.length % COLORS.length] }] })} />
        </>
      )}
      {groups.length > 0 && <Found groups={groups} />}
    </>
  );
}

const sameLook = (a: LookRefs | undefined, b: LookRefs) => !!a && JSON.stringify([a.yaw, a.pitch]) === JSON.stringify([b.yaw, b.pitch]);

function AimFields({ it, set, look }: { it: MenuItem; set: Set; look?: WorldStatus["look"] }) {
  const suggestions = look?.suggestions ?? [];
  const keyboard = !AIM_KEYS.some(([v]) => v === it.key);
  // Seer's first suggestion is already chosen.
  useEffect(() => {
    if (look?.needed && !it.look && suggestions[0]) set({ look: { yaw: suggestions[0].yaw, pitch: suggestions[0].pitch } });
  }, [look]);
  return (
    <>
      <p className="faint">For single-player. It turns itself off when Seer can tell that other players are connected.</p>
      <Groups it={it} set={set} aim />
      <div className="row wrap">
        <label className="field"><span>Key</span>
          <select className="select" value={keyboard ? "keyboard" : it.key} onChange={(e) => set({ key: e.target.value === "keyboard" ? "X" : e.target.value })}>
            {AIM_KEYS.map(([v, l]) => <option key={v} value={v}>{l}</option>)}
            <option value="keyboard">A keyboard key</option>
          </select>
        </label>
        {keyboard && <div className="field"><span>Keyboard key</span><HotkeyInput value={it.key ?? ""} onChange={(key) => set({ key: key || "MouseRight" })} size="md" /></div>}
        <label className="field"><span>How the key works</span>
          <select className="select" value={it.mode ?? "hold"} onChange={(e) => set({ mode: e.target.value as "hold" | "toggle" })}>
            <option value="hold">Aims while held</option>
            <option value="toggle">Press to turn on and off</option>
          </select>
        </label>
        <label className="field"><span>Aim at</span>
          <select className="select" value={it.height ?? 0.65} onChange={(e) => set({ height: Number(e.target.value) })}>
            <option value={0.9}>Head</option><option value={0.65}>Chest</option><option value={0.5}>Middle</option>
            {![0.9, 0.65, 0.5].includes(it.height ?? 0.65) && <option value={it.height}>{Math.round((it.height ?? 0) * 100)}% of its height</option>}
          </select>
        </label>
      </div>
      {look?.needed && (
        <label className="field"><span>Which value turns your view?</span>
          <select className="select" value={suggestions.findIndex((s) => sameLook(it.look, s))} onChange={(e) => { const s = suggestions[Number(e.target.value)]; if (s) set({ look: { yaw: s.yaw, pitch: s.pitch } }); }}>
            {!suggestions.some((s) => sameLook(it.look, s)) && <option value={-1}>{it.look ? "The one already set" : "Seer found none. Load into the game and try again."}</option>}
            {suggestions.map((s, i) => <option key={i} value={i}>{s.label}{i === 0 ? " (Seer's suggestion)" : ""}</option>)}
          </select>
          <small>Games differ here. If the view does not move, try the next one.</small>
        </label>
      )}
      <details className="more-options">
        <summary>More options</summary>
        <div className="row wrap">
          <Num label="Circle size in pixels" value={it.radius ?? 120} min={10} max={2000} step={10} onChange={(radius) => set({ radius })} />
          <Num label="Smoothness (1 is instant)" value={it.smooth ?? 8} min={1} max={30} onChange={(smooth) => set({ smooth })} />
          <Num label="Distance in meters" value={it.range ?? 60} {...RANGE} onChange={(range) => set({ range })} />
        </div>
      </details>
    </>
  );
}

const SHOWS = [["box", "Box"], ["name", "Name"], ["distance", "Distance"], ["health", "Health bar"], ["line", "Line from your screen to it"]] as const;

export function PieceDialog({ item, adding, items, feats, defs, world, onSave, onClose }: {
  item: MenuItem | null; adding: boolean; items: MenuItem[]; feats: FeatureView[]; defs: FeatureDef[]; world: WorldStatus | null;
  onSave: (it: MenuItem) => void; onClose: () => void;
}) {
  const [it, setIt] = useState<MenuItem | null>(item);
  useEffect(() => setIt(item), [item]);
  const set: Set = (patch) => setIt((x) => (x ? { ...x, ...patch } : x));
  const label = pieceKinds.find((k) => k.type === it?.type)?.label ?? "Piece";
  const name = label === "ESP" ? label : label.toLowerCase();
  const problem = it ? pieceProblem(it, !!world?.look?.needed) : "";
  const esps = items.filter((x) => x.type === "esp");
  return (
    <Dialog open={!!item} onClose={onClose} wide title={adding ? `Add ${name}` : `Edit ${name}`}
      footer={<>
        <span className="faint grow" role="status">{problem}</span>
        <button className="btn" onClick={onClose}>Cancel</button>
        <button className="btn primary" disabled={!!problem} onClick={() => it && onSave(it)}>{adding ? "Add to page" : "Save changes"}</button>
      </>}>
      {it && (
        <>
          <label className="field"><span>Title</span><input className="input" value={it.title ?? ""} maxLength={64} onChange={(e) => set({ title: e.target.value })} /></label>
          {it.type === "grid" && <GridFields it={it} set={set} feats={feats} defs={defs} />}
          {it.type === "spots" && <p>Players get a button that saves where they stand, a list of saved places to jump to, and Back to return to the last spot. Places are saved for each map, on the player's own PC.</p>}
          {it.type === "esp" && (
            <>
              <p className="faint"><Term k="esp">ESP</Term> draws over the game where things are. Pick what to show.</p>
              <Groups it={it} set={set} aim={false} />
              <div className="row wrap" role="group" aria-label="What to draw">
                {SHOWS.map(([k, l]) => (
                  <label key={k} className="item-check"><input type="checkbox" checked={!!it.show?.[k]} onChange={(e) => set({ show: { ...it.show!, [k]: e.target.checked } })} /> {l}</label>
                ))}
              </div>
              <Num label="Show things within (meters)" value={it.range ?? 100} {...RANGE} onChange={(range) => set({ range })} />
            </>
          )}
          {it.type === "radar" && (
            <>
              <p className="faint">A <Term k="radar">radar</Term> shows the same things as ESP, on a small round map.</p>
              <label className="field"><span>Which ESP piece?</span>
                <select className="select" value={it.esp ?? ""} onChange={(e) => set({ esp: e.target.value })}>
                  {!esps.some((x) => x.id === it.esp) && <option value={it.esp ?? ""}>{esps.length ? "Pick one" : "No ESP piece yet"}</option>}
                  {esps.map((x) => <option key={x.id} value={x.id}>{x.title || "ESP"}</option>)}
                </select>
              </label>
              <div className="row wrap">
                <label className="field"><span>Corner of the screen</span>
                  <select className="select" value={it.corner ?? "tr"} onChange={(e) => set({ corner: e.target.value as MenuItem["corner"] })}>
                    <option value="tl">Top left</option><option value="tr">Top right</option><option value="bl">Bottom left</option><option value="br">Bottom right</option>
                  </select>
                </label>
                <Num label="Size in pixels" value={it.size ?? 160} min={80} max={320} step={10} onChange={(size) => set({ size })} />
                <Num label="Meters from middle to edge" value={it.range ?? 50} {...RANGE} onChange={(range) => set({ range })} />
              </div>
            </>
          )}
          {it.type === "aim" && <AimFields it={it} set={set} look={world?.look} />}
        </>
      )}
    </Dialog>
  );
}
