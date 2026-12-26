// The ready-made pieces as the menu preview and the pop-out menu draw them.
import { useEffect, useState, type ReactNode } from "react";
import type { Json, ListRow, ResolvedItem, RowsReply } from "../protocol";
import { useOptionalStore } from "../lib/store";
import { RowPicture } from "./PieceDialog";
import { InputField } from "./MenuPreview";

type Act = (a: Record<string, unknown>) => void;
type PieceProps = { it: ResolvedItem; query?: string; open: boolean; onOpen: () => void; onAct: Act };

// Every piece is one row: its name, one control and an arrow. Its settings open under it.
function Fold({ title, open, off, onOpen, control }: { title: string; open: boolean; off: boolean; onOpen: () => void; control?: ReactNode }) {
  return (
    <div className={`gm-line${off ? " off" : ""}`}>
      <button type="button" className="gm-fold" aria-expanded={open} onClick={onOpen}>{title}</button>
      {control}
      <span className="gm-arrow" aria-hidden="true" onClick={onOpen}>{open ? "\u25BE" : "\u25B8"}</span>
    </div>
  );
}

function Grid({ it, query, open, onOpen, onAct }: PieceProps) {
  const t = useOptionalStore()?.t;
  const [q, setQ] = useState("");
  const [asked, setAsked] = useState<ListRow[] | null>(null);
  const [error, setError] = useState("");
  const [chosen, setChosen] = useState<{ row: number; name: string } | null>(null);
  const off = it.available === false;
  // The builder has only where the list is, so it asks the game for the rows once the list is open.
  const key = open && !it.rows && it.source ? JSON.stringify(it.source) : "";
  useEffect(() => {
    setAsked(null);
    setError("");
    if (!key || !t) return;
    let alive = true;
    t.request<RowsReply>("list.rows", { source: JSON.parse(key), limit: 200 })
      .then((r) => { if (alive) setAsked(r.rows); }).catch((e) => { if (alive) setError(e instanceof Error ? e.message : String(e)); });
    return () => { alive = false; };
  }, [t, key]);
  const rows = it.rows ?? asked ?? [];
  // The search box at the top shows its matches. A long list also has its own.
  const looking = (query || q).toLowerCase();
  // The game counts rows from the whole list, so a searched row keeps its own number.
  const shown = rows.map((r, n) => ({ r, row: r.index ?? n })).filter(({ r }) => r.name.toLowerCase().includes(looking)).slice(0, 200);
  // Tiles are only for items with pictures. Without them it is a plain list.
  const tiles = rows.some((r) => r.icon);
  return (
    <div className="gm-item">
      <Fold title={it.title || "Items"} open={open} off={off} onOpen={onOpen} />
      {open && (
        <div className="gm-open">
          {!query && rows.length > 12 && <input className="gm-input" aria-label={`Search ${it.title}`} placeholder="Search" value={q} onChange={(e) => setQ(e.target.value)} />}
          <div className={tiles ? "gm-grid" : "gm-picks"} role="group" aria-label={it.title} style={tiles ? { gridTemplateColumns: `repeat(${it.columns ?? 3}, minmax(0, 1fr))` } : undefined}>
            {shown.map(({ r, row }) => (
              <div key={row} className="gm-pick">
                <button type="button" className={tiles ? "gm-btn gm-cell" : "gm-choice"} disabled={off} aria-pressed={chosen?.row === row} onClick={() => setChosen({ row, name: r.name })}>
                  {r.icon && (r.icon.startsWith("data:") ? <img className="row-picture" src={r.icon} alt="" /> : <RowPicture source={it.source} value={r.value as Json} />)}
                  <span>{r.name}</span>
                </button>
                {chosen?.row === row && <button type="button" className="gm-btn main" disabled={off} onClick={() => onAct({ op: "grid.run", item: it.key, row, name: r.name })}>Use</button>}
              </div>
            ))}
          </div>
          {!off && !shown.length && <div className="gm-help">{error || (rows.length ? "Nothing matches." : "Nothing in this list yet.")}</div>}
          {chosen && it.inputs?.map((input, n) => (
            // The picked row fills one input, so the others count around it.
            <InputField key={n} input={input} off={off} send={(value) => onAct({ op: "input", id: it.id, index: n + (n >= (it.input ?? 0) ? 1 : 0), value })} />
          ))}
          {off && <div className="gm-reason">{it.reason}</div>}
        </div>
      )}
    </div>
  );
}

function Spots({ it, open, onOpen, onAct }: PieceProps) {
  const off = it.available === false;
  const [asking, setAsking] = useState<number | null>(null);
  return (
    <div className="gm-item">
      <Fold title={it.title || "Teleport"} open={open} off={off} onOpen={onOpen} />
      {open && (
        <div className="gm-open">
          <div className="gm-line">
            <button type="button" className="gm-btn main" disabled={off} onClick={() => onAct({ op: "spot.add" })}>Save this spot</button>
            {it.back && <button type="button" className="gm-btn" disabled={off} onClick={() => onAct({ op: "spot.back" })}>Go back</button>}
          </div>
          {it.spots?.map((s) => (
            <div key={s.index} className="gm-line gm-spot">
              <span className="gm-label">{s.name}{s.map ? <small className="gm-help"> {s.map}</small> : null}</span>
              {asking === s.index ? (
                <>
                  <span>Remove?</span>
                  <button type="button" className="gm-btn main" onClick={() => { setAsking(null); onAct({ op: "spot.remove", index: s.index }); }}>Yes</button>
                  <button type="button" className="gm-btn" onClick={() => setAsking(null)}>Cancel</button>
                </>
              ) : (
                <>
                  <button type="button" className="gm-mark gm-hover" aria-label={`Remove ${s.name}`} onClick={() => setAsking(s.index)}>x</button>
                  <button type="button" className="gm-btn" disabled={off} aria-label={`Go to ${s.name}`} onClick={() => onAct({ op: "spot.go", index: s.index })}>Go</button>
                </>
              )}
            </div>
          ))}
          {!off && !it.spots?.length && <div className="gm-help">No saved spots yet.</div>}
          {off && <div className="gm-reason">{it.reason}</div>}
        </div>
      )}
    </div>
  );
}

// ESP, radar and aim assist: a switch on the row, the range (and the aim key) inside.
function Overlay({ it, open, onOpen, onAct }: PieceProps) {
  const off = it.available === false;
  const title = it.title || (it.type === "esp" ? "ESP" : it.type === "radar" ? "Radar" : "Aim assist");
  return (
    <div className="gm-item">
      <Fold title={title} open={open} off={off} onOpen={onOpen}
        control={<input type="checkbox" role="switch" className="gm-switch" aria-label={title} checked={!!it.on} disabled={off} onChange={(e) => onAct({ op: "enabled", id: it.id, on: e.target.checked })} />} />
      {open && (
        <div className="gm-open">
          {it.type === "aim" && it.key && <div className="gm-line"><span className="gm-label">Key</span><kbd className="gm-key">{it.key}</kbd></div>}
          {(it.type !== "radar" || it.range !== undefined) && (
            <label className="gm-line">
              <span className="gm-label">Range</span>
              <input className="gm-input gm-num" type="number" min={1} max={10000} disabled={off} defaultValue={it.range} key={it.range}
                onBlur={(e) => { const value = Number(e.target.value); if (value >= 1 && value !== it.range) onAct({ op: "value", id: it.id, value: Math.min(10000, value) }); }}
                onKeyDown={(e) => { if (e.key === "Enter") e.currentTarget.blur(); }} />
              <span>m</span>
            </label>
          )}
          {off && <div className="gm-reason">{it.reason}</div>}
        </div>
      )}
    </div>
  );
}

export function PieceRow(props: PieceProps) {
  if (props.it.type === "grid") return <Grid {...props} />;
  if (props.it.type === "spots") return <Spots {...props} />;
  return <Overlay {...props} />;
}
