// Menu Builder: lay out an in-game menu from your features, see it in a preview
// that looks like the game's ImGui window, then send it to the game.
import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import type { FeatureView, Hint, MenuItem, MenuItemType, MenuLayout, MenuStatus, ResolvedItem } from "../protocol";
import { useEvent, useLoad, useStore } from "../lib/store";
import { Icon } from "../ui/Icon";
import { Empty, HotkeyInput, IconBtn, Kbd, Slider } from "../ui/controls";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";
import { ExportDialog } from "./ExportDialog";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

// Items and tabs get a key that lives only in this page, so reordering moves
// the existing rows instead of rebuilding them.
interface EItem extends MenuItem { k: number }
interface ETab { k: number; name: string; items: EItem[] }
let seq = 1;
const withKeys = (l: MenuLayout): ETab[] => l.tabs.map((t) => ({ k: seq++, name: t.name, items: t.items.map((i) => ({ ...i, k: seq++ })) }));
const strip = (tabs: ETab[]) => tabs.map((t) => ({ name: t.name, items: t.items.map(({ k: _k, ...i }) => i) }));

const itemKinds: { type: MenuItemType; label: string; tip: string }[] = [
  { type: "feature", label: "Feature", tip: "One of your features: a checkbox, a slider or a button" },
  { type: "all-features", label: "All features", tip: "Every feature you have, grouped. New ones show up on their own." },
  { type: "header", label: "Heading", tip: "A bold title" },
  { type: "text", label: "Text", tip: "A line of plain text" },
  { type: "separator", label: "Line", tip: "A thin divider" },
];

// Two tabs with one name look the same, so a new tab takes the next free number.
export function newTabName(names: string[]) {
  let n = names.length + 1;
  while (names.includes(`Tab ${n}`)) n++;
  return `Tab ${n}`;
}

export function resolve(items: MenuItem[], feats: FeatureView[]): ResolvedItem[] {
  const out: ResolvedItem[] = [];
  for (const it of items) {
    if (it.type === "all-features") {
      // Ungrouped first, then each group once, as the runtime's menu.cpp does.
      for (const group of new Set(["", ...feats.map((f) => f.group)])) {
        if (group) out.push({ type: "header", text: group });
        for (const f of feats) if (f.group === group) out.push(fromFeature(f, { type: "feature" }));
      }
      if (!feats.length) out.push({ type: "text", text: "No features yet. Make some in the web dashboard." });
    } else if (it.type === "feature") {
      const f = feats.find((x) => x.id === it.id);
      out.push(f ? fromFeature(f, it) : { type: "feature", id: it.id, text: it.text || it.id || "(pick a feature)", available: false, reason: it.id ? "this feature was deleted" : "pick a feature" });
    } else out.push(it);
  }
  return out;
}
function fromFeature(f: FeatureView, it: MenuItem): ResolvedItem {
  return { type: "feature", id: f.id, text: it.text || f.name, tip: f.description, enabled: f.enabled, available: f.available, reason: f.reason, hasValue: f.hasValue, value: f.value, min: f.min, max: f.max, step: f.step, hotkey: f.hotkey, isAction: f.isAction };
}

// A look-alike of the ImGui window the overlay draws. Controls here change the
// real game through menu.act, the same path the in-game menu uses.
export function MenuPreview({ title, hotkey, accent, width, tabs, onAct, onClose }: {
  title: string; hotkey: string; accent: string; width: number; tabs: { name: string; items: ResolvedItem[] }[];
  onAct: (a: Record<string, unknown>) => void; onClose?: () => void;
}) {
  const [tab, setTab] = useState(0);
  const cur = tabs[Math.min(tab, tabs.length - 1)];
  const [drag, setDrag] = useState<Record<string, number>>({});
  return (
    <div className="imgui" style={{ ["--ig-accent" as string]: accent || "var(--accent)", width: Math.max(260, Math.min(width, 640)) }}>
      <div className="ig-title">
        <span className="grow">{title || "Mod menu"}</span>
        <span className="ig-hk">{hotkey}</span>
        {onClose && <button className="ig-x" aria-label="Hide the menu" onClick={onClose}>x</button>}
      </div>
      {tabs.length > 1 && (
        <div className="ig-tabs" role="tablist">
          {tabs.map((t, i) => (
            <button key={i} role="tab" aria-selected={i === tab} className={`ig-tab${i === tab ? " on" : ""}`} onClick={() => setTab(i)}>{t.name || "Tab"}</button>
          ))}
        </div>
      )}
      <div className="ig-body">
        {!cur || cur.items.length === 0 ? <div className="ig-text faint">This tab is empty.</div> : cur.items.map((it, i) => {
          if (it.type === "separator") return <hr key={i} className="ig-sep" />;
          if (it.type === "header") return <div key={i} className="ig-head">{it.text}</div>;
          if (it.type === "text") return <div key={i} className="ig-text">{it.text}</div>;
          const off = it.available === false;
          const tip = off ? `Not available: ${it.reason}` : it.tip;
          const hk = it.hotkey ? <span className="ig-hk">{it.hotkey}</span> : null;
          if (it.isAction) return (
            <div key={i} className="ig-row" title={tip}>
              <button className="ig-btn" disabled={off} onClick={() => onAct({ op: "trigger", id: it.id })}>{it.text}</button>{hk}
            </div>
          );
          const val = drag[it.id ?? ""] ?? it.value ?? 0;
          return (
            <div key={i} className={`ig-row${off ? " off" : ""}`} title={tip}>
              <label className="ig-check">
                <input type="checkbox" checked={!!it.enabled} disabled={off} onChange={(e) => onAct({ op: "enabled", id: it.id, on: e.target.checked })} />
                <span>{it.text}</span>
              </label>
              {it.hasValue && !off && (
                <input type="range" className="ig-slider" min={it.min ?? 0} max={it.max ?? 100} step={it.step || "any"} value={val} aria-label={`${it.text} value`}
                  onChange={(e) => setDrag((d) => ({ ...d, [it.id ?? ""]: Number(e.target.value) }))}
                  onPointerUp={() => { if ((it.id ?? "") in drag) onAct({ op: "value", id: it.id, value: val }); setDrag((d) => { const n = { ...d }; delete n[it.id ?? ""]; return n; }); }}
                  onKeyUp={() => { if ((it.id ?? "") in drag) onAct({ op: "value", id: it.id, value: val }); }} />
              )}
              {it.hasValue && !off && <span className="ig-val">{typeof val === "string" ? val : Math.round(val * 100) / 100}</span>}
              {hk}
            </div>
          );
        })}
      </div>
    </div>
  );
}

// Unsaved edits, kept while another section is open. The page unmounts this one.
// Stays registered while a draft exists, on whatever page the user is.
const warnUnsaved = (e: BeforeUnloadEvent) => { e.preventDefault(); e.returnValue = ""; };
const drafts = new WeakMap<object, { layout: MenuLayout; tabs: ETab[]; tab: number }>();

export function MenuBuilder({ goFeatures }: { goFeatures: () => void }) {
  const { t } = useStore();
  const toast = useToast();
  const [draft] = useState(() => drafts.get(t));
  const [layout, setLayout] = useState<MenuLayout | null>(draft?.layout ?? null);
  const [tabs, setTabs] = useState<ETab[]>(draft?.tabs ?? []);
  const [tab, setTab] = useState(draft?.tab ?? 0);
  const [status, setStatus] = useState<MenuStatus | null>(null);
  const [hint, setHint] = useState<Hint | null>(null);
  const [feats, setFeats] = useState<FeatureView[]>([]);
  const [dirty, setDirty] = useState(!!draft);
  const [exporting, setExporting] = useState(false);
  const [announce, setAnnounce] = useState("");
  const refocus = useRef<string | null>(null);
  const listRef = useRef<HTMLOListElement>(null);

  const loadFeats = useCallback(() => t.request<{ features: FeatureView[] }>("features.list").then((r) => setFeats(r.features)).catch(() => {}), [t]);
  const loadStatus = useCallback(() => t.request<{ status: MenuStatus; hint: Hint }>("menu.status").then((r) => { setStatus(r.status); setHint(r.hint); }).catch(() => {}), [t]);
  // A reload after a reconnect leaves unsaved edits alone.
  const unsaved = useRef(dirty);
  unsaved.current = dirty;
  useLoad(() => {
    t.request<{ layout: MenuLayout; status: MenuStatus; hint: Hint }>("menu.get").then((r) => { if (!unsaved.current) { setLayout(r.layout); setTabs(withKeys(r.layout)); } setStatus(r.status); setHint(r.hint); }).catch(() => {});
    loadFeats();
  }, [t, loadFeats]);
  useEffect(() => {
    if (dirty && layout) { drafts.set(t, { layout, tabs, tab }); addEventListener("beforeunload", warnUnsaved); }
    else { drafts.delete(t); removeEventListener("beforeunload", warnUnsaved); }
  }, [t, dirty, layout, tabs, tab]);
  useEvent("features", loadFeats);
  useEvent("menu", loadStatus);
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
  const setItems = (fn: (items: EItem[]) => EItem[]) => editTabs((ts) => ts.map((x, i) => (i === ct ? { ...x, items: fn(x.items) } : x)));

  const move = (idx: number, dir: -1 | 1, focusKey: string) => {
    const to = idx + dir;
    if (!current || to < 0 || to >= current.items.length) return;
    refocus.current = focusKey;
    setItems((items) => { const n = items.slice(); const [it] = n.splice(idx, 1); n.splice(to, 0, it); return n; });
    setAnnounce(`Moved to position ${to + 1} of ${current.items.length}`);
  };

  const preview = useMemo(() => tabs.map((x) => ({ name: x.name, items: resolve(x.items, feats) })), [tabs, feats]);
  const act = async (a: Record<string, unknown>) => {
    try {
      await t.request("menu.act", a);
      loadFeats();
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
      toast("success", "Removed from the game", "Your menu is still saved. Press Send to game to put it back.");
    } catch (e) {
      toast("error", "Could not remove the menu", errText(e));
    }
  };

  const popOut = () => {
    const u = new URL(location.href);
    u.searchParams.set("view", "menu");
    u.hash = "";
    window.open(u.toString(), "seer-menu", `popup,width=${(layout?.width ?? 380) + 40},height=560`);
  };

  if (!layout) return <div className="page"><Empty icon="layers" title="Loading the menu" /></div>;

  return (
    <div className="page">
      <div className="page-head">
        <div className="grow">
          <h1>Menu Builder</h1>
          <p>Put your features into an in-game menu. The preview on the right works for real: it changes the game.</p>
        </div>
        <Tip content="Save to mod_menu.json without showing it in game"><button className="btn" onClick={() => save(false)} disabled={!dirty}><Icon name="save" size={14} /> Save</button></Tip>
        <Tip content="Save this menu and its features as a standalone DLL for players"><button className="btn" onClick={() => setExporting(true)}><Icon name="download" size={14} /> Export</button></Tip>
        {status?.enabled && <Tip content="Take the menu out of the game. It stays saved here."><button className="btn" onClick={remove}><Icon name="x" size={14} /> Remove from game</button></Tip>}
        <Tip content={status?.enabled ? "Save and replace the menu in the game, with any new look or renderer" : "Save and turn the menu on in the game"}><button className="btn primary" onClick={() => save(true)}><Icon name="play" size={14} /> {status?.enabled ? "Update in game" : "Send to game"}</button></Tip>
      </div>

      <ExportDialog open={exporting} dirty={dirty} onSave={() => save(false)} onClose={() => setExporting(false)} />
      {status && <StatusCard status={status} hint={hint} onPop={popOut} onVisible={async (v) => { try { setStatus(await t.request<MenuStatus>("menu.visible", { visible: v })); } catch (e) { toast("error", "Could not show or hide the menu", errText(e)); } }} />}

      <div className="builder">
        <section className="card">
          <div className="card-head"><h3>Menu</h3></div>
          <div className="card-body builder-form">
            <label className="field"><span>Title</span><input className="input" value={layout.title} maxLength={64} onChange={(e) => edit((l) => ({ ...l, title: e.target.value }))} /></label>
            <div className="field"><span>Show or hide key</span><HotkeyInput value={layout.hotkey} onChange={(v) => edit((l) => ({ ...l, hotkey: v }))} size="md" /></div>
            <label className="field"><span>Accent</span>
              <div className="row">
                <input type="color" value={/^#[0-9a-f]{6}$/i.test(layout.accent) ? layout.accent : "#FE0F24"} aria-label="Menu accent picker" onChange={(e) => edit((l) => ({ ...l, accent: e.target.value.toUpperCase() }))} style={{ width: 36, height: 32, padding: 2, border: "1px solid var(--line-2)", borderRadius: 8, background: "var(--panel-2)" }} />
                <input className="input mono grow" value={layout.accent} aria-label="Menu accent hex code" placeholder="Same as the dashboard" maxLength={7} onChange={(e) => edit((l) => ({ ...l, accent: e.target.value }))} />
              </div>
            </label>
            <label className="field"><span>Width</span><Slider min={260} max={640} step={10} value={layout.width} label="Menu width" valueText={`${layout.width} px`} onChange={(v) => edit((l) => ({ ...l, width: v }))} /><small>{layout.width} px</small></label>
            <label className="field"><span>Draw with</span>
              <select className="select" value={layout.renderer} onChange={(e) => edit((l) => ({ ...l, renderer: e.target.value as MenuLayout["renderer"] }))}>
                <option value="auto">Pick for me</option>
                <option value="imgui">ImGui overlay (DirectX, OpenGL)</option>
                <option value="desktop">Windows overlay (windowed or borderless)</option>
                <option value="unity">Unity IMGUI (Unity Mono games)</option>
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
                <ol className="item-list" ref={listRef} aria-label={`Items in ${current.name}`}>
                  {current.items.map((it, i) => (
                    <li key={it.k} className="item-row">
                      <span className="item-kind">{itemKinds.find((x) => x.type === it.type)?.label}</span>
                      {it.type === "feature" && (
                        <select className="select sm grow" aria-label="Feature" value={it.id ?? ""} onChange={(e) => setItems((items) => items.map((x) => (x.k === it.k ? { ...x, id: e.target.value } : x)))}>
                          <option value="">Pick a feature</option>
                          {feats.map((f) => <option key={f.id} value={f.id}>{f.name}</option>)}
                          {it.id && !feats.some((f) => f.id === it.id) && <option value={it.id}>{it.id} (deleted)</option>}
                        </select>
                      )}
                      {(it.type === "text" || it.type === "header") && (
                        <input className="input sm grow" aria-label="Text" value={it.text ?? ""} maxLength={120} onChange={(e) => setItems((items) => items.map((x) => (x.k === it.k ? { ...x, text: e.target.value } : x)))} />
                      )}
                      {(it.type === "separator" || it.type === "all-features") && <span className="grow faint">{it.type === "all-features" ? `${feats.length} features` : ""}</span>}
                      <IconBtn icon="up" tip="Move up" focusKey={`${it.k}-up`} disabled={i === 0} onClick={() => move(i, -1, `${it.k}-up`)} />
                      <IconBtn icon="down" tip="Move down" focusKey={`${it.k}-down`} disabled={i === current.items.length - 1} onClick={() => move(i, 1, `${it.k}-down`)} />
                      <IconBtn icon="x" danger tip="Remove" onClick={() => { setItems((items) => items.filter((x) => x.k !== it.k)); setAnnounce("Removed"); }} />
                    </li>
                  ))}
                </ol>
                {current.items.length === 0 && <p className="faint">No items yet. Add some below.</p>}
                <div className="row" style={{ marginTop: 10, flexWrap: "wrap", gap: 6 }}>
                  {itemKinds.map((k) => (
                    <Tip key={k.type} content={k.tip}>
                      <button className="btn sm" onClick={() => setItems((items) => [...items, { k: seq++, type: k.type, ...(k.type === "feature" ? { id: feats[0]?.id ?? "" } : {}), ...(k.type === "header" ? { text: "Heading" } : {}), ...(k.type === "text" ? { text: "Some text" } : {}) }])}>
                        <Icon name="plus" size={12} /> {k.label}
                      </button>
                    </Tip>
                  ))}
                </div>
                {feats.length === 0 && <p className="faint" style={{ marginBottom: 0 }}>You have no features yet. <button className="link" onClick={goFeatures}>Make one first</button>.</p>}
              </>
            )}
            <p role="status" className="sr-only">{announce}</p>
          </div>
        </section>

        <section className="card preview-card" aria-label="Preview">
          <div className="card-head"><h3 className="grow">Preview</h3>{dirty && <span className="badge pending">Not sent yet</span>}</div>
          <div className="card-body preview-stage">
            <MenuPreview title={layout.title} hotkey={layout.hotkey} accent={layout.accent} width={layout.width} tabs={preview} onAct={act} />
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
  const [menu, setMenu] = useState<{ title: string; hotkey: string; accent: string; width: number; tabs: { name: string; items: ResolvedItem[] }[] } | null>(null);
  const load = useCallback(() => t.request<{ menu: typeof menu }>("menu.resolved").then((r) => setMenu(r.menu)).catch(() => {}), [t]);
  useEffect(() => { load(); const id = setInterval(load, 1500); return () => clearInterval(id); }, [load]);
  useEvent("features", load);
  useEvent("menu", load);
  useEffect(() => { document.title = menu?.title ? `${menu.title} - Seer` : "Seer menu"; }, [menu?.title]);
  if (!menu) return <div className="menu-window"><p className="faint">Connecting to the game...</p></div>;
  return (
    <div className="menu-window">
      {conn !== "open" && <p role="alert">Not connected to the game, so changes are not being sent. If the game is still running, press {settings?.keyDashboard ?? "Ctrl+F8"} in game to open the dashboard again.</p>}
      <MenuPreview {...menu} width={Math.max(260, window.innerWidth - 24)} onAct={async (a) => { await t.request("menu.act", a).catch(() => {}); load(); }} />
      <p className="faint" style={{ fontSize: 12 }}>Changes here go straight to the game. Feature hotkeys work in game while this window is open or closed.</p>
    </div>
  );
}
