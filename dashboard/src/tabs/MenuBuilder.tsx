// Menu Builder: lay out an in-game menu from your features, choose how it looks, see it
// in a preview drawn like the game's, then send it to the game.
import { useCallback, useEffect, useId, useLayoutEffect, useMemo, useRef, useState } from "react";
import type { FeatureDef, FeatureView, Hint, MenuItem, MenuItemType, MenuLayout, MenuStatus, OpenMode, OpenResult, ResolvedMenu, UndoInfo, WorldStatus } from "../protocol";
import { indented, dragItem, moveItem, resolve, stylesFor } from "../lib/menu";
import { MenuPreview } from "./MenuPreview";
import { PieceDialog } from "./PieceDialog";
import { Scripts } from "./Scripts";
import { isPiece, newPiece, shortId, pieceKinds, withPlayerState, worldBlock, type PieceType } from "../lib/pieces";
import { MenuLookEditor, Upload, useSavedFiles, type SavedFiles } from "./MenuLookEditor";
import { usedFiles, useMenuFiles } from "../lib/menuFiles";
import { MENU_ICONS, svgPath } from "../lib/menuIcons";
import { useEvent, useLoad, useStore } from "../lib/store";
import { Icon } from "../ui/Icon";
import { Dialog } from "../ui/Dialog";
import { Empty, HotkeyInput, IconBtn, Kbd, Seg } from "../ui/controls";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";
import { ShareDialog } from "./ShareDialog";
import { OpenDialog } from "./OpenDialog";

const newItem: Partial<Record<MenuItemType, Partial<MenuItem>>> = {
  header: { text: "Heading" }, text: { text: "Some text" }, section: { text: "Section", folded: false }, subtab: { text: "Page" }, reset: { text: "Reset to defaults" },
};

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

// Items and tabs get a key that lives only in this page, so reordering moves
// the existing rows instead of rebuilding them.
interface EItem extends MenuItem { k: number }
interface ETab { k: number; name: string; icon?: string; items: EItem[] }
let seq = 1;
const withKeys = (l: MenuLayout): ETab[] => l.tabs.map((t) => ({ k: seq++, name: t.name, icon: t.icon, items: t.items.map((i) => ({ ...i, k: seq++ })) }));
const strip = (tabs: ETab[]) => tabs.map((t) => ({ name: t.name, icon: t.icon, items: t.items.map(({ k: _k, ...i }) => i) }));

const itemKinds: { type: MenuItemType; label: string; tip: string }[] = [
  { type: "feature", label: "Feature", tip: "One of your features: a checkbox, a slider or a button" },
  { type: "all-features", label: "All features", tip: "Every feature you have, grouped. New ones show up on their own." },
  { type: "header", label: "Heading", tip: "A bold title" },
  { type: "text", label: "Text", tip: "A line of plain text" },
  { type: "separator", label: "Line", tip: "A thin divider" },
  { type: "section", label: "Section", tip: "A titled group that players can fold. The rows below it belong to it." },
  { type: "subtab", label: "Subtab", tip: "A page inside this tab. Rows above the first subtab show on every page." },
  { type: "reset", label: "Reset", tip: "A button that puts the menu's values back to what you set. Players click it twice." },
];

// Two tabs with one name look the same, so a new tab takes the next free number.
export function newTabName(names: string[]) {
  let n = names.length + 1;
  while (names.includes(`Tab ${n}`)) n++;
  return `Tab ${n}`;
}

// Unsaved edits, kept while another section is open. The page unmounts this one.
// Stays registered while a draft exists, on whatever page the user is.
const warnUnsaved = (e: BeforeUnloadEvent) => { e.preventDefault(); e.returnValue = ""; };
const drafts = new WeakMap<object, { layout: MenuLayout; tabs: ETab[]; tab: number }>();

// A page's icon: none, a built-in one, or the user's own picture.
function IconPicker({ value, saved, onChange }: { value: string; saved: SavedFiles; onChange: (icon: string) => void }) {
  const images = saved.files.filter((f) => f.kind === "image");
  const choice = (icon: string, label: string, body: React.ReactNode) => (
    <button key={icon} type="button" className="icon-choice" aria-pressed={value === icon} aria-label={label} title={label} onClick={() => onChange(icon)}>{body}</button>
  );
  return (
    <details className="icon-picker">
      <summary>Page icon: {value.startsWith("file:") ? value.slice(5) : value || "none"}</summary>
      <div className="icon-grid" role="group" aria-label="Page icon">
        {choice("", "No icon", "None")}
        {Object.entries(MENU_ICONS).map(([name, d]) => choice(name, name, (
          <svg viewBox="0 0 24 24" width="20" height="20" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true"><path d={svgPath(d)} /></svg>
        )))}
      </div>
      <div className="row wrap">
        {images.length > 0 && (
          <select className="select sm" aria-label="Saved picture for the icon" value={value.startsWith("file:") ? value : ""} onChange={(e) => onChange(e.target.value)}>
            <option value="">A saved picture...</option>
            {images.map((f) => <option key={f.name} value={`file:${f.name}`}>{f.name}</option>)}
          </select>
        )}
        <Upload label="Upload your own" accept="image/*" onFile={(f) => saved.add(f, "icon", (name) => onChange(`file:${name}`))} />
      </div>
    </details>
  );
}

// One line for each row of the menu. Its settings and Remove are inside it.
export function BuilderRow({ it, indent, open, onToggle, feats, defs, blocked, set, onEdit, up, down, onMove, onDrag, onDrop, onRemove }: {
  it: MenuItem & { k: number }; indent?: boolean; open: boolean; onToggle: () => void; feats: FeatureView[]; defs: FeatureDef[]; blocked: string;
  set: (patch: Partial<MenuItem>) => void; onEdit: () => void; up: boolean; down: boolean; onMove: (dir: -1 | 1, focus: "row" | "up" | "down") => void;
  onDrag: () => void; onDrop: () => void; onRemove: (said: string) => void;
}) {
  const kind = [...itemKinds, ...pieceKinds].find((x) => x.type === it.type)?.label ?? it.type;
  const feat = it.type === "feature" ? feats.find((f) => f.id === it.id) : undefined;
  const styles = feat ? stylesFor(feat, !!defs.find((d) => d.id === feat.id)?.choices?.length) : [];
  const marker = it.type === "section" || it.type === "subtab";
  const named = it.type === "text" || it.type === "header" || marker || it.type === "reset";
  const name = it.type === "feature" ? feat?.name ?? (it.id ? `${it.id} (deleted)` : "Pick a feature")
    : isPiece(it.type) ? it.title || kind
    : it.type === "all-features" ? `${feats.length} features`
    : it.text ?? "";
  return (
    <li className={`item-row${indent ? " indent" : ""}${marker ? " marker" : ""}`} onDragOver={(e) => { if (e.dataTransfer.types.includes(ROW)) e.preventDefault(); }}
      onDrop={(e) => { if (e.dataTransfer.types.includes(ROW)) { e.preventDefault(); onDrop(); } }}>
      <button type="button" className="item-head" draggable data-focus={`${it.k}-row`} aria-expanded={open} onClick={onToggle}
        onDragStart={(e) => { e.dataTransfer.setData(ROW, String(it.k)); e.dataTransfer.effectAllowed = "move"; onDrag(); }}
        onKeyDown={(e) => { if (e.altKey && (e.key === "ArrowUp" || e.key === "ArrowDown")) { e.preventDefault(); onMove(e.key === "ArrowUp" ? -1 : 1, "row"); } }}>
        <span className="item-kind">{kind}</span>
        <span className="grow ellipsis">{name}</span>
        <span className="faint" aria-hidden="true">{open ? "\u25BE" : "\u25B8"}</span>
      </button>
      {open && (
        <div className="item-more">
          {it.type === "feature" && (
            <label className="grow"><span>Feature</span>
              <select className="select sm grow" value={it.id ?? ""} onChange={(e) => {
                const next = feats.find((f) => f.id === e.target.value);
                // A style the new feature cannot use goes back to the usual one.
                set({ id: e.target.value, style: next && stylesFor(next).some((s) => s.value === it.style) ? it.style : undefined });
              }}>
                <option value="">Pick a feature</option>
                {feats.map((f) => <option key={f.id} value={f.id}>{f.name}</option>)}
                {it.id && !feats.some((f) => f.id === it.id) && <option value={it.id}>{it.id} (deleted)</option>}
              </select>
            </label>
          )}
          {named && (
            <label className="grow"><span>{it.type === "text" || it.type === "header" ? "Text" : `${kind} name`}</span>
              <input className="input sm grow" value={it.text ?? ""} maxLength={120} onChange={(e) => set({ text: e.target.value })} />
            </label>
          )}
          {it.type === "section" && <label className="item-check"><input type="checkbox" checked={!!it.folded} onChange={(e) => set({ folded: e.target.checked })} /> Starts folded</label>}
          {styles.length > 1 && (
            <label><span>Show as</span>
              <select className="select sm" value={it.style ?? ""} onChange={(e) => set({ style: e.target.value || undefined })}>
                {styles.map((s) => <option key={s.value} value={s.value}>{s.label}</option>)}
              </select>
            </label>
          )}
          {feat && (
            <label className="grow"><span>Help text</span>
              <input className="input sm grow" value={it.help ?? ""} maxLength={200} placeholder="Optional line under the row" onChange={(e) => set({ help: e.target.value })} />
            </label>
          )}
          {feat && it.style === "dropdown" && !defs.find((d) => d.id === feat.id)?.choices?.length && (
            <p className="faint">This dropdown has no choices yet, so it shows a number box. To add them, open Features, press Edit on "{feat.name}", and add choices.</p>
          )}
          {blocked && <p>Not available in this game: {blocked}</p>}
          <div className="row item-actions">
            {isPiece(it.type) && <button type="button" className="btn sm" aria-label={`Edit ${it.title || kind}`} onClick={onEdit}>Edit</button>}
            <IconBtn icon="up" tip="Move up" focusKey={`${it.k}-up`} disabled={!up} onClick={() => onMove(-1, "up")} />
            <IconBtn icon="down" tip="Move down" focusKey={`${it.k}-down`} disabled={!down} onClick={() => onMove(1, "down")} />
            <span className="grow" />
            <button type="button" className="btn sm ghost" title={marker ? "Its rows stay in the menu" : undefined}
              onClick={() => onRemove(marker ? `${kind} removed. Its rows stay in the menu.` : "Removed")}><Icon name="x" size={12} /> Remove</button>
          </div>
        </div>
      )}
    </li>
  );
}

// The one button that adds a row. A popover, so Escape and a click outside close it.
export function AddMenu({ world, onRow, onPiece }: { world: WorldStatus | null; onRow: (type: MenuItemType) => void; onPiece: (type: PieceType) => void }) {
  const id = useId();
  const button = useRef<HTMLButtonElement>(null);
  const list = useRef<HTMLDivElement>(null);
  // Below the button, or above it when there is more room there.
  const place = () => {
    const pop = list.current!, at = button.current!.getBoundingClientRect();
    const below = innerHeight - at.bottom - 12, above = at.top - 12, up = below < pop.scrollHeight && above > below;
    Object.assign(pop.style, { left: `${at.left}px`, top: up ? "auto" : `${at.bottom + 4}px`, bottom: up ? `${innerHeight - at.top + 4}px` : "auto", maxHeight: `${up ? above : below}px` });
    pop.querySelector("button")?.focus();
  };
  const entry = (label: string, add: () => void, words?: string, why?: string) => (
    // aria-disabled keeps it focusable, so the reason can be read.
    <button key={label} type="button" className="add-entry" aria-disabled={!!why} onClick={() => { if (why) return; list.current?.hidePopover(); add(); }}>
      <span>{label}</span>{(why || words) && <small>{why ? `Not available in this game: ${why}` : words}</small>}
    </button>
  );
  const row = (type: MenuItemType) => entry(itemKinds.find((k) => k.type === type)!.label, () => onRow(type));
  return (
    <>
      <button ref={button} type="button" className="btn sm add-button" popoverTarget={id}><Icon name="plus" size={12} /> Add</button>
      <div ref={list} id={id} popover="auto" className="add-list" role="group" aria-label="Add a row" onToggle={(e) => { if (e.newState === "open") place(); }}>
        {row("feature")}
        {row("all-features")}
        <h4>Ready-made pieces</h4>
        {pieceKinds.map((k) => entry(k.label, () => onPiece(k.type), k.tip, worldBlock(k.type, world)))}
        <h4>Layout</h4>
        {(["section", "subtab", "header", "text", "separator", "reset"] as const).map(row)}
      </div>
    </>
  );
}

const ROW = "application/x-seer-row";

export function MenuBuilder({ goFeatures }: { goFeatures: () => void }) {
  const { t, settings } = useStore();
  const toast = useToast();
  const [draft] = useState(() => drafts.get(t));
  const [layout, setLayout] = useState<MenuLayout | null>(draft?.layout ?? null);
  const [tabs, setTabs] = useState<ETab[]>(draft?.tabs ?? []);
  const [tab, setTab] = useState(draft?.tab ?? 0);
  const [status, setStatus] = useState<MenuStatus | null>(null);
  const [hint, setHint] = useState<Hint | null>(null);
  const [feats, setFeats] = useState<FeatureView[]>([]);
  const [defs, setDefs] = useState<FeatureDef[]>([]);
  const [dirty, setDirty] = useState(!!draft);
  const [sharing, setSharing] = useState(false);
  const [opening, setOpening] = useState<File | null>(null);
  const [dropping, setDropping] = useState(false);
  const [undo, setUndo] = useState<UndoInfo | null>(null);
  const [askUndo, setAskUndo] = useState(false);
  const [announce, setAnnounce] = useState("");
  const [view, setView] = useState<"rows" | "look">("rows");
  const [behind, setBehind] = useState<"checker" | "light" | "dark">("checker");
  const [fileVersion, setFileVersion] = useState(0);
  const saved = useSavedFiles(() => setFileVersion((v) => v + 1));
  const files = useMenuFiles(usedFiles(layout?.look, tabs), fileVersion);
  const [world, setWorld] = useState<WorldStatus | null>(null);
  const [live, setLive] = useState<ResolvedMenu | null>(null);
  // The piece being set up: k is the row being edited, or none for a new one.
  const [piece, setPiece] = useState<{ item: MenuItem; k?: number } | null>(null);
  const refocus = useRef<string | null>(null);
  const listRef = useRef<HTMLOListElement>(null);
  // The one open row of the list, and the row being dragged.
  const [openRow, setOpenRow] = useState<number | null>(null);
  const dragged = useRef<number | null>(null);

  const loadFeats = useCallback(() => t.request<{ features: FeatureView[]; defs: FeatureDef[] }>("features.list").then((r) => { setFeats(r.features); setDefs(r.defs); }).catch(() => {}), [t]);
  const loadStatus = useCallback(() => t.request<{ status: MenuStatus; hint: Hint }>("menu.status").then((r) => { setStatus(r.status); setHint(r.hint); }).catch(() => {}), [t]);
  const loadUndo = useCallback(() => t.request<{ undo?: UndoInfo | null }>("menu.get").then((r) => { setUndo(r.undo ?? null); return r.undo ?? null; }).catch(() => null), [t]);
  const loadLive = useCallback(() => t.request<{ menu: ResolvedMenu }>("menu.resolved").then((r) => setLive(r.menu)).catch(() => {}), [t]);
  const loadWorld = useCallback(() => t.request<WorldStatus>("world.status").then(setWorld).catch(() => {}), [t]);
  // A reload after a reconnect leaves unsaved edits alone.
  const unsaved = useRef(dirty);
  unsaved.current = dirty;
  useLoad(() => {
    t.request<{ layout: MenuLayout; status: MenuStatus; hint: Hint; undo?: UndoInfo | null }>("menu.get").then((r) => { setUndo(r.undo ?? null); if (!unsaved.current) { setLayout(r.layout); setTabs(withKeys(r.layout)); } setStatus(r.status); setHint(r.hint); }).catch(() => {});
    loadFeats();
    loadLive();
    loadWorld();
  }, [t, loadFeats, loadLive, loadWorld]);
  useEffect(() => {
    if (dirty && layout) { drafts.set(t, { layout, tabs, tab }); addEventListener("beforeunload", warnUnsaved); }
    else { drafts.delete(t); removeEventListener("beforeunload", warnUnsaved); }
  }, [t, dirty, layout, tabs, tab]);
  useEvent("features", () => { loadFeats(); if (undo) loadUndo(); });
  useEvent("menu", () => { loadStatus(); loadLive(); });
  useEffect(() => { const id = setInterval(loadStatus, 3000); return () => clearInterval(id); }, [loadStatus]);

  // React moves the existing row when its key moves, which can drop focus. Put
  // it back on the same button so keyboard users stay where they were.
  useLayoutEffect(() => {
    if (!refocus.current) return;
    // At the top or bottom that button turns off, so use the other one.
    const key = refocus.current;
    const other = key.endsWith("-up") ? key.replace(/-up$/, "-down") : key.replace(/-down$/, "-up");
    const find = (k: string) => listRef.current?.querySelector<HTMLButtonElement>(`[data-focus="${k}"]`);
    const el = find(key);
    (el && !el.disabled ? el : find(other))?.focus();
    refocus.current = null;
  });

  const edit = (fn: (l: MenuLayout) => MenuLayout) => { setLayout((l) => (l ? fn(l) : l)); setDirty(true); };
  const editTabs = (fn: (ts: ETab[]) => ETab[]) => { setTabs(fn); setDirty(true); };
  const ct = Math.min(tab, Math.max(0, tabs.length - 1));
  const current = tabs[ct];
  const indents = indented(current?.items ?? []);
  const setItems = (fn: (items: EItem[]) => EItem[]) => editTabs((ts) => ts.map((x, i) => (i === ct ? { ...x, items: fn(x.items) } : x)));

  const drop = (onto: number) => {
    const from = current?.items.findIndex((x) => x.k === dragged.current) ?? -1;
    dragged.current = null;
    const moved = current && from >= 0 ? dragItem(current.items, from, onto) : null;
    if (!moved) return;
    setItems(() => moved.items);
    setAnnounce(`Moved to position ${moved.to + 1} of ${moved.items.length}`);
  };
  // A new row opens, so its settings are there to fill in.
  const addRow = (item: MenuItem) => { const k = seq++; setItems((items) => [...items, { ...item, k }]); setOpenRow(k); };

  const move = (idx: number, dir: -1 | 1, focusKey: string) => {
    const moved = current && moveItem(current.items, idx, dir);
    if (!moved) return;
    refocus.current = focusKey;
    setItems(() => moved.items);
    const rows = moved.count - 1;
    setAnnounce(`Moved ${rows ? `with its ${rows} ${rows === 1 ? "row" : "rows"} ` : ""}to position ${moved.to + 1} of ${current.items.length}`);
  };

  const preview = useMemo(() => {
    const saved = live?.tabs.flatMap((x) => x.items) ?? [];
    return tabs.map((x) => ({ name: x.name, icon: x.icon, items: withPlayerState(resolve(x.items, feats, defs), saved).map((it) => {
      const why = worldBlock(it.type, world);
      return why ? { ...it, available: false, reason: `Not available: ${why}` } : it;
    }) }));
  }, [tabs, feats, defs, live, world]);
  const act = async (a: Record<string, unknown>) => {
    try {
      await t.request("menu.act", a);
      loadFeats();
      loadLive();
    } catch (e) {
      toast("error", "The game did not take it", errText(e));
    }
  };

  const save = async (send: boolean): Promise<boolean> => {
    if (!layout) return false;
    try {
      const r = await t.request<{ layout: MenuLayout; status: MenuStatus; problems?: string[] }>("menu.set", { layout: { ...layout, tabs: strip(tabs) }, send });
      setLayout(r.layout);
      setStatus(r.status);
      setDirty(false);
      if (undo) loadUndo();
      if (send) {
        if (r.status.available) toast("success", "Sent to the game", `Press ${r.layout.hotkey} in game to show or hide it.`);
        else toast("warn", "Saved, but the game cannot draw it", r.status.reason || r.status.alternative);
      } else toast("success", "Menu saved", "Saved to mod_menu.json.");
      for (const p of r.problems ?? []) toast("warn", "Fixed a problem in the menu", p);
      return true;
    } catch (e) {
      toast("error", "Could not save the menu", errText(e));
      return false;
    }
  };

  const remove = async () => {
    if (!layout) return;
    try {
      const r = await t.request<{ layout: MenuLayout; status: MenuStatus }>("menu.set", { layout: { ...layout, tabs: strip(tabs), enabled: false }, send: false });
      setLayout(r.layout);
      setStatus(r.status);
      setDirty(false);
      if (undo) loadUndo();
      toast("success", "Removed from the game", "Your menu is still saved. Press Send to game to put it back.");
    } catch (e) {
      toast("error", "Could not remove the menu", errText(e));
    }
  };

  const show = (l: MenuLayout) => { setLayout(l); setTabs(withKeys(l)); setDirty(false); };
  const opened = (r: OpenResult, mode: OpenMode) => {
    setTab(mode === "add" ? tabs.length : 0);
    show(r.layout);
    loadFeats();
    loadStatus();
    loadUndo();
  };
  const runUndo = async () => {
    setAskUndo(false);
    try {
      show((await t.request<{ layout: MenuLayout }>("menu.open.undo")).layout);
      setTab(0);
      setUndo(null);
      loadFeats();
      loadStatus();
      toast("success", "Undone", "Your menu is back the way it was before.");
    } catch (e) {
      toast("error", "Could not undo", errText(e));
    }
  };
  // Asks the game again first: the menu or a feature may have been changed since.
  const tryUndo = async () => {
    const now = await loadUndo();
    if (!now) return;
    if (now.edited || dirty) setAskUndo(true);
    else runUndo();
  };

  const openPiece = (item: MenuItem, k?: number) => { loadWorld(); setPiece({ item, k }); };
  const savePiece = (item: MenuItem) => {
    const k = piece?.k;
    setItems((items) => (k === undefined ? [...items, { ...item, k: seq++ }] : items.map((x) => (x.k === k ? { ...item, k } : x))));
    setPiece(null);
  };
  const allItems = tabs.flatMap((x) => x.items);

  const popOut = () => {
    const u = new URL(location.href);
    u.searchParams.set("view", "menu");
    u.hash = "";
    window.open(u.toString(), "seer-menu", `popup,width=${(layout?.width ?? 380) + 40},height=${(layout?.look?.layout.height || 560) + 100}`);
  };

  if (!layout) return <div className="page"><Empty icon="layers" title="Loading the menu" /></div>;

  return (
    <div className={`page${dropping ? " file-over" : ""}`}
      onDragOver={(e) => { if (e.dataTransfer.types.includes("Files")) { e.preventDefault(); setDropping(true); } }}
      onDragLeave={(e) => { if (!e.currentTarget.contains(e.relatedTarget as Node | null)) setDropping(false); }}
      onDrop={(e) => { if (!e.dataTransfer.files.length) return; e.preventDefault(); setDropping(false); setOpening(e.dataTransfer.files[0]); }}>
      <div className="page-head builder-head">
        <div className="grow">
          <h1>Menu Builder</h1>
          <p>Put your features into an in-game menu. The preview works for real: it changes the game.</p>
        </div>
        <Tip content="Save to mod_menu.json without showing it in game"><button className="btn" onClick={() => save(false)} disabled={!dirty}><Icon name="save" size={14} /> Save</button></Tip>
        <Upload className="btn" label={<><Icon name="upload" size={14} /> Open a menu</>} accept=".seermenu,.dll" onFile={setOpening} />
        <Tip content="Send this menu to players or to other menu makers"><button className="btn" onClick={() => setSharing(true)}><Icon name="download" size={14} /> Share</button></Tip>
        {status?.enabled && <Tip content="Take the menu out of the game. It stays saved here."><button className="btn" onClick={remove}><Icon name="x" size={14} /> Remove from game</button></Tip>}
        <Tip content={status?.enabled ? "Save and replace the menu in the game, with any new look or renderer" : "Save and turn the menu on in the game"}><button className="btn primary" onClick={() => save(true)}><Icon name="play" size={14} /> {status?.enabled ? "Update in game" : "Send to game"}</button></Tip>
      </div>

      <ShareDialog open={sharing} dirty={dirty} layout={layout} onSave={() => save(false)} onShared={(by, note) => setLayout((l) => (l ? { ...l, by, note } : l))} onClose={() => setSharing(false)} />
      <OpenDialog file={opening} dirty={dirty} tabs={strip(tabs)} onSave={() => save(false)} onOpened={opened} onClose={() => setOpening(null)} />
      <Dialog open={askUndo} onClose={() => setAskUndo(false)} title="Undo opening the menu?"
        footer={<><button className="btn" onClick={() => setAskUndo(false)}>Keep it</button><button className="btn danger" onClick={runUndo}>Undo and lose those changes</button></>}>
        <p style={{ margin: 0 }}>You changed the menu or one of its new features after opening it. Undo puts your menu back the way it was before, so those changes are lost.</p>
      </Dialog>
      <PieceDialog item={piece?.item ?? null} adding={piece?.k === undefined} items={allItems} feats={feats} defs={defs} world={world} onSave={savePiece} onClose={() => setPiece(null)} />
      {undo && (
        <div className="banner-inline undo-bar" role="note">
          <span className="grow">You opened <bdi className="theirs">{undo.title || "a menu"}</bdi>. Undo puts your menu back the way it was before.</span>
          <button className="btn sm" onClick={tryUndo}>Undo</button>
        </div>
      )}
      {status && <StatusCard status={status} hint={hint} onPop={popOut} onVisible={async (v) => { try { setStatus(await t.request<MenuStatus>("menu.visible", { visible: v })); } catch (e) { toast("error", "Could not show or hide the menu", errText(e)); } }} />}

      <div className="builder-views">
        <Seg label="What to edit" value={view} onChange={setView} options={[{ value: "rows", label: "Pages and rows" }, { value: "look", label: "Look" }]} />
      </div>
      <div className="builder">
        {view === "look" ? <MenuLookEditor menu={layout} accent={layout.accent || settings?.accent || "#4C9DFF"} saved={saved} edit={edit} /> : (
        <section className="card">
          <div className="card-head"><h3>Menu</h3></div>
          <div className="card-body builder-form">
            <label className="field"><span>Title</span><input className="input" value={layout.title} maxLength={64} onChange={(e) => edit((l) => ({ ...l, title: e.target.value }))} /></label>
            <div className="field"><span>Show or hide key</span><HotkeyInput value={layout.hotkey} onChange={(v) => edit((l) => ({ ...l, hotkey: v }))} size="md" /></div>
            <label className="field"><span>Draw with</span>
              <select className="select" value={layout.renderer} onChange={(e) => edit((l) => ({ ...l, renderer: e.target.value as MenuLayout["renderer"] }))}>
                <option value="auto">Pick for me</option>
                <option value="imgui">Seer's own look, inside the game</option>
                <option value="desktop">Windows overlay (windowed or borderless)</option>
                <option value="unity">The game's own UI, simpler (Unity Mono)</option>
                <option value="off">Off</option>
              </select>
            </label>
          </div>

          <div className="card-head" style={{ borderTop: "1px solid var(--line)" }}>
            <h3 className="grow">Tabs</h3>
            <IconBtn icon="plus" tip="Add a tab" onClick={() => { editTabs((ts) => [...ts, { k: seq++, name: newTabName(ts.map((x) => x.name)), items: [] }]); setTab(tabs.length); }} disabled={tabs.length >= 12} />
          </div>
          <div className="card-body">
            <div className="tabpick" role="tablist" aria-label="Tab to edit">
              {tabs.map((x, i) => <button key={x.k} role="tab" aria-selected={i === ct} className={`chip${i === ct ? " on" : ""}`} onClick={() => setTab(i)}>{x.name || "Tab"}</button>)}
            </div>
            {current && (
              <>
                <div className="row" style={{ marginTop: 10 }}>
                  <input className="input grow" aria-label="Tab name" value={current.name} maxLength={32} onChange={(e) => editTabs((ts) => ts.map((x, i) => (i === ct ? { ...x, name: e.target.value } : x)))} />
                  <IconBtn icon="trash" danger tip="Remove this tab" disabled={tabs.length <= 1} onClick={() => { editTabs((ts) => ts.filter((_, i) => i !== ct)); setTab(Math.max(0, ct - 1)); }} />
                </div>
                <IconPicker value={current.icon ?? ""} saved={saved} onChange={(icon) => editTabs((ts) => ts.map((x, i) => (i === ct ? { ...x, icon } : x)))} />
                <ol className="item-list" ref={listRef} aria-label={`Items in ${current.name}`}>
                  {current.items.map((it, i) => {
                    // Scripts have their own part under Advanced.
                    if (it.type === "script") return null;
                    const set = (patch: Partial<MenuItem>) => setItems((items) => items.map((x) => (x.k === it.k ? { ...x, ...patch } : x)));
                    return (
                      <BuilderRow key={it.k} it={it} indent={indents[i]} open={openRow === it.k} onToggle={() => setOpenRow(openRow === it.k ? null : it.k)}
                        feats={feats} defs={defs} blocked={worldBlock(it.type, world)} set={set} onEdit={() => openPiece(it, it.k)}
                        up={!!moveItem(current.items, i, -1)} down={!!moveItem(current.items, i, 1)} onMove={(dir, focus) => move(i, dir, `${it.k}-${focus}`)}
                        onDrag={() => { dragged.current = it.k; }} onDrop={() => drop(i)}
                        onRemove={(said) => { setItems((items) => items.filter((x) => x.k !== it.k)); setAnnounce(said); }} />
                    );
                  })}
                </ol>
                {current.items.length > 1 && <p className="faint">Open a row to change it. Drag a row, or press Alt and an arrow key on it, to move it.</p>}
                {current.items.length === 0 && <p className="faint">No items yet. Add some below.</p>}
                <AddMenu world={world}
                  onRow={(type) => addRow({ type, ...(type === "feature" ? { id: feats[0]?.id ?? "" } : newItem[type]) })}
                  onPiece={(type) => openPiece(newPiece(type, allItems.find((x) => x.type === "esp")?.id))} />
                {feats.length === 0 && <p className="faint" style={{ marginBottom: 0 }}>You have no features yet. <button className="link" onClick={goFeatures}>Make one first</button>.</p>}
              </>
            )}
            <Scripts scripts={tabs.flatMap((x) => x.items).filter((x) => x.type === "script")}
              onAdd={(title, text) => setItems((items) => [...items, { k: seq++, type: "script", id: shortId("script"), title, text }])}
              onChange={(k, patch) => editTabs((ts) => ts.map((x) => ({ ...x, items: x.items.map((i) => (i.k === k ? { ...i, ...patch } : i)) })))}
              onRemove={(k) => editTabs((ts) => ts.map((x) => ({ ...x, items: x.items.filter((i) => i.k !== k) })))} />
            <p role="status" className="sr-only">{announce}</p>
          </div>
        </section>
        )}

        <section className="card preview-card" aria-label="Preview">
          <div className="card-head"><h3 className="grow">Preview</h3>{dirty && <span className="badge pending">Not sent yet</span>}
            <Seg label="Behind the menu" value={behind} onChange={setBehind} options={[{ value: "checker", label: "Checkered" }, { value: "light", label: "Light" }, { value: "dark", label: "Dark" }]} />
          </div>
          <div className={`card-body preview-stage ${behind}`}>
            <MenuPreview notices={live?.notices} title={layout.title} hotkey={layout.hotkey} accent={layout.accent || settings?.accent || ""} width={layout.width} look={layout.look} files={files} tabs={preview} onAct={act} />
          </div>
        </section>
      </div>
    </div>
  );
}

function StatusCard({ status, hint, onPop, onVisible }: { status: MenuStatus; hint: Hint | null; onPop: () => void; onVisible: (v: boolean) => void }) {
  const ok = status.available;
  return (
    <section className={`card status-card ${ok ? "ok" : "warn"}`} style={{ marginBottom: 14 }}>
      <div className="card-body row" style={{ alignItems: "flex-start", gap: 14 }}>
        <Icon name={ok ? "check" : "alert"} size={20} />
        <div className="grow">
          <strong>{ok ? `In game: ${status.rendererName}` : "This game cannot show an in-game menu"}</strong>
          <div className="muted" style={{ marginTop: 2 }}>
            {ok
              ? status.enabled ? <>Press <Kbd>{status.hotkey}</Kbd> in game to show or hide it. It is {status.visible ? "showing" : "hidden"} now.</> : "Press Send to game to turn it on."
              : <>{status.reason} {status.alternative}</>}
          </div>
          {hint && <div className="faint" style={{ marginTop: 4 }}>Top left of the game: "{hint.text}". {hint.tip}.</div>}
        </div>
        {ok && status.enabled && <button className="btn sm" onClick={() => onVisible(!status.visible)}>{status.visible ? "Hide in game" : "Show in game"}</button>}
        <Tip content="A small window with the same menu. Keep it next to the game, or on a second screen."><button className="btn sm" onClick={onPop}><Icon name="layers" size={13} /> Pop-out window</button></Tip>
      </div>
    </section>
  );
}

// The pop-out window (?view=menu): only the preview, live, with no editor.
export function MenuWindow() {
  const { t, conn, settings } = useStore();
  const [menu, setMenu] = useState<ResolvedMenu | null>(null);
  const files = useMenuFiles(usedFiles(menu?.look, menu?.tabs ?? []));
  const load = useCallback(() => t.request<{ menu: ResolvedMenu }>("menu.resolved").then((r) => setMenu(r.menu)).catch(() => {}), [t]);
  useEffect(() => { load(); const id = setInterval(load, 1500); return () => clearInterval(id); }, [load]);
  useEvent("features", load);
  useEvent("menu", load);
  useEffect(() => { document.title = menu?.title ? `${menu.title} - Seer` : "Seer menu"; }, [menu?.title]);
  if (!menu) return <div className="menu-window"><p className="faint">Connecting to the game...</p></div>;
  return (
    <div className="menu-window">
      {conn !== "open" && <p role="alert">Not connected to the game, so changes are not being sent. If the game is still running, press {settings?.keyDashboard ?? "Ctrl+F8"} in game to open the dashboard again.</p>}
      <MenuPreview {...menu} files={files} onAct={async (a) => { await t.request("menu.act", a).catch(() => {}); load(); }} />
      <p className="faint" style={{ fontSize: 12 }}>Changes here go straight to the game. Feature hotkeys work in game while this window is open or closed.</p>
    </div>
  );
}
