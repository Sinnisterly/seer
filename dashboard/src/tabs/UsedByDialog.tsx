// "Used by": what changes, reads and calls one value, function or class. Each row
// can be followed further, with Back to retrace the trail.
import { useEffect, useState } from "react";
import type { UsedReply, UsedRow } from "../protocol";
import { useStore } from "../lib/store";
import { classRef, follow, groupUsed, isFunctionRow, usedArgs, type UsedTarget } from "../lib/usedby";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";
import { Empty, Seg } from "../ui/controls";

const SHOWN = 12;

type Dir = "to" | "from";
type Actions = { onWatch?: (r: UsedRow) => void; onCode?: (r: UsedRow) => void; onOpen: (r: UsedRow) => void; onFollow: (r: UsedRow) => void; onFeature?: (r: UsedRow) => void };

export function UsedResults({ reply, dir, onOpen, onFollow, onFeature, onCode, onWatch }: { reply: Extract<UsedReply, { ready: true }>; dir: Dir } & Actions) {
  const [all, setAll] = useState<Record<string, boolean>>({});
  const groups = groupUsed(reply.rows, dir);
  const yours = reply.yours ?? [];
  if (!groups.length && !yours.length)
    return <Empty icon="info" title="Nothing found">{reply.note || "Seer found nothing, and cannot say more about why."}</Empty>;
  return (
    <>
      {reply.note && <p className={reply.code ? "faint" : "banner-inline"} style={{ margin: "0 0 10px" }}>{reply.note}</p>}
      {groups.map((g) => (
        <section key={g.how} className="search-group">
          <h3>{g.title} <span className="faint">({g.rows.length})</span></h3>
          <ul>
            {g.rows.slice(0, all[g.how] ? g.rows.length : SHOWN).map((r, i) => {
              const text = (
                <span className="grow">
                  <strong>{r.title}</strong>
                  {/* For "typeof" rows via is the declaration, such as List<Item>, not a way in. */}
                  {r.via && <small>{r.how === "typeof" ? `as ${r.via}` : `through ${r.via}`}</small>}
                </span>
              );
              const can = !!classRef(r);
              return (
                <li key={i} className="used-row">
                  {can ? <button className="search-hit" onClick={() => onOpen(r)}>{text}<Icon name="chevron" size={14} /></button> : <div className="search-hit">{text}</div>}
                  {can && <button className="btn ghost sm" aria-label={`Used by: ${r.title}`} onClick={() => onFollow(r)}>Used by</button>}
                  {can && onCode && isFunctionRow(r, dir) && <button className="btn ghost sm" aria-label={`Code: ${r.title}`} onClick={() => onCode(r)}>Code</button>}
                  {can && onWatch && isFunctionRow(r, dir) && <button className="btn ghost sm" aria-label={`Watch calls: ${r.title}`} onClick={() => onWatch(r)}>Watch calls</button>}
                  {can && onFeature && isFunctionRow(r, dir) && !r.member!.startsWith(".") && (
                    <button className="btn sm" aria-label={`Make a feature from ${r.title}`} onClick={() => onFeature(r)}><Icon name="plus" size={12} /> Feature</button>
                  )}
                </li>
              );
            })}
          </ul>
          {g.rows.length > SHOWN && !all[g.how] && <button className="btn ghost sm" onClick={() => setAll((x) => ({ ...x, [g.how]: true }))}>Show all {g.rows.length}</button>}
        </section>
      ))}
      {yours.length > 0 && (
        <section className="search-group">
          <h3>Your features <span className="faint">({yours.length})</span></h3>
          <ul>{yours.map((n, i) => <li key={i} className="search-hit">{n}</li>)}</ul>
        </section>
      )}
      {reply.more > 0 && <p className="faint">{reply.more.toLocaleString("en-US")} more are not listed.</p>}
    </>
  );
}

export function UsedByDialog({ target, onClose, onOpen, onFeature, onCode, onWatch }: {
  target: UsedTarget | null; onClose: () => void; onOpen: (engine: string, r: UsedRow) => void; onFeature: (engine: string, r: UsedRow) => void; onCode?: (engine: string, r: UsedRow) => void; onWatch?: (engine: string, r: UsedRow) => void;
}) {
  const { t } = useStore();
  const [trail, setTrail] = useState<UsedTarget[]>([]);
  const [dir, setDir] = useState<Dir>("to");
  const [state, setState] = useState<{ key: string; reply?: UsedReply; error?: string } | null>(null);
  useEffect(() => { setTrail([]); setDir("to"); }, [target]);

  const now = target ? trail[trail.length - 1] ?? target : null;
  const key = now ? JSON.stringify(usedArgs(now, dir)) : "";
  useEffect(() => {
    setState(null);
    if (!key) return;
    return follow(() => t.request<UsedReply>("explorer.usedby", JSON.parse(key)), (r) => r.ready, (reply) => setState({ key, reply }), (error) => setState({ key, error }));
  }, [t, key]);

  const cur = state?.key === key ? state : null;
  const reply = cur?.reply;
  const followRow = (r: UsedRow) => {
    setDir("to");
    setTrail((x) => [...x, { engine: now!.engine, name: r.title, on: classRef(r)!, member: r.member, isFunction: now!.engine === "native" || isFunctionRow(r, dir) }]);
  };

  return (
    <Dialog open={!!target} onClose={onClose} wide title={<span className="row"><Icon name="link" size={18} /> Used by: {now?.name}</span>}>
      {now && (
        <>
          <div className="row wrap">
            {trail.length > 0 && <button className="btn sm" onClick={() => { setDir("to"); setTrail((x) => x.slice(0, -1)); }}>Back</button>}
            {now.isFunction && (
              <Seg<Dir> label="Direction" value={dir} onChange={setDir} options={[{ value: "to", label: "What uses it" }, { value: "from", label: "What it uses" }]} />
            )}
          </div>
          <p className="faint" role="status" style={{ margin: 0 }}>
            {cur?.error ? "" : !reply ? "Looking..." : !reply.ready
              ? `Reading the game's code: ${reply.done.toLocaleString("en-US")} of ${reply.total.toLocaleString("en-US")}.`
              : `${(reply.rows.length + (reply.yours?.length ?? 0)).toLocaleString("en-US")} found.`}
          </p>
          {reply && !reply.ready && <progress className="progress" aria-label="Reading the game's code" value={reply.done} max={reply.total || 1} />}
          <div style={{ maxHeight: 420, overflow: "auto" }}>
            {cur?.error ? <div role="alert"><Empty icon="alert" title="Could not look that up">{cur.error}</Empty></div> : reply?.ready ? (
              <UsedResults key={key} reply={reply} dir={dir} onOpen={(r) => onOpen(now.engine, r)} onFollow={followRow}
                onCode={onCode && ((r) => onCode(now.engine, r))}
                onWatch={onWatch && now.engine !== "native" ? (r) => onWatch(now.engine, r) : undefined}
                onFeature={now.engine === "native" ? undefined : (r) => onFeature(now.engine, r)} />
            ) : <div className="skeleton" style={{ height: 120 }} />}
          </div>
        </>
      )}
    </Dialog>
  );
}
