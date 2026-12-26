// Native tools: memory view with a value interpreter, pointer chains,
// disassembly, struct overlays and a guarded function caller.
import { useCallback, useEffect, useState, type ReactNode } from "react";
import type { ChainStep, Json } from "../../protocol";
import { useLoad, usePoll, useStore } from "../../lib/store";
import { refFromExpr, type Picked } from "../../lib/refs";
import type { UsedTarget } from "../../lib/usedby";
import { parseFor, parseValue } from "../../lib/num";
import { Icon } from "../../ui/Icon";
import { CopyButton, Empty, IconBtn, Seg } from "../../ui/controls";
import { Tip } from "../../ui/Tooltip";
import { useToast } from "../../ui/Toast";

type Tool = "memory" | "chain" | "code" | "struct" | "call";
const types = ["float", "double", "int32", "uint32", "int64", "int16", "int8", "uint8", "bool", "ptr"];
const hx = (n: number) => "0x" + n.toString(16).toUpperCase();
const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

// A native pick: feature target, watch and an "rvas" pin when it starts at a module.
export function nativePick(expr: string, valueType: string, label?: string): Picked | null {
  const ref = refFromExpr(expr);
  if (!ref) return null;
  const pin =
    ref.type === "module"
      ? { section: "rvas", name: label ?? "New.Value", entry: { module: ref.module, rva: ref.rva, ...(ref.offsets ? { chain: ref.offsets } : {}), type: valueType } as Record<string, Json> }
      : undefined;
  return { engine: "native", label: label ?? expr, ref, valueType, pin };
}

const usedByCode = (at: string): UsedTarget => ({ engine: "native", name: at, on: { id: at }, isFunction: true });

function useErr() {
  const toast = useToast();
  return (title: string, e: unknown) => toast("error", title, errText(e));
}

function MemoryTool({ expr, setExpr, onFeature, onPin, onWatch }: ToolProps) {
  const { t } = useStore();
  const toast = useToast();
  const fail = useErr();
  const [input, setInput] = useState(expr);
  const [data, setData] = useState<{ address: string; bytes: string; rows: boolean[]; where: { module: string; rva: string } | null } | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [sel, setSel] = useState(0);
  const [vals, setVals] = useState<Record<string, Json> | null>(null);
  const [wType, setWType] = useState("float");
  const [wVal, setWVal] = useState("");

  const base = data ? parseInt(data.address, 16) : 0;
  const selAddr = hx(base + sel);
  const selExpr = sel ? `${expr}+0x${sel.toString(16).toUpperCase()}` : expr;

  const load = useCallback(async (alive: () => boolean = () => true) => {
    try {
      const r = await t.request<typeof data>("mem.read", { expr, size: 256 });
      if (alive()) { setData(r); setError(null); }
    } catch (e) {
      if (alive()) setError(errText(e));
    }
  }, [t, expr]);

  useEffect(() => { setInput(expr); setSel(0); }, [expr]);
  usePoll(load, 1500, [load]);
  useEffect(() => {
    if (!data) return;
    t.request<Record<string, Json>>("mem.value", { address: selAddr }).then(setVals).catch(() => setVals(null));
  }, [t, selAddr, data]);

  const bytes = data?.bytes.split(" ") ?? [];
  return (
    <div className="col" style={{ gap: 12, padding: 14, minHeight: 0 }}>
      <form className="row" onSubmit={(e) => { e.preventDefault(); setExpr(input.trim()); }}>
        <Tip content={<>Address or expression. Examples: <kbd>ExampleGame.exe+0xC030</kbd>, <kbd>[[Game.exe+0x10]+0x8]+0x10</kbd>, or a target name like <kbd>World.Instance</kbd>.</>}>
          <input className="input mono grow" value={input} onChange={(e) => setInput(e.target.value)} aria-label="Address" spellCheck={false} />
        </Tip>
        <button className="btn primary" type="submit"><Icon name="search" size={13} /> Go</button>
      </form>
      {error ? <Empty icon="alert" title="Could not read there">{error}</Empty> : !data ? <div className="skeleton" style={{ height: 300 }} /> : (
        <div className="mem-grid">
          <div className="card" style={{ minWidth: 0, boxShadow: "none" }}>
            <div className="card-head">
              <h3 className="grow mono">{data.address}{data.where ? <span className="faint"> = {data.where.module}+{data.where.rva}</span> : null}</h3>
              <IconBtn icon="chevron" tip="Back 0x100" onClick={() => setExpr(hx(Math.max(0, base - 0x100)))} />
              <IconBtn icon="refresh" tip="Read again" onClick={() => load()} />
            </div>
            {/* One tab stop: arrows, Home and End move the selected byte. */}
            <div className="hex" role="listbox" aria-label="Memory bytes" tabIndex={0} aria-activedescendant={data.rows[sel >> 4] ? `byte-${sel}` : undefined}
              onKeyDown={(e) => {
                const step = ({ ArrowLeft: -1, ArrowRight: 1, ArrowUp: -16, ArrowDown: 16, Home: -(sel % 16), End: 15 - (sel % 16) } as Record<string, number>)[e.key];
                if (step === undefined || e.altKey || e.ctrlKey || e.metaKey) return;
                e.preventDefault();
                const next = Math.max(0, Math.min(data.rows.length * 16 - 1, sel + step));
                setSel(next);
                document.getElementById(`byte-${next}`)?.scrollIntoView({ block: "nearest" });
              }}>
              {data.rows.map((ok, r) => {
                const row = bytes.slice(r * 16, r * 16 + 16);
                return [
                  <span key={"a" + r} className="addr" aria-hidden="true">{hx(base + r * 16).slice(2).padStart(12, "0")}</span>,
                  <span key={"b" + r} className="bytes" role="presentation">
                    {ok ? row.map((b, i) => {
                      const off = r * 16 + i;
                      return <span key={i} id={`byte-${off}`} role="option" aria-selected={off === sel} aria-label={`${b} at offset 0x${off.toString(16)}`} className={`${b === "00" ? "z" : ""} ${off === sel ? "sel" : ""}`} onClick={() => setSel(off)}>{b}</span>;
                    }) : <span className="faint" style={{ width: "auto" }}>?? unreadable</span>}
                  </span>,
                  <span key={"c" + r} className="ascii" aria-hidden="true">{ok ? row.map((b) => { const c = parseInt(b, 16); return c >= 32 && c < 127 ? String.fromCharCode(c) : "."; }).join("") : ""}</span>,
                ];
              })}
            </div>
          </div>
          <div className="card mem-side" style={{ minWidth: 0, boxShadow: "none" }}>
            <div className="card-head"><h3 className="grow">At <span className="mono">{selAddr}</span></h3><CopyButton text={selExpr} label="Copy expression" /></div>
            <div className="mem-vals">
              {vals && Object.entries(vals).filter(([k, v]) => v !== null && v !== "" && !((k === "string" || k === "wstring") && /[\u0000-\u001f\ufffd]/.test(String(v)))).map(([k, v]) => (
                <Tip key={k} content={<><span className="mono">{String(v)}</span><br />Use as {k} in the write box</>}>
                  <button className="mem-val" onClick={() => { setWType(k === "string" || k === "wstring" ? wType : k); setWVal(String(v)); }}>
                    <span className="m-type">{k}</span>
                    <span className="mono ellipsis">{String(v)}</span>
                  </button>
                </Tip>
              ))}
            </div>
            <div className="col" style={{ padding: 12, gap: 8 }}>
              <div className="row">
                <select className="select sm" value={wType} onChange={(e) => setWType(e.target.value)} aria-label="Type">{[...types, "bytes"].map((x) => <option key={x}>{x}</option>)}</select>
                <input className="input sm mono grow" value={wVal} onChange={(e) => setWVal(e.target.value)} placeholder={wType === "bytes" ? "90 90 90" : "value"} aria-label="New value" />
                <button className="btn sm" onClick={async () => {
                  try {
                    await t.request("mem.write", { address: selAddr, type: wType, value: parseFor(wType, wVal) });
                    toast("success", `Wrote ${wVal}`, selAddr);
                    load();
                  } catch (e) { fail("Write failed", e); }
                }}>Write</button>
              </div>
              <div className="row wrap" style={{ gap: 6 }}>
                <button className="btn sm" onClick={() => setExpr(vals?.ptr ? String(vals.ptr) : selAddr)} disabled={!vals?.ptr || vals.ptr === "0x0"}><Icon name="link" size={12} /> Follow pointer</button>
                <ActionRow expr={selExpr} type={wType === "bytes" ? "float" : wType} onFeature={onFeature} onPin={onPin} onWatch={onWatch} />
              </div>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}

function ActionRow({ expr, type, onFeature, onPin, onWatch, label }: { expr: string; type: string; label?: string } & Omit<ToolProps, "expr" | "setExpr" | "onUsedBy">) {
  const p = nativePick(expr, type, label);
  if (!p) return <span className="faint" style={{ fontSize: 12 }}>Use a module address or target to save this.</span>;
  return (
    <>
      <IconBtn icon="eye" tip="Watch this value on Offsets & Log" onClick={() => onWatch(p)} />
      {p.pin && <IconBtn icon="pin" tip="Pin to mod_offsets.json (rvas) so it can be checked after updates" onClick={() => onPin(p)} />}
      <IconBtn icon="features" tip="Save as feature" onClick={() => onFeature(p)} />
    </>
  );
}

function ChainTool({ expr, setExpr, setTool, ...act }: ToolProps & { setTool: (t: Tool) => void }) {
  const { t } = useStore();
  const [base, setBase] = useState(() => expr.replace(/^\[+/, "").split("]")[0] || "ExampleGame.exe+0xC030");
  const [offs, setOffs] = useState<string[]>(["0x8", "0x10"]);
  const [type, setType] = useState("float");
  const [res, setRes] = useState<{ steps: ChainStep[]; address: string | null; error: string | null } | null>(null);
  const [val, setVal] = useState<Json>(null);
  const chainExpr = offs.reduce((acc, o, i) => (i < offs.length - 1 ? `[${acc}]+${o}` : `[${acc}]+${o}`), base);

  usePoll(async (alive) => {
    try {
      const r = await t.request<{ steps: ChainStep[]; address: string | null; error: string | null }>("chain.resolve", { base, offsets: offs });
      if (!alive()) return;
      setRes(r);
      if (r.address) {
        const v = await t.request<Record<string, Json>>("mem.value", { address: r.address });
        if (alive()) setVal(v[type] ?? null);
      } else setVal(null);
    } catch (e) {
      if (alive()) setRes({ steps: [], address: null, error: errText(e) });
    }
  }, 1000, [t, base, JSON.stringify(offs), type]);

  return (
    <div className="col" style={{ gap: 12, padding: 14, maxWidth: 760 }}>
      <p className="muted" style={{ margin: 0 }}>Each step reads a pointer and adds the next offset. The last offset is added, not followed.</p>
      <label className="field"><span>Base</span><input className="input mono" value={base} onChange={(e) => setBase(e.target.value)} spellCheck={false} /></label>
      <div className="field">
        <span>Offsets</span>
        <div className="row wrap" style={{ gap: 6 }}>
          {offs.map((o, i) => (
            <span key={i} className="row" style={{ gap: 2 }}>
              <input className="input sm mono" style={{ width: 86 }} value={o} aria-label={`Offset ${i + 1}`} onChange={(e) => setOffs(offs.map((x, j) => (j === i ? e.target.value : x)))} />
              <IconBtn icon="x" tip="Remove offset" onClick={() => setOffs(offs.filter((_, j) => j !== i))} />
            </span>
          ))}
          <button className="btn sm" onClick={() => setOffs([...offs, "0x0"])}><Icon name="plus" size={12} /> Offset</button>
        </div>
      </div>
      <div className="col" style={{ gap: 4 }}>
        {res?.steps.map((s, i) => (
          <div key={i} className="chain-step">
            <span className="n">{i === res.steps.length - 1 ? "end" : i}</span>
            <span>{s.address}</span>
            <span className={s.value ? "muted" : "faint"}>{i === res.steps.length - 1 ? "" : s.value ? `-> ${s.value}` : "null"}</span>
          </div>
        ))}
        {res?.error && <div className="banner error" style={{ margin: 0 }}><Icon name="alert" size={15} />{res.error}</div>}
      </div>
      <div className="row wrap">
        <select className="select sm" value={type} onChange={(e) => setType(e.target.value)} aria-label="Value type">{types.map((x) => <option key={x}>{x}</option>)}</select>
        <span className="badge accent mono" style={{ height: 26, fontSize: 13 }}>{val === null ? "-" : String(val)}</span>
        <span className="grow" />
        <CopyButton text={chainExpr} label="Copy expression" />
        <button className="btn sm" disabled={!res?.address} onClick={() => { setExpr(res!.address!); setTool("memory"); }}><Icon name="memory" size={12} /> Open in memory</button>
        <ActionRow expr={chainExpr} type={type} {...act} />
      </div>
    </div>
  );
}

function CodeTool({ expr, setExpr, onFeature, onUsedBy }: ToolProps) {
  const { t } = useStore();
  const [lines, setLines] = useState<{ address: string; text: string; len: number }[] | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [input, setInput] = useState(expr);
  useEffect(() => setInput(expr), [expr]);
  useLoad(() => t.request<{ address: string; text: string; len: number }[]>("disasm", { expr, count: 32 }).then((r) => { setLines(r); setError(null); }).catch((e) => setError(errText(e))), [t, expr]);
  const patchPick = (addr: string, len: number, bytes: string): Picked | null => {
    const p = nativePick(addr, "uint8");
    if (!p) return null;
    return { ...p, label: `${addr} (${len} bytes)`, bytes };
  };
  return (
    <div className="col" style={{ gap: 12, padding: 14 }}>
      <form className="row" onSubmit={(e) => { e.preventDefault(); setExpr(input.trim()); }}>
        <input className="input mono grow" value={input} onChange={(e) => setInput(e.target.value)} aria-label="Code address" spellCheck={false} />
        <button className="btn primary" type="submit">Disassemble</button>
        <button className="btn" type="button" disabled={!input.trim()} onClick={() => onUsedBy(usedByCode(input.trim()))}>Used by</button>
      </form>
      {error ? <Empty icon="alert" title="Could not disassemble">{error}</Empty> : !lines ? <div className="skeleton" style={{ height: 240 }} /> : (
        <table className="members">
          <thead><tr><th>Address</th><th>Instruction</th><th /></tr></thead>
          <tbody>
            {lines.map((l) => (
              <tr key={l.address}>
                <td className="m-type">{l.address}</td>
                <td className="m-val">{l.text}</td>
                <td className="m-act">
                  <button className="btn ghost sm" aria-label={`Used by: ${l.address}`} onClick={() => onUsedBy(usedByCode(l.address))}>Used by</button>
                  <IconBtn icon="features" tip={`Save a patch that NOPs this instruction (${l.len} bytes)`} onClick={() => { const p = patchPick(l.address, l.len, Array(l.len).fill("90").join(" ")); if (p) onFeature(p); }} />
                </td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </div>
  );
}

function StructTool({ expr }: ToolProps) {
  const { t } = useStore();
  const fail = useErr();
  const [list, setList] = useState<{ name: string; size: number }[]>([]);
  const [name, setName] = useState("");
  const [addr, setAddr] = useState(expr);
  const [rows, setRows] = useState<{ name: string; offset: string; type: string; address: string; value: Json }[] | null>(null);
  const [error, setError] = useState<string | null>(null);
  useLoad(() => t.request<{ name: string; size: number }[]>("struct.list").then((l) => { setList(l); if (l[0]) setName((n) => n || l[0].name); }).catch(() => {}), [t]);
  usePoll(async (alive) => {
    try {
      const r = await t.request<{ rows: typeof rows }>("struct.view", { expr: addr, struct: name });
      if (alive()) { setRows(r.rows); setError(null); }
    } catch (e) {
      if (alive()) setError(errText(e));
    }
  }, 1000, [t, name, addr], !!name);
  if (!list.length) return <Empty icon="cube" title="No structs registered">Register structs in your mod with <span className="mono">loathe::symbols::add</span> to overlay them on memory.</Empty>;
  return (
    <div className="col" style={{ gap: 12, padding: 14 }}>
      <div className="row">
        <select className="select" value={name} onChange={(e) => setName(e.target.value)} aria-label="Struct">{list.map((s) => <option key={s.name} value={s.name}>{s.name} ({hx(s.size)})</option>)}</select>
        <input className="input mono grow" value={addr} onChange={(e) => setAddr(e.target.value)} aria-label="Struct address" spellCheck={false} />
      </div>
      {error ? <Empty icon="alert" title="Could not read the struct">{error}</Empty> : (
        <table className="members">
          <thead><tr><th>Field</th><th>Offset</th><th>Type</th><th>Value</th></tr></thead>
          <tbody>
            {rows?.map((r) => (
              <tr key={r.name}>
                <td className="m-name">{r.name}</td>
                <td className="m-type">{r.offset}</td>
                <td className="m-type">{r.type}</td>
                <td className="m-val">
                  {/* Follows the game each second, but not while someone is typing in it. */}
                  <input className="val-edit" ref={(el) => { if (el && el !== document.activeElement) el.value = String(r.value); }} onBlur={(e) => { delete e.target.dataset.typed; e.target.value = String(r.value); }} onInput={(e) => { e.currentTarget.dataset.typed = "1"; }} aria-label={`${r.name} value`} onKeyDown={async (e) => {
                    if (e.key !== "Enter" || !e.currentTarget.dataset.typed) return;
                    delete e.currentTarget.dataset.typed;
                    const text = (e.target as HTMLInputElement).value;
                    try { await t.request("mem.write", { address: r.address, type: r.type, value: parseFor(r.type, text) }); }
                    catch (err) { fail("Write failed", err); }
                  }} />
                </td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </div>
  );
}

function CallTool({ expr }: ToolProps) {
  const { t } = useStore();
  const fail = useErr();
  const [addr, setAddr] = useState(expr);
  const [args, setArgs] = useState("");
  const [out, setOut] = useState<string | null>(null);
  return (
    <div className="col" style={{ gap: 12, padding: 14, maxWidth: 640 }}>
      <div className="banner" style={{ margin: 0 }}><Icon name="alert" size={15} />Calls run on the dashboard thread. A crash is caught, but game state the function touches may not be thread safe.</div>
      <label className="field"><span>Function address</span><input className="input mono" value={addr} onChange={(e) => setAddr(e.target.value)} spellCheck={false} /></label>
      <label className="field"><span>Arguments (up to 6, comma separated)</span><input className="input mono" value={args} placeholder="0x1F0A0000, 25" onChange={(e) => setArgs(e.target.value)} spellCheck={false} /><small>Numbers, true or false, or address expressions.</small></label>
      <div className="row">
        <button className="btn primary" onClick={async () => {
          const list: Json[] = args.split(",").map((s) => s.trim()).filter(Boolean).map((s) => (/^-?\d+$/.test(s) ? parseValue(s) : s === "true" ? true : s === "false" ? false : s));
          try { const r = await t.request<{ result: string; resultInt: number }>("func.call", { expr: addr, args: list }); setOut(`${r.result} (${r.resultInt})`); }
          catch (e) { setOut(null); fail("Call failed", e); }
        }}><Icon name="play" size={12} /> Call</button>
        {out && <span className="badge accent mono" style={{ height: 26 }}>returned {out}</span>}
      </div>
    </div>
  );
}

interface ToolProps {
  expr: string;
  setExpr: (e: string) => void;
  onFeature: (p: Picked) => void;
  onPin: (p: Picked) => void;
  onWatch: (p: Picked) => void;
  onUsedBy: (u: UsedTarget) => void;
}

export function NativeTools(props: Omit<ToolProps, "expr" | "setExpr"> & { expr: string; setExpr: (e: string) => void; tool: Tool; setTool: (t: Tool) => void; lead?: ReactNode }) {
  const { tool, setTool, lead, ...rest } = props;
  return (
    <>
      <div className="insp-head wrap" style={{ alignItems: "center" }}>
        {lead}
        <Seg<Tool>
          label="Native tool"
          value={tool}
          onChange={setTool}
          options={[
            { value: "memory", label: "Memory", tip: "Hex view with a value reader and writer" },
            { value: "chain", label: "Pointer chain", tip: "Follow [[base]+a]+b style chains step by step" },
            { value: "code", label: "Code", tip: "Disassemble and turn instructions into patch features" },
            { value: "struct", label: "Struct", tip: "Lay a registered struct over an address" },
            { value: "call", label: "Call", tip: "Call a native function with a crash guard" },
          ]}
        />
      </div>
      {tool === "memory" && <MemoryTool {...rest} />}
      {tool === "chain" && <ChainTool {...rest} setTool={setTool} />}
      {tool === "code" && <CodeTool {...rest} />}
      {tool === "struct" && <StructTool {...rest} />}
      {tool === "call" && <CallTool {...rest} />}
    </>
  );
}
export type { Tool };
