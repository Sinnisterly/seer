// "Find by shape": finds a class by what is inside it, for games whose names are scrambled.
import { useEffect, useState } from "react";
import type { EngineId, SearchResult, ShapeReply, ShapeRow } from "../protocol";
import { shapeArgs, typeChoices, type ShapeForm, type TypeChoice } from "../lib/shape";
import { useStore } from "../lib/store";
import { Icon } from "../ui/Icon";
import { Empty, IconBtn } from "../ui/controls";
import { ShapeSwitches, type ShapeFilters } from "./ShapeSwitches";

const bases: Partial<Record<EngineId, string[]>> = {
  unity: ["MonoBehaviour", "ScriptableObject"],
  unreal: ["Actor", "Pawn", "Character", "ActorComponent", "UserWidget"],
  godot: ["Node", "Node2D", "Node3D", "CharacterBody2D", "CharacterBody3D", "Resource"],
  dotnet: ["MonoBehaviour", "Node"],
};
const num = (n: number) => n.toLocaleString("en-US");
const plural = (n: number, word: string) => `${num(n)} ${word}${n === 1 ? "" : "s"}`;

export const shapePick = (r: ShapeRow): SearchResult => ({ group: "class", type: r.type, title: r.title, subtitle: r.subtitle, kind: r.kind });

export function ShapePanel({ engine, form, setForm, filters, setFilters, listReady, onPick }: {
  engine: EngineId; form: ShapeForm; setForm: (f: ShapeForm) => void; filters: ShapeFilters; setFilters: (v: ShapeFilters) => void; listReady: boolean; onPick: (r: SearchResult) => void;
}) {
  const { t } = useStore();
  const [reply, setReply] = useState<ShapeReply | null>(null);
  const [err, setErr] = useState("");
  const args = shapeArgs(form, engine);
  const live = filters.liveOnly && !filters.liveNote;
  // "In use right now" is a condition of its own. "Hide empty" is not.
  const asked = args || live ? JSON.stringify({ ...args, hide_empty: filters.hideEmpty, live }) : "";
  useEffect(() => {
    setReply(null);
    setErr("");
    if (!asked) return;
    let alive = true;
    const id = setTimeout(() => {
      t.request<ShapeReply>("explorer.shape", { engine, ...JSON.parse(asked), limit: 200 })
        .then((r) => {
          if (!alive) return;
          setReply(r);
          if (r.live_note) setFilters({ ...filters, liveOnly: false, liveNote: r.live_note });
        })
        .catch((e) => { if (alive) setErr(e instanceof Error ? e.message : String(e)); });
    }, 300);
    return () => { alive = false; clearTimeout(id); };
    // listReady: searches again once the whole game has been read.
  }, [t, engine, asked, listReady]);

  const set = (part: Partial<ShapeForm>) => setForm({ ...form, ...part });
  const row = (i: number, part: Partial<ShapeForm["contains"][number]>) => set({ contains: form.contains.map((c, n) => (n === i ? { ...c, ...part } : c)) });
  const rows = reply?.results ?? [];

  return (
    <div className="col" style={{ gap: 12 }}>
      <p className="muted" style={{ margin: 0 }}>Find a class by what is inside it. Handy when the game's names are scrambled.</p>
      <ShapeSwitches value={filters} onChange={setFilters} />
      <label className="field">
        <span>Built on</span>
        <input className="input" list="shape-bases" autoFocus placeholder={bases[engine] ? `Like ${bases[engine][0]}` : "A class name"} value={form.base} onChange={(e) => set({ base: e.target.value })} />
        <datalist id="shape-bases">{bases[engine]?.map((b) => <option key={b} value={b} />)}</datalist>
      </label>
      <fieldset className="shape-group">
        <legend>Contains</legend>
        {form.contains.map((c, i) => (
          <div key={i} className="row wrap">
            <select className="select" aria-label={`Kind of value ${i + 1}`} value={c.type} onChange={(e) => row(i, { type: e.target.value as TypeChoice })}>
              {typeChoices.map(([v, label]) => <option key={v} value={v}>{label}</option>)}
            </select>
            {c.type === "other" && <input className="input" style={{ width: 150 }} aria-label={`Type name ${i + 1}`} placeholder="Type name" value={c.other} onChange={(e) => row(i, { other: e.target.value })} />}
            <span className="muted">at least</span>
            <input className="input shape-num" type="number" min={1} aria-label={`How many ${i + 1}`} value={c.min} onChange={(e) => row(i, { min: e.target.value })} />
            <IconBtn icon="x" tip={`Remove value ${i + 1}`} onClick={() => set({ contains: form.contains.filter((_, n) => n !== i) })} />
          </div>
        ))}
        <button type="button" className="btn ghost sm" style={{ alignSelf: "flex-start" }} onClick={() => set({ contains: [...form.contains, { type: "int", other: "", min: "1" }] })}>
          <Icon name="plus" size={12} /> Add a value
        </button>
      </fieldset>
      <fieldset className="shape-group">
        <legend>Number of fields</legend>
        <div className="row">
          <input className="input shape-num" type="number" min={0} aria-label="Fewest fields" placeholder="from" value={form.from} onChange={(e) => set({ from: e.target.value })} />
          <span className="muted">to</span>
          <input className="input shape-num" type="number" min={0} aria-label="Most fields" placeholder="to" value={form.to} onChange={(e) => set({ to: e.target.value })} />
        </div>
      </fieldset>
      <details>
        <summary>More options</summary>
        <div className="col" style={{ gap: 10, marginTop: 8 }}>
          <label className="field">
            <span>Values in this exact order</span>
            <input className="input" placeholder="Whole number, Decimal, Yes or no" value={form.ordered} onChange={(e) => set({ ordered: e.target.value })} />
          </label>
          <label className="field">
            <span>Has a function that takes</span>
            <input className="input" placeholder="Decimal, Text" value={form.params} onChange={(e) => set({ params: e.target.value })} />
            <small>In order, with commas. Write * for any one value, or none for a function that takes nothing.</small>
          </label>
          <label className="field">
            <span>And gives back</span>
            <input className="input" placeholder="Yes or no" value={form.returns} onChange={(e) => set({ returns: e.target.value })} />
          </label>
          <label className="field">
            <span>In the game file</span>
            <input className="input" placeholder={engine === "unity" ? "Assembly-CSharp" : "Part of a file name"} value={form.module} onChange={(e) => set({ module: e.target.value })} />
          </label>
        </div>
      </details>
      <div aria-live="polite">
        {!asked ? <p className="faint">Fill in at least one thing to look for.</p>
          : err ? <Empty icon="alert" title="Search failed">{err}</Empty>
          : reply === null ? <div className="skeleton" style={{ height: 120 }} />
          : rows.length === 0 ? <Empty icon="search" title="No class found">{reply.note || "Try asking for less."}</Empty>
          : (
            <div className="search-group" onKeyDown={arrows}>
              {reply.note && <p className="faint">{reply.note}</p>}
              <h4>Classes <span className="faint">{num(reply.total ?? rows.length)}</span></h4>
              <ul>
                {rows.map((r, i) => (
                  <li key={`${r.type.module}:${r.type.full}:${i}`}>
                    <button type="button" className="search-hit" onClick={() => onPick(shapePick(r))}>
                      <span className="grow">
                        <strong>{r.title}</strong>
                        <small>{[r.base && `built on ${r.base.split(".").pop()}`, plural(r.fields, "field"), r.sample.join(", ")].filter(Boolean).join(" · ")}</small>
                      </span>
                      {!!r.live && <span className="faint">{num(r.live)} in use</span>}
                      <Icon name="chevron" size={14} />
                    </button>
                  </li>
                ))}
              </ul>
              {reply.partial && <p className="faint">Showing the first matches. Add more to narrow it down.</p>}
            </div>
          )}
      </div>
    </div>
  );
}

// Up and Down move between the results.
function arrows(e: React.KeyboardEvent<HTMLElement>) {
  if (e.key !== "ArrowDown" && e.key !== "ArrowUp") return;
  const all = [...e.currentTarget.querySelectorAll<HTMLElement>(".search-hit")];
  const at = all.indexOf(e.target as HTMLElement);
  if (at < 0) return;
  e.preventDefault();
  all[Math.max(0, Math.min(all.length - 1, at + (e.key === "ArrowDown" ? 1 : -1)))].focus();
}
