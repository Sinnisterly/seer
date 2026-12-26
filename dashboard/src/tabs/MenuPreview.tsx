// The menu the game draws, drawn by the same rules, also used as the pop-out browser menu.
// Controls here change the real game through menu.act, like the in-game menu.
import { useEffect, useId, useRef, useState, type CSSProperties, type ReactNode } from "react";
import type { Json, MenuInput, MenuLook, Notice, ResolvedItem } from "../protocol";
import { MENU_ICONS, svgPath } from "../lib/menuIcons";
import { contrast, fillLook, rgba } from "../lib/menuLooks";
import { showValue, stepped, typedValue, wireNumber } from "../lib/num";
import { isPiece } from "../lib/pieces";
import { PieceRow } from "./MenuPieces";

type Act = (a: Record<string, unknown>) => void;

// Sends on Enter or when focus leaves. Until then a reload cannot replace what is typed.
function TextEntry({ value, numeric, label, disabled, onSend }: {
  value: Json; numeric?: boolean; label?: string; disabled: boolean; onSend: (v: Json) => void;
}) {
  const [draft, setDraft] = useState<string | null>(null);
  const shown = numeric ? showValue(value as number | string) : String(value ?? "");
  const commit = () => {
    setDraft(null);
    if (draft === null || draft === shown) return;
    const next = numeric ? typedValue(draft, value as number | string) : draft;
    if (next !== undefined) onSend(next);
  };
  return (
    <input className={`gm-input${numeric ? " gm-num" : ""}`} aria-label={label} disabled={disabled} maxLength={numeric ? 32 : 256} inputMode={numeric ? "decimal" : undefined}
      value={draft ?? shown} onChange={(e) => setDraft(e.target.value)} onBlur={commit}
      onKeyDown={(e) => { if (e.key === "Enter") commit(); }} />
  );
}

function ValueControl({ it, off, onAct }: { it: ResolvedItem; off: boolean; onAct: Act }) {
  const [drag, setDrag] = useState<number | null>(null);
  const value = it.value ?? 0, min = it.min ?? 0, max = it.max ?? 100, step = it.step || 1;
  const send = (v: Json) => onAct({ op: "value", id: it.id, value: v });
  const label = `${it.text} value`;
  if (it.control === "number") return <TextEntry numeric label={label} value={value} disabled={off} onSend={send} />;
  if (it.control === "dropdown") {
    const choices = it.choices ?? [];
    return (
      <select className="gm-input" aria-label={label} disabled={off} value={String(value)}
        onChange={(e) => { const c = choices.find((x) => String(x.value) === e.target.value); if (c) send(wireNumber(c.value)); }}>
        {!choices.some((c) => String(c.value) === String(value)) && <option value={String(value)} disabled>{showValue(value)}</option>}
        {choices.map((c, i) => <option key={i} value={String(c.value)}>{c.name}</option>)}
      </select>
    );
  }
  if (it.control === "stepper") {
    // Numbers too large for a double are not held to the range, which is stored as doubles.
    const big = typeof value === "string";
    return (
      <span className="gm-stepper">
        <button className="gm-btn" aria-label={`Lower ${it.text}`} disabled={off || (!big && value <= min)} onClick={() => send(stepped(value, -1, step, min, max))}>-</button>
        <span className="gm-val" aria-live="polite">{showValue(value)}</span>
        <button className="gm-btn" aria-label={`Raise ${it.text}`} disabled={off || (!big && value >= max)} onClick={() => send(stepped(value, 1, step, min, max))}>+</button>
      </span>
    );
  }
  const release = () => { if (drag === null) return; send(drag); setDrag(null); };
  return (
    <>
      <input type="range" className="gm-slider" min={min} max={max} step={it.step || "any"} value={drag ?? Number(value)} aria-label={label} disabled={off}
        style={{ ["--fill" as string]: `${max > min ? Math.min(100, Math.max(0, ((Number(drag ?? value) - min) / (max - min)) * 100)) : 0}%` }}
        onChange={(e) => setDrag(Number(e.target.value))} onPointerUp={release} onKeyUp={release} />
      <span className="gm-val">{showValue(drag ?? value)}</span>
    </>
  );
}

export function InputField({ input, off, send }: { input: MenuInput; off: boolean; send: (v: Json) => void }) {
  if (input.kind === "bool") return (
    <label className="gm-check">
      <span>{input.name}</span>
      <input type="checkbox" role="switch" className="gm-switch" checked={input.value === true} disabled={off} onChange={(e) => send(e.target.checked)} />
    </label>
  );
  return (
    <label className="gm-field">
      <span>{input.name}</span>
      {input.kind === "enum" ? (
        <select className="gm-input" disabled={off} value={String(input.value)}
          onChange={(e) => { const c = input.choices?.find((x) => String(x.value) === e.target.value); if (c) send(wireNumber(c.value)); }}>
          {!input.choices?.some((c) => String(c.value) === String(input.value)) && <option value={String(input.value)} disabled>{String(input.value)}</option>}
          {input.choices?.map((c, i) => <option key={i} value={String(c.value)}>{c.name}</option>)}
        </select>
      ) : <TextEntry numeric={input.kind === "number"} value={input.value} disabled={off} onSend={send} />}
    </label>
  );
}

function FeatureRow({ it, details, onAct }: { it: ResolvedItem; details: boolean; onAct: Act }) {
  const off = it.available === false;
  const hasControl = it.control && it.control !== "none";
  const switchId = useId();
  const key = it.hotkey ? <kbd className="gm-key">{it.hotkey}</kbd> : null;
  const marks = it.id ? (
    <span className="gm-marks">
      <button type="button" className="gm-mark" aria-pressed={!!it.favorite} aria-label={`Favorite ${it.text}`} title="Favorite" onClick={() => onAct({ op: "favorite", id: it.id, on: !it.favorite })}>{it.favorite ? "\u2605" : "\u2606"}</button>
      <button type="button" className="gm-mark" aria-pressed={!!it.pinned} aria-label={`Pin ${it.text}`} title="Pin to the quick panel" onClick={() => onAct({ op: "pin", id: it.id, on: !it.pinned })}>{it.pinned ? "\u25C9" : "\u25CE"}</button>
    </span>
  ) : null;
  return (
    <div className="gm-item">
      <div className={`gm-line${off ? " off" : ""}`} title={details ? undefined : it.tip || undefined}>
        {it.button ? (
          <><span className="gm-label">{it.text}</span>{key}{marks}{hasControl && <div className="gm-control"><ValueControl it={it} off={off} onAct={onAct} /></div>}<button className="gm-btn" disabled={off} aria-label={it.text} onClick={() => onAct({ op: "trigger", id: it.id })}>Run</button></>
        ) : (
          <>
            <label className="gm-label" htmlFor={switchId}>{it.text}</label>
            {key}
            {marks}
            {hasControl && <div className="gm-control"><ValueControl it={it} off={off} onAct={onAct} /></div>}
            <input id={switchId} type="checkbox" role="switch" className="gm-switch" checked={!!it.enabled} disabled={off} onChange={(e) => onAct({ op: "enabled", id: it.id, on: e.target.checked })} />
          </>
        )}
      </div>
      {!!it.inputs?.length && (
        <div className={`gm-inputs${off ? " off" : ""}`} role="group" aria-label={`${it.text} inputs`}>
          {it.inputs.map((input, index) => <InputField key={index} input={input} off={off} send={(value) => onAct({ op: "input", id: it.id, index, value })} />)}
        </div>
      )}
      {it.help && !details && <div className="gm-help">{it.help}</div>}
      {off && <div className="gm-reason">{it.reason}</div>}
    </div>
  );
}

// Puts the values back on a second click within 3 seconds.
function ResetRow({ text, onAct }: { text: string; onAct: Act }) {
  const [armed, setArmed] = useState(false);
  useEffect(() => {
    if (!armed) return;
    const id = setTimeout(() => setArmed(false), 3000);
    return () => clearTimeout(id);
  }, [armed]);
  return (
    <div className="gm-item">
      <div className="gm-line">
        <span className="gm-label">{text}</span>
        <button className="gm-btn" aria-label={armed ? "Click again to reset" : text} onClick={() => { if (armed) onAct({ op: "reset" }); setArmed(!armed); }}>{armed ? "Click again" : "Reset"}</button>
      </div>
      <span role="status" className="sr-only">{armed ? "Press again within 3 seconds to reset the values." : ""}</span>
    </div>
  );
}

const PLAIN_NAME = /^[A-Za-z0-9_-][A-Za-z0-9 _.-]*$/;

function PageIcon({ icon, files }: { icon?: string; files: Record<string, string> }) {
  if (icon?.startsWith("file:")) return files[icon.slice(5)] ? <img className="gm-icon" src={files[icon.slice(5)]} alt="" /> : null;
  return icon && MENU_ICONS[icon] ? (
    <svg className="gm-icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true"><path d={svgPath(MENU_ICONS[icon])} /></svg>
  ) : null;
}

// Each panel's own background: only this layer fades with the opacity.
function Backdrop({ look, files }: { look: MenuLook; files: Record<string, string> }) {
  const b = look.background;
  const base: CSSProperties = { opacity: b.opacity / 100, backgroundColor: b.color };
  if (b.kind === "gradient") base.backgroundImage = `linear-gradient(${b.angle}deg, ${b.color}, ${b.color2})`;
  if (b.kind === "image" && files[b.image]) {
    base.backgroundImage = `url("${files[b.image]}")`;
    base.backgroundSize = b.fit === "stretch" ? "100% 100%" : b.fit === "fill" ? "cover" : "auto";
    base.backgroundRepeat = b.fit === "tile" ? "repeat" : "no-repeat";
  }
  const ink = look.colors.text;
  const texture: CSSProperties | null =
    b.texture === "stripes" ? { backgroundImage: `repeating-linear-gradient(120deg, ${ink} 0 8px, transparent 8px 20px)` }
    : b.texture === "dots" ? { backgroundImage: `radial-gradient(circle, ${ink} 2px, transparent 2.5px)`, backgroundSize: "16px 16px" }
    : b.texture === "grid" ? { backgroundImage: `linear-gradient(${ink} 1px, transparent 1px), linear-gradient(90deg, ${ink} 1px, transparent 1px)`, backgroundSize: "22px 22px" }
    : null;
  return (
    <>
      <div className="gm-bg" style={base} />
      {texture && <div className="gm-bg" style={{ ...texture, opacity: (b.strength / 100) * 0.4 }} />}
    </>
  );
}

// Messages from the game, gone after three seconds.
function Notices({ list }: { list: Notice[] }) {
  const key = JSON.stringify(list);
  const [gone, setGone] = useState("");
  useEffect(() => {
    if (!list.length) return;
    const id = setTimeout(() => setGone(key), 3000);
    return () => clearTimeout(id);
  }, [key]);
  return (
    <div className="gm-notices" role="status">
      {gone !== key && list.slice(-4).map((n, i) => <div key={i} className={`gm-notice ${n.kind}`}>{n.text}</div>)}
    </div>
  );
}

export function MenuPreview({ title, hotkey, accent, width, look: given, tabs: own, files = {}, notices, onAct, onClose }: {
  title: string; hotkey: string; accent: string; width: number; look?: MenuLook; tabs: { name: string; icon?: string; items: ResolvedItem[] }[];
  files?: Record<string, string>; notices?: Notice[]; onAct: Act; onClose?: () => void;
}) {
  const look = fillLook(given), { layout, colors, font } = look;
  const [tab, setTab] = useState(0);
  const [search, setSearch] = useState("");
  // Each feature once, however many pages hold it.
  const all = [...new Map(own.flatMap((t) => t.items).filter((it) => it.type === "feature" && it.id).map((it) => [it.id, it])).values()];
  const starred = all.filter((it) => it.favorite), pinned = all.filter((it) => it.pinned);
  const tabs: typeof own = starred.length ? [...own, { name: "Favorites", icon: "star", items: starred }] : own;
  const at = Math.max(0, Math.min(tab, tabs.length - 1));
  const items = tabs[at]?.items ?? [];
  const [page, setPage] = useState<Record<number, string>>({});
  const [flipped, setFlipped] = useState<Record<string, boolean>>({});
  const [hover, setHover] = useState<string>();

  // A menu wider than the room for it is scaled down whole, as the game does.
  const room = useRef<HTMLDivElement>(null);
  const [zoom, setZoom] = useState(1);
  useEffect(() => {
    const el = room.current;
    if (!el) return;
    const watch = new ResizeObserver(([e]) => setZoom(Math.min(1, e.contentRect.width / width)));
    watch.observe(el);
    return () => watch.disconnect();
  }, [width]);

  // Rows above the first subtab show on every page.
  const pages = items.filter((it) => it.type === "subtab");
  const current = pages.find((p) => p.key === page[at]) ?? pages[0];
  let onPage = true, inside = false, folded = false;
  const query = search.trim().toLowerCase();
  const has = (text?: string) => !!text?.toLowerCase().includes(query);
  const found = query ? [
    ...all.filter((it) => has(it.text)),
    ...own.flatMap((t) => t.items).filter((it) => isPiece(it.type) && (has(it.title) || (it.type === "grid" && it.rows?.some((r) => has(r.name))))),
  ] : null;
  // Pieces start folded and stay as the player left them, like sections.
  const piece = (it: ResolvedItem, id: string, matches?: string) => (
    <PieceRow it={it} query={matches} open={!!matches || !!flipped[id]} onOpen={() => setFlipped((s) => ({ ...s, [id]: !s[id] }))} onAct={onAct} />
  );
  const rows = found ? found.map((it, i) => <div key={it.id ?? it.key ?? i} className="gm-row gm-span">{isPiece(it.type)
    // A list found by its items shows them. A piece found by its name stays folded.
    ? piece(it, `found/${it.key ?? it.id}`, it.type === "grid" && !has(it.title) ? query : undefined)
    : <FeatureRow it={it} details={false} onAct={onAct} />}</div>) : items.map((it, i) => {
    if (it.type === "subtab") {
      onPage = it === current;
      inside = folded = false;
      return it !== pages[0] ? null : (
        <div key={i} className="gm-subtabs gm-span" role="tablist" aria-label="Pages">
          {pages.map((p) => <button key={p.key} role="tab" aria-selected={p === current} className="gm-tab" onClick={() => setPage((s) => ({ ...s, [at]: p.key! }))}>{p.text}</button>)}
        </div>
      );
    }
    if (!onPage) return null;
    if (it.type === "section") {
      // Keyed with the starting state, so changing that in the builder shows at once.
      const id = `${at}/${it.key}/${it.folded}`;
      const closed = !!it.folded !== !!flipped[id];
      inside = true;
      folded = closed;
      return (
        <button key={i} type="button" className="gm-section gm-span" aria-expanded={!closed} onClick={() => setFlipped((s) => ({ ...s, [id]: !s[id] }))}>
          <span aria-hidden="true">{closed ? "\u25B8" : "\u25BE"}</span> {it.text}
        </button>
      );
    }
    if (folded) return null;
    const key = `${at}/${i}-${it.id ?? it.type}`;
    const boxed = it.type === "feature" || it.type === "reset" || isPiece(it.type);
    const row = it.type === "separator" ? <hr className="gm-sep" />
      : it.type === "header" ? <div className="gm-head">{it.text}</div>
      : it.type === "text" ? <div className="gm-text">{it.text}</div>
      : it.type === "reset" ? <ResetRow text={it.text || "Reset to defaults"} onAct={onAct} />
      : isPiece(it.type) ? piece(it, `${at}/${it.key ?? i}`)
      : <FeatureRow it={it} details={layout.details} onAct={onAct} />;
    const point = it.type === "feature" ? () => setHover(key) : undefined;
    return (
      <div key={key} className={[boxed && "gm-row", inside && !boxed && "gm-inside", (it.type === "separator" || it.type === "header" || isPiece(it.type)) && "gm-span"].filter(Boolean).join(" ") || undefined}
        onPointerEnter={point} onFocus={point}>{row}</div>
    );
  });

  const pointed = hover?.startsWith(`${at}/`) ? items.find((it, i) => `${at}/${i}-${it.id ?? it.type}` === hover) : undefined;
  const family = font.kind === "file" && files[font.name] && PLAIN_NAME.test(font.name) ? `gm-${font.name}` : font.kind === "system" && PLAIN_NAME.test(font.name) ? font.name : "Segoe UI";
  const ac = accent || "#4C9DFF";
  const vars = {
    width, zoom, height: layout.height || undefined, colorScheme: contrast(colors.text, "#000000") > 4 ? "dark" : "light",
    fontFamily: `"${family}", "Segoe UI", sans-serif`, fontSize: font.size,
    "--gm-text": colors.text, "--gm-dim": colors.dim, "--gm-row": rgba(colors.row, look.row_opacity / 100), "--gm-field": colors.field, "--gm-line": colors.line,
    "--gm-accent": ac, "--gm-picked": `color-mix(in srgb, ${ac} 20%, transparent)`, "--gm-on": contrast(ac, "#000000") >= contrast(ac, "#FFFFFF") ? "#000000" : "#FFFFFF",
    "--gm-corners": `${look.corners}px`, "--gm-small": `${Math.min(look.corners, 10) * 0.8}px`, "--gm-gap": `${layout.spacing}px`, "--gm-border": `${look.border}px`,
  } as CSSProperties;

  const panel = (name: string, children: ReactNode) => (
    <div className={`${name}${layout.split ? " gm-panel" : ""}`}>{layout.split && <Backdrop look={look} files={files} />}{children}</div>
  );
  const side = layout.pages === "left" || layout.pages === "right";
  const list = tabs.length > 1 && panel(`gm-pages ${side ? "gm-side" : "gm-bar"}`, (
    <div role="tablist" aria-label="Menu tabs" aria-orientation={side ? "vertical" : "horizontal"}>
      {tabs.map((t, i) => (
        <button key={i} role="tab" aria-selected={i === at} className="gm-tab" onClick={() => setTab(i)}>
          <PageIcon icon={t.icon} files={files} /><span>{t.name || "Tab"}</span>
        </button>
      ))}
    </div>
  ));
  const main = panel("gm-main", (
    <>
      <input type="search" className="gm-input gm-search" aria-label="Search the menu" placeholder="Search" value={search} onChange={(e) => setSearch(e.target.value)} />
      <div className={`gm-rows${layout.columns === 2 ? " two" : ""}`}>
        {found ? (found.length ? rows : <div className="gm-text gm-span">Nothing matches.</div>) : items.length === 0 ? <div className="gm-text gm-span">This tab is empty.</div> : rows}
      </div>
    </>
  ));
  const details = layout.details && panel("gm-details", pointed ? (
    <div>
      <strong>{pointed.text}</strong>
      {pointed.help && <p>{pointed.help}</p>}
      {pointed.tip && <p className="gm-help">{pointed.tip}</p>}
      {pointed.hotkey && <p>Hotkey <kbd className="gm-key">{pointed.hotkey}</kbd></p>}
      {pointed.hasValue && <p>Value <b>{showValue(pointed.value ?? 0)}</b></p>}
    </div>
  ) : <div className="gm-help">Point at a row to read about it.</div>);

  return (
    <div className="gm-room" ref={room}>
      {font.kind === "file" && family === `gm-${font.name}` && <style>{`@font-face { font-family: "${family}"; src: url("${files[font.name]}"); }`}</style>}
      <div className={`gm gm-pages-${layout.pages}${layout.split ? " split" : " gm-panel"}`} style={vars}>
        {!layout.split && <Backdrop look={look} files={files} />}
        {panel("gm-title", (
          <div>
            {files[look.logo] && <img className="gm-logo" src={files[look.logo]} alt="" />}
            <span className="gm-name">{title || "Mod menu"}</span>
            <kbd className="gm-key">{hotkey}</kbd>
            {onClose ? <button type="button" className="gm-close" aria-label="Hide the menu" onClick={onClose}>Close</button> : <span className="gm-close">Close</span>}
          </div>
        ))}
        {layout.pages === "top" && list}
        <div className="gm-body">
          {layout.pages === "left" && list}
          {layout.pages === "right" && details}
          {main}
          {layout.pages !== "right" && details}
          {layout.pages === "right" && list}
        </div>
        {layout.pages === "bottom" && list}
      </div>
      {pinned.length > 0 && (
        <div className="gm gm-pinned gm-panel" style={{ ...vars, width: Math.min(width, 240), height: undefined }} role="group" aria-label="Pinned">
          <Backdrop look={look} files={files} />
          {pinned.map((it) => <FeatureRow key={it.id} it={{ ...it, help: "", inputs: [] }} details={false} onAct={onAct} />)}
        </div>
      )}
      <div style={vars.fontFamily ? { ...vars, height: undefined, width: undefined } : undefined}><Notices list={notices ?? []} /></div>
    </div>
  );
}
