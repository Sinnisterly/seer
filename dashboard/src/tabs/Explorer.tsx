// Live Explorer: pick an engine, browse its objects, edit values, call methods,
// then pin what you found or save it as a feature.
import { useCallback, useEffect, useState } from "react";
import type { ClassRow, EngineId, SearchReply, ShapeReply, ShapeRow, SearchResult, TypesStatus, UsedRow } from "../protocol";
import { useStore } from "../lib/store";
import { type Picked } from "../lib/refs";
import { classRef, followList, pickFunction, kindOf, type ClassRef, type SearchKind, type UsedTarget } from "../lib/usedby";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";
import { Empty, Seg } from "../ui/controls";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";
import { inspectorParams } from "./CallDialog";
import { FeatureDialog, PinDialog } from "./dialogs";
import { UsedByDialog } from "./UsedByDialog";
import { CodeDialog, type CodeTarget } from "./CodeDialog";
import { WatchDialog } from "./Trace";
import { ShapePanel, shapePick } from "./ShapePanel";
import { ShapeSwitches, defaultFilters, type ShapeFilters } from "./ShapeSwitches";
import { emptyShape } from "../lib/shape";
import { Inspector } from "./explorer/Inspector";
import type { FieldLimit } from "./Fields";
import { NativeTools, type Tool } from "./explorer/Native";
import { Tree } from "./explorer/Tree";

const engineLabel: Record<EngineId, string> = { unity: "Unity", dotnet: "C#", unreal: "Unreal", godot: "Godot", native: "Native" };
const engineTip: Record<EngineId, string> = {
  unity: "Scenes, GameObjects and components through Mono or IL2CPP",
  dotnet: "The game's C# code through .NET. In Godot C# games: the scene tree with each node's script fields",
  unreal: "UObjects from GObjects, with properties and functions",
  godot: "The scene tree, with each node's script variables, properties and methods",
  native: "Modules, targets, structs and raw memory",
};

type ClassLine = ClassRow & { pick?: ShapeRow };
type Filtered = { filters: ShapeFilters; setFilters: (v: ShapeFilters) => void };

function ClassesDialog({ engine, open, onClose, onOpen, onPick, filters, setFilters }: { engine: EngineId; open: boolean; onClose: () => void; onOpen: (id: string, name: string) => void; onPick: (r: SearchResult) => void } & Filtered) {
  const { t } = useStore();
  const [q, setQ] = useState("");
  const [rows, setRows] = useState<ClassLine[] | null>(null);
  const [note, setNote] = useState("");
  const [list, setList] = useState<TypesStatus | null>(null);
  const [refresh, setRefresh] = useState(0);
  const live = filters.liveOnly && !filters.liveNote;
  // With a switch on, the rows come from the whole-game list. Both off: the plain class list, as before.
  const filtered = engine !== "native" && (filters.hideEmpty || live);
  useEffect(() => {
    setList(null);
    if (!open || !filtered) { setRefresh(0); return; }
    return followList(t, engine, refresh > 0, setList, () => setList(null));
  }, [t, engine, open, filtered, refresh]);
  const listReady = list?.state === "ready";
  useEffect(() => {
    if (!open) return;
    let alive = true;
    const plain = () => t.request<{ classes: ClassRow[] }>("explorer.classes", { engine, filter: q }).then((r) => { if (alive) { setRows(r.classes); setNote(""); } });
    const id = setTimeout(() => {
      const found = !filtered ? plain() : t.request<ShapeReply>("explorer.shape", { engine, name: q, hide_empty: filters.hideEmpty, live, game_only: false, limit: 500, classes: true })
        .then((r) => {
          if (!alive) return;
          if (r.live_note) setFilters({ ...filters, liveOnly: false, liveNote: r.live_note });
          // No whole-game list yet: show the plain one until it has been read.
          if (r.list && r.list.state !== "ready") return plain();
          setRows(r.results.map((x) => ({ id: `${x.type.module}:${x.type.full}`, name: x.title, ns: x.type.ns ?? "", assembly: x.type.module ?? "", pick: x })));
          setNote(r.note || (r.partial ? "Showing the first matches. Type more to narrow it down." : ""));
        })
        .catch(plain); // an older runtime
      found.catch(() => { if (alive) setRows([]); });
    }, 180);
    return () => { alive = false; clearTimeout(id); };
  }, [t, engine, q, open, filtered, filters.hideEmpty, live, listReady]);
  const pick = (c: ClassLine) => { if (c.pick) onPick(shapePick(c.pick)); else onOpen(c.id, c.name); onClose(); };
  return (
    <Dialog open={open} onClose={onClose} wide title={<span className="row"><Icon name="code" size={18} /> Find a class</span>}>
      <label className="search">
        <Icon name="search" size={14} />
        <span className="sr-only">Class name</span>
        <input className="input" autoFocus placeholder="Type part of a class name" value={q} onChange={(e) => setQ(e.target.value)} />
      </label>
      {engine !== "native" && <ShapeSwitches value={filters} onChange={setFilters} />}
      {list && !listReady && <ListLine list={list} onRefresh={() => setRefresh((n) => n + 1)} />}
      {note && <p className="faint" style={{ margin: 0 }}>{note}</p>}
      <div style={{ maxHeight: 380, overflow: "auto" }}>
        {rows === null ? <div className="skeleton" style={{ height: 120 }} /> : rows.length === 0 ? <Empty icon="search" title="No class found" /> : (
          <table className="table">
            <thead><tr><th>Class</th><th>Namespace</th><th>Assembly</th></tr></thead>
            <tbody>
              {rows.map((c) => (
                <tr key={c.id} style={{ cursor: "pointer" }} tabIndex={0} onClick={() => pick(c)} onKeyDown={(e) => { if (e.key === "Enter") pick(c); }}>
                  <td style={{ fontWeight: 600 }}>{c.name}{!!c.pick?.live && <span className="faint" style={{ fontWeight: 400 }}> {num(c.pick.live)} in use</span>}</td>
                  <td className="num muted">{c.ns || "-"}</td>
                  <td className="muted">{c.assembly || "-"}</td>
                </tr>
              ))}
            </tbody>
          </table>
        )}
      </div>
    </Dialog>
  );
}

const groupTitle: Record<SearchResult["group"], string> = { object: "Things in the game", class: "Classes", member: "Values and functions" };
const groupTip: Record<SearchResult["group"], string> = {
  object: "Live objects you can open and change",
  class: "Types the game is built from. Open one to see its static values and members.",
  member: "A value or function by name. Opens the class it belongs to.",
};
const chips: { value: SearchKind | "all"; label: string }[] = [
  { value: "all", label: "Everything" }, { value: "value", label: "Values" }, { value: "function", label: "Functions" },
  { value: "type", label: "Classes" }, { value: "object", label: "Things in the game" },
];

// Values first (what a feature is made from), then methods. Keeps the bridge's order otherwise.
const kindRank: Record<string, number> = { field: 0, property: 1, method: 2 };
const rank = (rows: SearchResult[]) => rows.map((r, i) => ({ r, i })).sort((a, b) => (kindRank[a.r.kind] ?? 1) - (kindRank[b.r.kind] ?? 1) || a.i - b.i).map((x) => x.r);
const num = (n: number) => n.toLocaleString("en-US");

export function ListLine({ list, onRefresh }: { list: TypesStatus; onRefresh: () => void }) {
  const again = <button className="btn ghost sm" onClick={onRefresh}><Icon name="refresh" size={12} /> Refresh list</button>;
  return (
    <div className="row wrap faint" style={{ gap: 6 }}>
      <span role="status">
        {list.state === "building" ? `Reading the whole game. Search covers everything when this is done. ${num(list.count)} read so far.`
          : list.state === "ready" ? `Searching the whole game: ${num(list.count)} types.`
          : list.state === "failed" ? "Seer could not read the whole game, so search covers only part of it."
          : "Search covers only part of this game."}
        {list.note && ` ${list.note}`}
      </span>
      {list.state !== "building" && again}
    </div>
  );
}

// Arrow keys move between the box and the rows. Enter and Escape are the browser's.
function arrows(e: React.KeyboardEvent<HTMLElement>) {
  if (e.key !== "ArrowDown" && e.key !== "ArrowUp") return;
  const all = [...e.currentTarget.querySelectorAll<HTMLElement>("input, .search-hit")];
  const at = all.indexOf(e.target as HTMLElement);
  if (at < 0) return;
  e.preventDefault();
  all[Math.max(0, Math.min(all.length - 1, at + (e.key === "ArrowDown" ? 1 : -1)))].focus();
}

function SearchDialog({ engine, open, onClose, onOpen, onCode, onWatch, filters, setFilters }: { engine: EngineId; open: boolean; onClose: () => void; onOpen: (r: SearchResult) => void; onCode: (r: SearchResult) => void; onWatch: (r: SearchResult) => void } & Filtered) {
  const { t } = useStore();
  const [q, setQ] = useState("");
  const [kind, setKind] = useState<SearchKind | "all">("all");
  const [reply, setReply] = useState<SearchReply | null>(null);
  const [err, setErr] = useState("");
  const [all, setAll] = useState<Record<string, boolean>>({});
  const [list, setList] = useState<TypesStatus | null>(null);
  const [refresh, setRefresh] = useState(0);
  const [byShape, setByShape] = useState(false);
  const [shape, setShape] = useState(emptyShape);
  useEffect(() => setShape(emptyShape), [engine]);
  useEffect(() => {
    setList(null);
    if (!open) { setRefresh(0); return; }
    // No list on this game or an older runtime: search as before, with no line about it.
    return followList(t, engine, refresh > 0, setList, () => setList(null));
  }, [t, engine, open, refresh]);
  const listReady = list?.state === "ready";
  const asked = q.trim();
  const short = asked.replace(/^type:\s*/i, "").length < 2;
  useEffect(() => {
    if (!open) return;
    setAll({});
    if (short) { setReply(null); setErr(""); return; }
    let alive = true;
    const id = setTimeout(() => {
      t.request<SearchReply>("explorer.search", { engine, query: asked, limit: 200, ...(kind === "all" ? {} : { kinds: [kind] }) })
        .then((r) => { if (alive) { setReply(r); setErr(""); } })
        .catch((e) => { if (alive) { setReply({ results: [] }); setErr(e instanceof Error ? e.message : String(e)); } });
    }, 220);
    return () => { alive = false; clearTimeout(id); };
    // listReady: searches again, quietly, once the whole game has been read.
  }, [t, engine, asked, short, kind, open, listReady]);
  // Fields and classes first: they are what a feature is made from. Objects
  // often repeat (one per enemy), so they come last.
  const results = (reply?.results ?? []).filter((r) => kind === "all" || kindOf(r) === kind);
  const groups = (["member", "class", "object"] as const).map((g) => ({ g, rows: rank(results.filter((r) => r.group === g)) })).filter((x) => x.rows.length);
  const more = (reply?.more?.class ?? 0) + (reply?.more?.member ?? 0);
  const pick = (r: SearchResult) => { onOpen(r); onClose(); };
  return (
    <Dialog open={open} onClose={onClose} wide title={<span className="row"><Icon name="search" size={18} /> {byShape ? "Find by shape" : "Search the game"}</span>}>
      {byShape ? (
        <div className="col" style={{ gap: 8 }}>
          <button type="button" className="btn ghost sm" style={{ alignSelf: "flex-start" }} onClick={() => setByShape(false)}>Back to search</button>
          {list && !listReady && <ListLine list={list} onRefresh={() => setRefresh((n) => n + 1)} />}
          <ShapePanel engine={engine} form={shape} setForm={setShape} filters={filters} setFilters={setFilters} listReady={listReady} onPick={pick} />
        </div>
      ) : (
      <div className="col" style={{ gap: 8 }} onKeyDown={arrows}>
        <label className="search">
          <Icon name="search" size={14} />
          <span className="sr-only">Search for</span>
          <input className="input" autoFocus placeholder="health, gold, player, speed..." value={q} onChange={(e) => setQ(e.target.value)} />
        </label>
        <div className="row wrap" style={{ gap: 6 }} role="group" aria-label="Show only">
          {chips.map((c) => <button key={c.value} className={`chip ${kind === c.value ? "on" : ""}`} aria-pressed={kind === c.value} onClick={() => setKind(c.value)}>{kind === c.value && <Icon name="check" size={11} />} {c.label}</button>)}
        </div>
        <p className="faint" style={{ margin: 0 }}>Try a plain word for what you want to change. To find values of one type, write <span className="mono">type:</span> first, like <span className="mono">type: float</span>.</p>
        {engine !== "native" && <button type="button" className="btn sm" style={{ alignSelf: "flex-start" }} onClick={() => setByShape(true)}><Icon name="code" size={12} /> Find by shape</button>}
        {list && <ListLine list={list} onRefresh={() => setRefresh((n) => n + 1)} />}
        <div style={{ maxHeight: 360, overflow: "auto" }} aria-live="polite">
          {short ? null : reply === null ? <div className="skeleton" style={{ height: 120 }} /> : err ? <Empty icon="alert" title="Search failed">{err}</Empty> : groups.length === 0 ? (
            <Empty icon="search" title="Nothing found">{reply.note || "Try a shorter word, or use Discover for a list of likely things to change."}</Empty>
          ) : (
            <>
              {reply.note && <p className="faint">{reply.note}</p>}
              {groups.map(({ g, rows }) => (
                <section key={g} className="search-group">
                  <h4><Tip content={groupTip[g]}><span tabIndex={0}>{groupTitle[g]}</span></Tip> <span className="faint">{rows.length}</span></h4>
                  <ul>
                    {rows.slice(0, all[g] ? 200 : 8).map((r, i) => (
                      <li key={`${r.id ?? r.type?.full}:${r.member ?? ""}:${i}`} className="used-row">
                        <Tip content={<>{r.title}{r.subtitle && <><br /><span className="mono">{r.subtitle}</span></>}</>}>
                          <button className="search-hit" onClick={() => pick(r)}>
                            <span className="search-kind">{r.kind}</span>
                            <span className="grow">
                              <strong>{r.title}</strong>
                              {r.subtitle && <small className="mono">{r.subtitle}</small>}
                            </span>
                            <Icon name="chevron" size={14} />
                          </button>
                        </Tip>
                        {r.kind === "method" && engine !== "native" && classRef(r) && <button className="btn ghost sm" aria-label={`Code: ${r.title}`} onClick={() => onCode(r)}>Code</button>}
                        {r.kind === "method" && engine !== "native" && classRef(r) && <button className="btn ghost sm" aria-label={`Watch calls: ${r.title}`} onClick={() => onWatch(r)}>Watch calls</button>}
                      </li>
                    ))}
                  </ul>
                  {rows.length > 8 && !all[g] && <button className="btn ghost sm" onClick={() => setAll((x) => ({ ...x, [g]: true }))}>Show all {rows.length}</button>}
                </section>
              ))}
              {more > 0 ? <p className="faint">{num(more)} more matches are not shown. Type more to narrow it down.</p>
                : reply.partial && <p className="faint">Showing the first matches. Type more to narrow it down.</p>}
            </>
          )}
        </div>
      </div>
      )}
    </Dialog>
  );
}

export type Jump = { engine: EngineId; id: string; name: string; member?: string; n: number };

// initial and searchSignal are one-time requests: onUsed clears them so coming back does not repeat them.
export function Explorer({ initial, searchSignal = 0, onUsed, onFindValue }: {
  initial?: Jump | null; searchSignal?: number; onUsed: (which: "jump" | "search") => void; onFindValue?: (limit: FieldLimit) => void;
}) {
  const { t, hello } = useStore();
  const toast = useToast();
  const engines = (hello?.engines ?? []).map((e) => e.id);
  const list: EngineId[] = (["unity", "dotnet", "unreal", "godot", "native"] as EngineId[]).filter((e) => e === "native" || engines.includes(e));
  const [engine, setEngine] = useState<EngineId>(() => (sessionStorage.getItem("seer.engine") as EngineId) || list[0] || "native");
  const [history, setHistory] = useState<{ id: string; name: string }[]>([]);
  const [reloadKey, setReloadKey] = useState(0);
  const [classes, setClasses] = useState(false);
  const [filters, setFilters] = useState(defaultFilters);
  // Whether a game can tell what is in use is a fact about the engine.
  useEffect(() => setFilters((f) => ({ ...f, liveNote: "" })), [engine]);
  const [search, setSearch] = useState(false);
  const [highlight, setHighlight] = useState<string | undefined>();
  useEffect(() => { if (searchSignal) { setSearch(true); onUsed("search"); } }, [searchSignal, onUsed]);
  const [feature, setFeature] = useState<Picked | null>(null);
  const [pin, setPin] = useState<Picked | null>(null);
  const [usedBy, setUsedBy] = useState<UsedTarget | null>(null);
  const [code, setCode] = useState<CodeTarget | null>(null);
  const [calls, setCalls] = useState<CodeTarget | null>(null);
  const [tool, setTool] = useState<Tool>("memory");
  const [expr, setExpr] = useState("[[ExampleGame.exe+0xC030]+0x8]");
  const [nativeView, setNativeView] = useState<"inspect" | "tools">("tools");

  useEffect(() => {
    if (!list.includes(engine)) setEngine(list[0] ?? "native");
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [hello]);
  useEffect(() => {
    sessionStorage.setItem("seer.engine", engine);
    setHistory([]);
  }, [engine]);
  useEffect(() => {
    if (hello?.exe) setExpr((e) => e.replace("ExampleGame.exe", hello.exe));
  }, [hello?.exe]);

  // A class member opens on the live object it belongs to (Player.m_godMode opens your player),
  // with that row highlighted. Falls back to the class when nothing is loaded yet.
  // A row from the whole-game list has a type and no id: locate turns it into one.
  const goTo = useCallback(async (eng: EngineId, cls: ClassRef, name: string, member?: string) => {
    let target = "id" in cls ? { id: cls.id, name } : null;
    if (member || !target) {
      try {
        const r = await t.request<{ id: string; name: string; live: boolean; note?: string }>("explorer.locate", { engine: eng, ...cls, ...(member ? { member } : {}) });
        target = { id: r.id, name: r.name || name };
        if (r.note) toast("info", "Showing the class", r.note);
      } catch (e) {
        toast("warn", target ? "Showing the class" : "Could not open it", e instanceof Error ? e.message : String(e));
      }
    }
    if (!target) return;
    const to = target;
    setHighlight(member);
    setTimeout(() => { setHistory([to]); if (eng === "native") setNativeView("inspect"); }, 0);
  }, [t, toast]);

  // Opened from another page (Discover): jump straight to it.
  useEffect(() => {
    if (!initial) return;
    setEngine(initial.engine);
    goTo(initial.engine, { id: initial.id }, initial.name, initial.member);
    onUsed("jump");
  }, [initial, goTo, onUsed]);

  // / opens the search here. Ctrl+K works on every page (App.tsx).
  useEffect(() => {
    const k = (e: KeyboardEvent) => {
      const typing = e.target instanceof HTMLElement && /^(INPUT|TEXTAREA|SELECT)$/.test(e.target.tagName);
      if (e.key === "/" && !typing) { e.preventDefault(); setSearch(true); }
    };
    window.addEventListener("keydown", k);
    return () => window.removeEventListener("keydown", k);
  }, []);

  // A class row or a search row: by id when it has one, else the game looks it up by type.
  const openRow = (r: SearchResult) => {
    const ref = classRef(r);
    if (!ref) return;
    if (r.group !== "member" && "id" in ref) { setHighlight(undefined); open(ref.id, r.title, true); }
    else goTo(engine, ref, r.title, r.member);
  };

  const current = history[history.length - 1];
  const open = (id: string, name: string, reset = false) => {
    setHistory((h) => (reset ? [{ id, name }] : h.some((x) => x.id === id) ? h.slice(0, h.findIndex((x) => x.id === id) + 1) : [...h, { id, name }]));
    if (engine === "native") setNativeView("inspect");
  };

  const watch = async (p: Picked) => {
    try {
      const isNative = p.engine === "native";
      await t.request("watches.add", isNative ? { label: p.label, expr: refExpr(p), type: p.valueType } : { label: p.label, type: p.valueType, engineRef: p.ref });
      toast("success", `Watching ${p.label}`, "See it on the Offsets & Log page.");
    } catch (e) {
      toast("error", "Could not add the watch", e instanceof Error ? e.message : String(e));
    }
  };

  const openUsed = (eng: string, r: UsedRow) => {
    const ref = classRef(r);
    if (!ref) return;
    setUsedBy(null);
    // A native row is a code address: show it in the Code tool.
    if (eng === "native" && "id" in ref) { setExpr(ref.id); setTool("code"); setNativeView("tools"); return; }
    goTo(eng as EngineId, ref, r.title, r.member);
  };

  const featureFrom = async (eng: string, r: UsedRow) => {
    try {
      const { picked, params } = await pickFunction(t, eng as EngineId, classRef(r)!, r.member!);
      setFeature(Object.assign({}, picked, { params: inspectorParams(params ?? 0) }));
    } catch (e) {
      toast("error", "Cannot make a feature from this", e instanceof Error ? e.message : String(e));
    }
  };

  const viewSeg = (
    <Seg
      label="Native view"
      value={nativeView}
      onChange={setNativeView}
      options={[
        { value: "tools", label: <><Icon name="memory" size={13} /> Memory tools</> },
        { value: "inspect", label: <><Icon name="eye" size={13} /> Inspector</>, disabled: !current },
      ]}
    />
  );

  return (
    <div className="page fill">
      <div className="page-head">
        <div className="grow">
          <h1>Explorer</h1>
          <p>Browse the running game, change values, then pin or save what works. Not sure where to look? Use Search or start on Discover.</p>
        </div>
        <Seg<EngineId>
          label="Engine"
          value={engine}
          onChange={setEngine}
          options={list.map((e) => ({ value: e, label: engineLabel[e], tip: engineTip[e] }))}
        />
        <button className="search-trigger" onClick={() => setSearch(true)} aria-keyshortcuts="Control+K">
          <Icon name="search" size={15} />
          <span className="grow">Search the game: health, gold, player...</span>
          <kbd>Ctrl K</kbd>
        </button>
        <Tip content="Browse every class the engine knows">
          <button className="btn" onClick={() => setClasses(true)}><Icon name="code" size={14} /> Classes</button>
        </Tip>
        <Tip content="Reload the tree">
          <button className="btn icon" aria-label="Reload the tree" onClick={() => setReloadKey((k) => k + 1)}><Icon name="refresh" size={15} /></button>
        </Tip>
      </div>
      <div className="explorer">
        <Tree engine={engine} selected={current?.id ?? ""} onSelect={(id, name) => { setHighlight(undefined); open(id, name, true); }} reloadKey={reloadKey} />
        <div className="pane card" style={{ overflow: "hidden" }}>
          {engine === "native" && nativeView === "inspect" && (
            <div className="row" style={{ padding: "8px 12px 0" }}>
              {viewSeg}
            </div>
          )}
          <div className="inspector">
            {engine === "native" && nativeView === "tools" ? (
              <NativeTools lead={viewSeg} tool={tool} setTool={setTool} expr={expr} setExpr={setExpr} onFeature={setFeature} onPin={setPin} onWatch={watch} onUsedBy={setUsedBy} />
            ) : current ? (
              <Inspector
                onFindValue={onFindValue}
                key={engine + current.id}
                engine={engine}
                id={current.id}
                history={history}
                onBack={(i) => setHistory((h) => h.slice(0, i + 1))}
                onOpen={(id, name) => open(id, name)}
                onFeature={setFeature}
                onPin={setPin}
                onWatch={watch}
                onUsedBy={setUsedBy}
                onCode={setCode}
                onWatchCalls={setCalls}
                highlight={highlight}
              />
            ) : (
              <Empty icon="explorer" title="Pick something on the left">
                Select a node to see its values. Change a value, test it in game, then use <Icon name="pin" size={12} /> to pin it or <Icon name="features" size={12} /> to save it as a feature.
              </Empty>
            )}
          </div>
        </div>
      </div>
      <SearchDialog engine={engine} open={search} onClose={() => setSearch(false)}
        onCode={(r) => setCode({ engine, name: r.title, on: classRef(r)!, member: r.member, isFunction: true })}
        onWatch={(r) => setCalls({ engine, name: r.title, on: classRef(r)!, member: r.member })}
        onOpen={openRow} filters={filters} setFilters={setFilters} />
      <ClassesDialog engine={engine} open={classes} onClose={() => setClasses(false)} onOpen={(id, name) => open(id, name, true)} onPick={openRow} filters={filters} setFilters={setFilters} />
      <FeatureDialog picked={feature} onClose={() => setFeature(null)} />
      <UsedByDialog target={usedBy} onClose={() => setUsedBy(null)} onOpen={openUsed} onFeature={featureFrom}
        onCode={(eng, r) => setCode({ engine: eng, name: r.title, on: classRef(r)!, member: r.member, isFunction: true })}
        onWatch={(eng, r) => setCalls({ engine: eng, name: r.title, on: classRef(r)!, member: r.member })} />
      <CodeDialog target={code} onClose={() => setCode(null)} />
      <WatchDialog target={calls} onClose={() => setCalls(null)} />
      <PinDialog picked={pin} onClose={() => setPin(null)} />
    </div>
  );
}

// Back from a native ref to an expression the watch evaluator understands.
function refExpr(p: Picked): string {
  const r = p.ref;
  let base = r.type === "module" ? `${r.module}+${r.rva}` : r.type === "target" ? String(r.name) : String(r.address);
  const offs = (r.offsets as string[] | undefined) ?? [];
  for (const o of offs) base = `[${base}]+${o}`;
  return base;
}
