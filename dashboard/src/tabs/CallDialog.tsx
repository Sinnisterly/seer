// The boxes for a function's parameters, used by Discover, the Explorer and the feature dialog.
import { useEffect, useRef, useState } from "react";
import type { DiscoverParam, Json } from "../protocol";
import { parseValue } from "../lib/num";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";

// What a function returned, or a member holds, as text.
export function show(v: Json): string {
  if (v === null || v === undefined) return "null";
  if (typeof v === "number") return Number.isInteger(v) ? String(v) : String(Math.round(v * 10000) / 10000);
  if (typeof v === "string") return v;
  return JSON.stringify(v);
}

// The Explorer sends parameters as "Int32 amount", or only how many there are.
export function inspectorParams(params: string[] | number): DiscoverParam[] {
  if (!Array.isArray(params)) return Array.from({ length: params }, (_, i) => ({ name: `value ${i + 1}`, type: "", kind: "string" as const }));
  return params.map((p, i) => {
    const [type, ...rest] = p.split(" ");
    const kind = /^bool/i.test(type) ? "bool" : /^(u?int(8|16|32|64)?|u?intptr|s?byte|u?short|u?long|float|double|single|decimal)(property)?$/i.test(type) ? "number" : "string";
    return { name: rest.join(" ") || `value ${i + 1}`, type, kind };
  });
}

// Throws a message a beginner can act on, so nothing is called with a wrong value.
export function parseArgs(params: DiscoverParam[], text: string[]): Json[] {
  return params.map((p, i) => {
    const s = text[i] ?? "";
    if (p.kind === "bool") return s === "true";
    if (p.kind === "string") return s;
    if (p.kind === "enum") {
      const choice = p.choices?.[Number(s)];
      if (!choice) throw new Error(`Pick a choice for ${p.name}.`);
      return choice.value;
    }
    const whole = /int|byte|short|long/i.test(p.type);
    let n: number | bigint;
    try {
      n = parseValue(s.trim());
    } catch {
      throw new Error(`${p.name} needs a ${whole ? "whole number, like 5" : "number, like 5 or 2.5"}. ${s.trim() ? `"${s}" is not a number.` : "The box is empty."}`);
    }
    if (whole && typeof n === "number" && !Number.isInteger(n)) throw new Error(`${p.name} needs a whole number, like 5.`);
    return n;
  });
}

// With onAsk, each value also gets the "Let the player change this" box.
export function ParamFields({ params, text, onChange, ask, onAsk }: { params: DiscoverParam[]; text: string[]; onChange: (text: string[]) => void; ask?: boolean[]; onAsk?: (ask: boolean[]) => void }) {
  const set = (i: number, v: string) => onChange(params.map((_, j) => (j === i ? v : (text[j] ?? ""))));
  return (
    <>
      {params.map((p, i) => {
        const field = p.kind === "bool" ? (
          <label className="row">
            <input type="checkbox" checked={text[i] === "true"} onChange={(e) => set(i, String(e.target.checked))} />
            <span className="mono">{p.name}</span>
          </label>
        ) : (
          <label className="field">
            <span className="mono">{p.name} <span className="faint">{p.type}</span></span>
            {p.kind === "enum" ? (
              <select className="select" value={text[i] || "0"} onChange={(e) => set(i, e.target.value)}>
                {p.choices?.map((c, j) => <option key={j} value={j}>{c.name}</option>)}
              </select>
            ) : (
              <input className="input mono" inputMode={p.kind === "number" ? "decimal" : undefined} maxLength={p.kind === "string" ? 256 : undefined} value={text[i] ?? ""} onChange={(e) => set(i, e.target.value)} />
            )}
          </label>
        );
        return (
          <div key={i} className="col" style={{ gap: 4 }}>
            {field}
            {onAsk && (
              <label className="row muted" style={{ fontSize: 12.5 }}>
                <input type="checkbox" checked={!!ask?.[i]} aria-label={`Let the player change this: ${p.name}`} onChange={(e) => onAsk(params.map((_, j) => (j === i ? e.target.checked : !!ask?.[j])))} />
                <span>Let the player change this</span>
              </label>
            )}
          </div>
        );
      })}
    </>
  );
}

// onCall gets the parsed values. The dialog stays open so the call can be tried again.
export function CallDialog({ name, params, onCall, onClose }: { name: string; params: DiscoverParam[]; onCall: (args: Json[]) => void; onClose: () => void }) {
  const [text, setText] = useState<string[]>([]);
  const [problem, setProblem] = useState("");
  // Keyboard users start in the first box, not on the close button. This runs after the dialog has opened.
  const form = useRef<HTMLFormElement>(null);
  useEffect(() => { form.current?.querySelector<HTMLElement>("input, select, button")?.focus(); }, []);
  return (
    <Dialog open onClose={onClose} title={`Call ${name}`}>
      <form
        ref={form}
        className="col"
        style={{ gap: 8 }}
        onSubmit={(e) => {
          e.preventDefault();
          let args: Json[];
          try { args = parseArgs(params, text); } catch (err) { return setProblem(err instanceof Error ? err.message : String(err)); }
          setProblem("");
          onCall(args);
        }}
      >
        <ParamFields params={params} text={text} onChange={setText} />
        {problem && <div role="alert" className="banner"><Icon name="alert" size={15} />{problem}</div>}
        <button className="btn primary" type="submit" style={{ alignSelf: "flex-end" }}><Icon name="play" size={12} /> Call</button>
      </form>
    </Dialog>
  );
}
