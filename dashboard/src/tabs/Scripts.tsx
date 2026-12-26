// The "Advanced" part of the Menu Builder: write Lua scripts, check them, run and stop them.
import { useEffect, useRef, useState } from "react";
import type { MenuItem, ScriptCheck, ScriptLog } from "../protocol";
import { useStore } from "../lib/store";
import { EXAMPLES, indentAt } from "../lib/scripts";
import { Icon } from "../ui/Icon";
import { useToast } from "../ui/Toast";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

// A plain textarea with line numbers. Tab indents; Escape, then Tab, moves on.
export function Editor({ value, label, errorLine, onChange }: { value: string; label: string; errorLine?: number; onChange: (text: string) => void }) {
  const gutter = useRef<HTMLDivElement>(null);
  const leaving = useRef(false);
  const lines = value.split("\n").length;
  // The numbers and the text share one height, in the editor's 19px lines.
  const height = Math.min(24, Math.max(10, lines + 1)) * 19 + 12;
  return (
    <div className="script-editor">
      <div className="script-nums" ref={gutter} style={{ height }} aria-hidden="true">
        {Array.from({ length: lines }, (_, i) => <div key={i} className={i + 1 === errorLine ? "bad" : undefined}>{i + 1}</div>)}
      </div>
      <textarea className="script-text" aria-label={label} spellCheck={false} autoCapitalize="off" autoComplete="off" wrap="off" style={{ height }} maxLength={200_000}
        value={value} onChange={(e) => onChange(e.target.value)}
        onScroll={(e) => { if (gutter.current) gutter.current.scrollTop = e.currentTarget.scrollTop; }}
        onKeyDown={(e) => {
          if (e.key === "Escape") { leaving.current = true; e.preventDefault(); return; }
          const skip = leaving.current;
          if (e.key !== "Shift") leaving.current = false;
          if (e.key !== "Tab" || skip || e.shiftKey || e.ctrlKey || e.altKey) return;
          e.preventDefault();
          const box = e.currentTarget, next = indentAt(value, box.selectionStart, box.selectionEnd);
          onChange(next.text);
          requestAnimationFrame(() => box.setSelectionRange(next.caret, next.caret));
        }} />
    </div>
  );
}

function ScriptCard({ it, running, onChange, onRemove, onRan }: { it: MenuItem; running: boolean; onChange: (patch: Partial<MenuItem>) => void; onRemove: () => void; onRan: () => void }) {
  const { t } = useStore();
  const toast = useToast();
  const [check, setCheck] = useState<ScriptCheck | null>(null);
  const text = it.text ?? "";
  useEffect(() => {
    let alive = true;
    const id = setTimeout(() => t.request<ScriptCheck>("script.check", { text }).then((r) => { if (alive) setCheck(r); }).catch(() => {}), 400);
    return () => { alive = false; clearTimeout(id); };
  }, [t, text]);
  const name = it.title || "Script";
  const bad = check && !check.ok ? check : null;
  const call = async (op: "script.run" | "script.stop") => {
    try {
      await t.request(op, op === "script.run" ? { id: it.id!, text } : { id: it.id! });
      onRan();
    } catch (e) {
      toast("error", op === "script.run" ? "Could not run the script" : "Could not stop the script", errText(e));
    }
  };
  return (
    <fieldset className="piece-group">
      <legend>{name}{running ? " (running)" : ""}</legend>
      <div className="row wrap">
        <label className="field grow"><span>Script name</span><input className="input" value={it.title ?? ""} maxLength={64} onChange={(e) => onChange({ title: e.target.value })} /></label>
        <button type="button" className="btn sm" disabled={!!bad || !text.trim()} aria-label={`Run ${name}`} onClick={() => call("script.run")}><Icon name="play" size={12} /> Run</button>
        <button type="button" className="btn sm" disabled={!running} aria-label={`Stop ${name}`} onClick={() => call("script.stop")}>Stop</button>
        <button type="button" className="btn sm danger" aria-label={`Remove ${name}`} onClick={async () => { if (running) await call("script.stop"); onRemove(); }}>Remove</button>
      </div>
      <Editor label={`Code of ${name}`} value={text} errorLine={bad?.line} onChange={(next) => onChange({ text: next })} />
      <p className={bad ? "banner-inline risk" : "faint"} role="status">{bad ? `${bad.line ? `Line ${bad.line}: ` : ""}${bad.error}` : "Press Escape, then Tab, to leave the editor."}</p>
    </fieldset>
  );
}

export function Scripts({ scripts, onAdd, onChange, onRemove }: {
  scripts: (MenuItem & { k: number })[]; onAdd: (title: string, text: string) => void; onChange: (k: number, patch: Partial<MenuItem>) => void; onRemove: (k: number) => void;
}) {
  const { t } = useStore();
  const [open, setOpen] = useState(false);
  const [log, setLog] = useState<ScriptLog["lines"]>([]);
  const [running, setRunning] = useState<string[]>([]);
  const [poke, setPoke] = useState(0);
  const since = useRef(0);
  useEffect(() => {
    if (!open) return;
    let alive = true;
    const ask = () => t.request<ScriptLog>("script.log", { since: since.current }).then((r) => {
      if (!alive) return;
      setRunning(r.running ?? []);
      const fresh = r.lines.filter((l) => l.seq > since.current);
      if (!fresh.length) return;
      since.current = fresh[fresh.length - 1].seq;
      setLog((x) => [...x, ...fresh].slice(-200));
    }).catch(() => {});
    ask();
    const id = setInterval(ask, 1000);
    return () => { alive = false; clearInterval(id); };
  }, [t, open, poke]);
  return (
    <details className="script-part" open={open} onToggle={(e) => setOpen(e.currentTarget.open)}>
      <summary>Advanced: scripts{scripts.length ? ` (${scripts.length})` : ""}</summary>
      {open && (
        <div className="col" style={{ gap: 10 }}>
          <p className="faint">Short Lua programs for things the ready-made pieces cannot do. They are saved with your menu. Seer blocks scripts from opening files, using the internet and starting programs, but a script can still change or damage the game and its saves.</p>
          {scripts.map((it) => (
            <ScriptCard key={it.k} it={it} running={running.includes(it.id!)} onChange={(patch) => onChange(it.k, patch)} onRemove={() => onRemove(it.k)} onRan={() => setPoke((n) => n + 1)} />
          ))}
          <div className="row wrap" role="group" aria-label="Add a script">
            <button type="button" className="btn sm" onClick={() => onAdd("My script", "")}><Icon name="plus" size={12} /> New script</button>
            <span className="faint">or start from an example:</span>
            {EXAMPLES.map((x) => <button key={x.title} type="button" className="btn sm" onClick={() => onAdd(x.title, x.text)}>{x.title}</button>)}
          </div>
          <div>
            <strong>Log</strong>
            <div className="script-log" role="log" aria-label="Script log" tabIndex={0}>
              {log.length === 0 ? <div className="faint">Nothing yet. Run a script.</div> : log.map((l) => (
                <div key={l.seq} className={l.level === "error" ? "bad" : undefined}>{l.line ? `Line ${l.line}: ` : ""}{l.text}</div>
              ))}
            </div>
          </div>
        </div>
      )}
    </details>
  );
}
