// The code view: what a function does, with names you can follow, Used by and Make a feature.
import { useEffect, useMemo, useRef, useState } from "react";
import { useVirtualizer } from "@tanstack/react-virtual";
import type { CodeLink, CodeReply, EngineId, TypeRef } from "../protocol";
import { codeLines, type Seg as Piece } from "../lib/code";
import type { Picked } from "../lib/refs";
import { useStore } from "../lib/store";
import { classRef, follow, pickFunction, type ClassRef, type UsedTarget } from "../lib/usedby";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";
import { CopyButton, Empty, Seg } from "../ui/controls";
import { Term } from "../ui/Term";
import { useToast } from "../ui/Toast";
import { inspectorParams } from "./CallDialog";
import { FeatureDialog } from "./dialogs";
import { UsedByDialog } from "./UsedByDialog";
import { WatchDialog } from "./Trace";

export interface CodeTarget { engine: string; name: string; on: ClassRef; member?: string; signature?: unknown; isFunction?: boolean }

const viewNames: Record<string, string> = { csharp: "C#", il: "IL", asm: "Assembly" };

const nameOf = (to: CodeLink["to"]) => [(to.type as TypeRef | undefined)?.name ?? (to.type as TypeRef | undefined)?.full, to.member].filter(Boolean).join(".") || to.id || "code";

export function CodeLine({ n, pieces, onLink }: { n: number; pieces: Piece[]; onLink: (to: CodeLink["to"]) => void }) {
  return (
    <>
      <span className="code-num" aria-hidden="true">{n}</span>
      <span className="code-text">
        {pieces.map((p, i) => p.to
          ? <a key={i} href="#" onClick={(e) => { e.preventDefault(); onLink(p.to!); }}>{p.text}</a>
          : p.cls ? <span key={i} className={`tok-${p.cls}`}>{p.text}</span> : p.text)}
      </span>
    </>
  );
}

// Only the lines in view exist, so a very long listing stays quick.
function Listing({ lines, onLink }: { lines: Piece[][]; onLink: (to: CodeLink["to"]) => void }) {
  const box = useRef<HTMLDivElement>(null);
  const v = useVirtualizer({ count: lines.length, getScrollElement: () => box.current, estimateSize: () => 19, overscan: 30, initialRect: { width: 700, height: 420 } });
  return (
    <div className="code-box" ref={box} tabIndex={0} role="region" aria-label="Code">
      <div style={{ height: v.getTotalSize(), position: "relative", minWidth: "max-content" }}>
        {v.getVirtualItems().map((row) => (
          <div key={row.key} className="code-line" style={{ transform: `translateY(${row.start}px)` }}>
            <CodeLine n={row.index + 1} pieces={lines[row.index]} onLink={onLink} />
          </div>
        ))}
      </div>
    </div>
  );
}

export function CodeDialog({ target, onClose }: { target: CodeTarget | null; onClose: () => void }) {
  const { t } = useStore();
  const toast = useToast();
  const [trail, setTrail] = useState<CodeTarget[]>([]);
  const [view, setView] = useState("");
  const [state, setState] = useState<{ key: string; reply?: CodeReply; error?: string } | null>(null);
  const [usedBy, setUsedBy] = useState<UsedTarget | null>(null);
  const [feature, setFeature] = useState<Picked | null>(null);
  const [watch, setWatch] = useState<CodeTarget | null>(null);
  useEffect(() => { setTrail([]); setView(""); }, [target]);

  const now = target ? trail[trail.length - 1] ?? target : null;
  const key = now ? JSON.stringify({ engine: now.engine, ...now.on, member: now.member, signature: now.signature, view: view || undefined }) : "";
  useEffect(() => {
    setState(null);
    if (!key) return;
    return follow(() => t.request<CodeReply>("explorer.code", JSON.parse(key)), (r) => r.ready, (reply) => setState({ key, reply }), (error) => setState({ key, error }));
  }, [t, key]);

  const cur = state?.key === key ? state : null;
  const reply = cur?.reply?.ready ? cur.reply : null;
  const lines = useMemo(() => (reply ? codeLines(reply.text, reply.links ?? [], reply.language) : []), [reply]);

  const go = (next: CodeTarget) => { setTrail((x) => [...x, next]); setView(""); };
  const follow_ = (to: CodeLink["to"]) => {
    const on = classRef(to);
    if (on) go({ engine: now!.engine, name: nameOf(to), on, member: to.member });
  };
  const makeFeature = async (engine: string, on: ClassRef, member: string) => {
    try {
      const { picked, params } = await pickFunction(t, engine as EngineId, on, member);
      setFeature(Object.assign({}, picked, { params: inspectorParams(params ?? 0) }));
    } catch (e) {
      toast("error", "Cannot make a feature from this", e instanceof Error ? e.message : String(e));
    }
  };
  const views = reply?.views ?? [];

  return (
    <>
      <Dialog open={!!target} onClose={onClose} wide title={<span className="row"><Icon name="code" size={18} /> Code: {reply?.title || now?.name}</span>}>
        {now && (
          <>
            <div className="row wrap">
              {trail.length > 0 && <button className="btn sm" onClick={() => { setView(""); setTrail((x) => x.slice(0, -1)); }}>Back</button>}
              {views.length > 1 && <Seg label="Show as" value={view || (reply!.language === "asm" ? "il" : reply!.language)} onChange={setView} options={views.map((value) => ({ value, label: viewNames[value] ?? value }))} />}
              <span className="grow" />
              {reply && <CopyButton text={reply.text} label="Copy the code" />}
              <button className="btn sm" onClick={() => setUsedBy({ engine: now.engine, name: now.name, on: now.on, member: now.member, isFunction: now.isFunction !== false && !!now.member })}>Used by</button>
              {now.member && now.engine !== "native" && <button className="btn sm" onClick={() => setWatch(now)}>Watch calls</button>}
              {now.member && now.engine !== "native" && <button className="btn sm" onClick={() => makeFeature(now.engine, now.on, now.member!)}><Icon name="plus" size={12} /> Make a feature</button>}
            </div>
            {reply?.language === "asm" && <p className="faint">This is <Term k="assembly">assembly</Term>. The names in it show which other functions it calls.</p>}
            {reply?.note && <p className="banner-inline">{reply.note}</p>}
            {reply?.truncated && <p className="faint">The code is very long, so only the first part is shown.</p>}
            {cur?.error ? <div role="alert"><Empty icon="alert" title="Could not read the code">{cur.error}</Empty></div>
              : reply ? <Listing key={key} lines={lines} onLink={follow_} />
              : <><p className="faint" role="status">{(cur?.reply && !cur.reply.ready && cur.reply.note) || "Reading the code..."}</p><div className="skeleton" style={{ height: 200 }} /></>}
          </>
        )}
      </Dialog>
      <UsedByDialog target={usedBy} onClose={() => setUsedBy(null)}
        onOpen={(engine, r) => { const on = classRef(r); if (on) { setUsedBy(null); go({ engine, name: r.title, on, member: r.member }); } }}
        onFeature={(engine, r) => makeFeature(engine, classRef(r)!, r.member!)}
        onWatch={(engine, r) => setWatch({ engine, name: r.title, on: classRef(r)!, member: r.member })} />
      <WatchDialog target={watch} onClose={() => setWatch(null)} />
      <FeatureDialog picked={feature} onClose={() => setFeature(null)} />
    </>
  );
}
