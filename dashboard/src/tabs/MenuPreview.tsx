// A look-alike of the menu the game draws, also used as the pop-out browser menu.
// Controls here change the real game through menu.act, like the in-game menu.
import { useEffect, useState } from "react";
import type { Json, MenuInput, ResolvedItem } from "../protocol";
import { showValue, stepped, typedValue, wireNumber } from "../lib/num";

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
    <input className={`ig-input${numeric ? " ig-num" : ""}`} aria-label={label} disabled={disabled} maxLength={numeric ? 32 : 256} inputMode={numeric ? "decimal" : undefined}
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
      <select className="ig-input" aria-label={label} disabled={off} value={String(value)}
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
      <span className="ig-stepper">
        <button className="ig-btn" aria-label={`Lower ${it.text}`} disabled={off || (!big && value <= min)} onClick={() => send(stepped(value, -1, step, min, max))}>-</button>
        <span className="ig-val" aria-live="polite">{showValue(value)}</span>
        <button className="ig-btn" aria-label={`Raise ${it.text}`} disabled={off || (!big && value >= max)} onClick={() => send(stepped(value, 1, step, min, max))}>+</button>
      </span>
    );
  }
  const release = () => { if (drag === null) return; send(drag); setDrag(null); };
  return (
    <>
      <input type="range" className="ig-slider" min={min} max={max} step={it.step || "any"} value={drag ?? Number(value)} aria-label={label} disabled={off}
        onChange={(e) => setDrag(Number(e.target.value))} onPointerUp={release} onKeyUp={release} />
      <span className="ig-val">{showValue(drag ?? value)}</span>
    </>
  );
}

function InputField({ input, off, send }: { input: MenuInput; off: boolean; send: (v: Json) => void }) {
  if (input.kind === "bool") return (
    <label className="ig-check">
      <input type="checkbox" checked={input.value === true} disabled={off} onChange={(e) => send(e.target.checked)} />
      <span>{input.name}</span>
    </label>
  );
  return (
    <label className="ig-field">
      <span>{input.name}</span>
      {input.kind === "enum" ? (
        <select className="ig-input" disabled={off} value={String(input.value)}
          onChange={(e) => { const c = input.choices?.find((x) => String(x.value) === e.target.value); if (c) send(wireNumber(c.value)); }}>
          {!input.choices?.some((c) => String(c.value) === String(input.value)) && <option value={String(input.value)} disabled>{String(input.value)}</option>}
          {input.choices?.map((c, i) => <option key={i} value={String(c.value)}>{c.name}</option>)}
        </select>
      ) : <TextEntry numeric={input.kind === "number"} value={input.value} disabled={off} onSend={send} />}
    </label>
  );
}

function FeatureRow({ it, onAct }: { it: ResolvedItem; onAct: Act }) {
  const off = it.available === false;
  const hasControl = it.control && it.control !== "none";
  return (
    <div className="ig-item">
      <div className={`ig-row${off ? " off" : ""}`} title={it.tip || undefined}>
        {it.button ? <button className="ig-btn" disabled={off} onClick={() => onAct({ op: "trigger", id: it.id })}>{it.text}</button> : (
          <label className="ig-check">
            <input type="checkbox" checked={!!it.enabled} disabled={off} onChange={(e) => onAct({ op: "enabled", id: it.id, on: e.target.checked })} />
            <span>{it.text}</span>
          </label>
        )}
        {hasControl && <ValueControl it={it} off={off} onAct={onAct} />}
        {it.hotkey ? <span className="ig-hk">{it.hotkey}</span> : null}
      </div>
      {!!it.inputs?.length && (
        <div className={`ig-inputs${off ? " off" : ""}`} role="group" aria-label={`${it.text} inputs`}>
          {it.inputs.map((input, index) => <InputField key={index} input={input} off={off} send={(value) => onAct({ op: "input", id: it.id, index, value })} />)}
        </div>
      )}
      {it.help && <div className="ig-help">{it.help}</div>}
      {off && <div className="ig-reason">{it.reason}</div>}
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
    <div className="ig-row">
      <button className="ig-btn" onClick={() => { if (armed) onAct({ op: "reset" }); setArmed(!armed); }}>{armed ? "Click again to reset" : text}</button>
      <span role="status" className="sr-only">{armed ? "Press again within 3 seconds to reset the values." : ""}</span>
    </div>
  );
}

export function MenuPreview({ title, hotkey, accent, width, tabs, onAct, onClose }: {
  title: string; hotkey: string; accent: string; width: number; tabs: { name: string; items: ResolvedItem[] }[];
  onAct: Act; onClose?: () => void;
}) {
  const [tab, setTab] = useState(0);
  const at = Math.max(0, Math.min(tab, tabs.length - 1));
  const items = tabs[at]?.items ?? [];
  const [page, setPage] = useState<Record<number, string>>({});
  const [flipped, setFlipped] = useState<Record<string, boolean>>({});

  // Rows above the first subtab show on every page.
  const pages = items.filter((it) => it.type === "subtab");
  const current = pages.find((p) => p.key === page[at]) ?? pages[0];
  let onPage = true, inside = false, folded = false;
  const rows = items.map((it, i) => {
    if (it.type === "subtab") {
      onPage = it === current;
      inside = folded = false;
      return it !== pages[0] ? null : (
        <div key={i} className="ig-tabs ig-subtabs" role="tablist" aria-label="Pages">
          {pages.map((p) => <button key={p.key} role="tab" aria-selected={p === current} className={`ig-tab${p === current ? " on" : ""}`} onClick={() => setPage((s) => ({ ...s, [at]: p.key! }))}>{p.text}</button>)}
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
        <button key={i} type="button" className="ig-section" aria-expanded={!closed} onClick={() => setFlipped((s) => ({ ...s, [id]: !s[id] }))}>
          <span aria-hidden="true">{closed ? "\u25B8" : "\u25BE"}</span> {it.text}
        </button>
      );
    }
    if (folded) return null;
    const row = it.type === "separator" ? <hr className="ig-sep" />
      : it.type === "header" ? <div className="ig-head">{it.text}</div>
      : it.type === "text" ? <div className="ig-text">{it.text}</div>
      : it.type === "reset" ? <ResetRow text={it.text || "Reset to defaults"} onAct={onAct} />
      : <FeatureRow it={it} onAct={onAct} />;
    return <div key={`${i}-${it.id ?? it.type}`} className={inside ? "ig-inside" : undefined}>{row}</div>;
  });

  return (
    <div className="imgui" style={{ ["--ig-accent" as string]: accent || "var(--accent)", width: Math.max(260, Math.min(width, 640)) }}>
      <div className="ig-title">
        <span className="grow">{title || "Mod menu"}</span>
        <span className="ig-hk">{hotkey}</span>
        {onClose && <button className="ig-x" aria-label="Hide the menu" onClick={onClose}>x</button>}
      </div>
      {tabs.length > 1 && (
        <div className="ig-tabs" role="tablist" aria-label="Menu tabs">
          {tabs.map((t, i) => (
            <button key={i} role="tab" aria-selected={i === at} className={`ig-tab${i === at ? " on" : ""}`} onClick={() => setTab(i)}>{t.name || "Tab"}</button>
          ))}
        </div>
      )}
      <div className="ig-body">{items.length === 0 ? <div className="ig-text faint">This tab is empty.</div> : rows}</div>
    </div>
  );
}
