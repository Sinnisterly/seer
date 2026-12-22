// Signature Health & Watches: target status, repairs, watches, hooks and the live log.
import { useVirtualizer } from "@tanstack/react-virtual";
import { Fragment, useEffect, useMemo, useRef, useState } from "react";
import type { HookRow, Json, LogLine, Status, Target, TargetList, Watch } from "../protocol";
import { useEvent, useLoad, useRequest, useStore } from "../lib/store";
import { Icon } from "../ui/Icon";
import { CopyButton, Empty, IconBtn, Seg, Sparkline, StatusBadge, Switch, download } from "../ui/controls";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";

// {engine:"unity", class:"PlayerHealth", field:"currentHealth"} -> "unity: PlayerHealth.currentHealth"
function refText(r: unknown) {
  const o = (r && typeof r === "object" ? r : {}) as Record<string, unknown>;
  const m = o.field ?? o.property ?? o.method ?? o.binding ?? (o.offset ? `+${o.offset}` : "");
  return `${o.engine ?? "?"}: ${o.path ?? o.class ?? ""}${m ? "." + m : ""}`;
}

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

function Stats({ targets }: { targets: Target[] }) {
  const n = (s: Status) => targets.filter((t) => t.status === s).length;
  const cards: { s: Status; k: string; tip: string }[] = [
    { s: "ok", k: "OK", tip: "Found where they were expected." },
    { s: "healed", k: "Healed", tip: "Moved after an update and found again. Press Save to keep the new spots." },
    { s: "pending", k: "Needs you", tip: "More than one match. Pick the right candidate in the table." },
    { s: "broken", k: "Broken", tip: "Not found. Features that use them are off; everything else keeps working." },
  ];
  return (
    <div className="stats">
      {cards.map((c) => (
        <Tip key={c.s} content={c.tip}>
          <div className="card stat" tabIndex={0} style={{ ["--c" as string]: `var(--${c.s})` }}>
            <div className="k"><span className={`badge ${c.s}`} style={{ padding: 0, background: "none" }}><span className="dot" /></span>{c.k}</div>
            <div className="v">{n(c.s)}</div>
          </div>
        </Tip>
      ))}
    </div>
  );
}

function TargetsCard() {
  const { t } = useStore();
  const toast = useToast();
  const { data, reload } = useRequest<TargetList>("targets.list", {});
  const [open, setOpen] = useState<string | null>(null);
  const [filter, setFilter] = useState<"all" | "problems">("all");
  useEvent("targets", () => reload());

  if (!data) return <div className="card skeleton" style={{ height: 320 }} />;
  const rows = data.targets.filter((x) => filter === "all" || x.status !== "ok");
  const statusOrder: Record<Status, number> = { broken: 0, pending: 1, healed: 2, ok: 3 };
  rows.sort((a, b) => statusOrder[a.status] - statusOrder[b.status] || a.name.localeCompare(b.name));

  const rescan = async (name = "") => {
    try {
      await t.request("targets.rescan", { name });
      toast("info", name ? `Rescanned ${name}` : "Rescanned every target");
    } catch (e) { toast("error", "Rescan failed", errText(e)); }
  };
  const approve = async (name: string, rva: string, index: number, what: string) => {
    try {
      await t.request("targets.approve", { name, rva, index });
      toast("success", `${name}: using ${what}`, "Live now. Press Save to keep it.");
      setOpen(null);
    } catch (e) { toast("error", "Could not approve", errText(e)); }
  };

  return (
    <>
      <Stats targets={data.targets} />
      <div className="card">
        <div className="card-head">
          <h2 className="grow">Targets</h2>
          <Seg label="Show" value={filter} onChange={setFilter} options={[{ value: "all", label: "All", tip: "Every target" }, { value: "problems", label: "Problems", tip: "Hide targets that are OK" }]} />
          <Tip content="Run every anchor again and report what moved">
            <button className="btn sm" onClick={() => rescan()}><Icon name="scan" size={13} /> Rescan all</button>
          </Tip>
        </div>
        {rows.length === 0 ? <Empty icon="check" title="Nothing needs attention">Every target was found where it was expected.</Empty> : (
          <div style={{ overflow: "auto" }}>
            <table className="table">
              <thead><tr><th>Name</th><th>Status</th><th>Where</th><th>Details</th><th /></tr></thead>
              <tbody>
                {rows.map((x) => (
                  <Fragment key={x.section + x.name}>
                    <tr>
                      <td>
                        <div style={{ fontWeight: 600 }}>{x.name}</div>
                        <div className="faint" style={{ fontSize: 11.5 }}>{x.section} / {x.module}</div>
                      </td>
                      <td><StatusBadge status={x.status} /></td>
                      <td className="num">{x.rva ? <Tip content={`Address this session: ${x.address}`}><span tabIndex={0}>{x.rva}</span></Tip> : <span className="faint">-</span>}{x.section !== "rvas" && x.seen && x.rva && x.seen.toLowerCase() !== x.rva.toLowerCase() ? <div className="faint" style={{ fontSize: 11 }}>was {x.seen}</div> : null}</td>
                      <td className="muted" style={{ fontSize: 12.5, maxWidth: 320 }}>{x.reason || (x.via ? `via ${x.via}` : "")}</td>
                      <td style={{ whiteSpace: "nowrap", textAlign: "right" }}>
                        {x.candidates.length > 0 && (
                          <Tip content={x.status === "pending" ? "Pick the right match" : "Show the matches that were found"}>
                            <button className={`btn sm ${x.status === "pending" ? "primary" : ""}`} aria-expanded={open === x.name} onClick={() => setOpen(open === x.name ? null : x.name)}>
                              {x.candidates.length} {x.candidates.length === 1 ? "match" : "matches"} <Icon name="down" size={12} />
                            </button>
                          </Tip>
                        )}
                        <IconBtn icon="refresh" tip={`Rescan ${x.name}`} onClick={() => rescan(x.name)} />
                      </td>
                    </tr>
                    {open === x.name && (
                      <tr>
                        <td colSpan={5} style={{ background: "var(--panel-2)" }}>
                          <div className="col" style={{ gap: 6 }}>
                            {x.candidates.map((c, i) => (
                              <div key={i} className="row" style={{ gap: 10 }}>
                                {!c.named && <span className="mono" style={{ minWidth: 90 }}>{c.rva}</span>}
                                <span className={`badge ${c.strong ? "ok" : ""}`}>{c.votes} {c.votes === 1 ? "vote" : "votes"}</span>
                                {c.verified && <Tip content="The bytes at this spot match site.verify"><span className="badge healed" tabIndex={0}><Icon name="check" size={11} /> verified</span></Tip>}
                                <span className="muted grow" style={{ fontSize: 12 }}>{c.named ? c.note : `${c.sources.join(", ")}${c.note ? ` - ${c.note}` : ""}`}</span>
                                <button className="btn sm" onClick={() => approve(x.name, c.rva, i, c.named ? c.note : c.rva)}>Use this</button>
                              </div>
                            ))}
                          </div>
                        </td>
                      </tr>
                    )}
                  </Fragment>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </div>
    </>
  );
}

function WatchesCard() {
  const { t } = useStore();
  const toast = useToast();
  const { data, reload, setData } = useRequest<Watch[]>("watches.list", {});
  const hist = useRef(new Map<number, number[]>());
  const [, force] = useState(0);
  const [adding, setAdding] = useState(false);
  const [expr, setExpr] = useState("");
  const [type, setType] = useState("float");

  useEvent<{ t: number; values: { id: number; value: Json }[] }>("watch", (d) => {
    for (const v of d.values) {
      const h = hist.current.get(v.id) ?? [];
      // 64-bit values too large for a double arrive as strings. The graph can round them.
      if (typeof v.value === "number" || (typeof v.value === "string" && /^-?\d{16,}$/.test(v.value))) h.push(Number(v.value));
      if (h.length > 60) h.shift();
      hist.current.set(v.id, h);
    }
    setData((w) => w?.map((x) => ({ ...x, value: d.values.find((v) => v.id === x.id)?.value ?? x.value })) ?? w);
    force((n) => n + 1);
  });

  const add = async () => {
    try {
      await t.request("watches.add", { expr, type, label: expr });
      setExpr("");
      setAdding(false);
      reload();
    } catch (e) { toast("error", "Could not watch that", errText(e)); }
  };

  return (
    <div className="card">
      <div className="card-head">
        <h2 className="grow">Watches</h2>
        <Tip content="Watch an address or pointer chain">
          <button className="btn sm" onClick={() => setAdding((a) => !a)}><Icon name="plus" size={13} /> Add</button>
        </Tip>
      </div>
      {adding && (
        <form className="row" style={{ padding: 10, borderBottom: "1px solid var(--line)" }} onSubmit={(e) => { e.preventDefault(); add(); }}>
          <input className="input sm mono grow" autoFocus placeholder="[Game.exe+0xC030]+0x10" value={expr} onChange={(e) => setExpr(e.target.value)} aria-label="Expression" />
          <select className="select sm" value={type} onChange={(e) => setType(e.target.value)} aria-label="Type">{["float", "double", "int32", "uint32", "int64", "bool", "ptr"].map((x) => <option key={x}>{x}</option>)}</select>
          <button className="btn sm primary" type="submit">Watch</button>
        </form>
      )}
      {!data ? <div className="skeleton" style={{ height: 100, margin: 12 }} /> : data.length === 0 ? (
        <Empty icon="eye" title="No watches">Use the eye button in the Explorer, or add an address here.</Empty>
      ) : (
        <div className="col" style={{ padding: 6, gap: 2 }}>
          {data.map((w) => (
            <div key={w.id} className="row" style={{ padding: "6px 8px", borderRadius: 8 }}>
              <Tip content={<>{w.label}<br /><span className="mono">{w.expr || refText(w.engineRef)}</span></>}>
                <div className="grow" style={{ minWidth: 0 }} tabIndex={0}>
                  <div className="ellipsis" style={{ fontWeight: 600, fontSize: 13 }}>{w.label}</div>
                  <div className="faint mono ellipsis" style={{ fontSize: 11 }}>{w.expr || refText(w.engineRef)}</div>
                </div>
              </Tip>
              <Sparkline values={hist.current.get(w.id) ?? []} width={96} height={26} />
              <span className="mono" style={{ minWidth: 64, textAlign: "right", fontSize: 13 }}>{w.value === null ? <span className="faint">-</span> : typeof w.value === "number" ? Math.round(w.value * 100) / 100 : String(w.value)}</span>
              <IconBtn icon="x" tip="Stop watching" onClick={async () => { await t.request("watches.remove", { id: w.id }).catch(() => {}); reload(); }} />
            </div>
          ))}
        </div>
      )}
    </div>
  );
}

function HooksCard() {
  const { t } = useStore();
  const toast = useToast();
  const { data, reload } = useRequest<{ backend: string; hooks: HookRow[] }>("hooks.list", {});
  useEvent("targets", () => reload());
  return (
    <div className="card">
      <div className="card-head">
        <h2 className="grow">Hooks</h2>
        {data && <Tip content="Hook library this build uses"><span className="badge" tabIndex={0}>{data.backend}</span></Tip>}
      </div>
      {!data ? <div className="skeleton" style={{ height: 80, margin: 12 }} /> : data.hooks.length === 0 ? (
        <Empty icon="hook" title="No hooks">Hooks your mod installs with <span className="mono">loathe::hooks</span> show here.</Empty>
      ) : (
        <div className="col" style={{ padding: 6, gap: 2 }}>
          {data.hooks.map((h) => (
            <div key={h.name} className="row" style={{ padding: "6px 8px" }}>
              <Tip content={h.error || h.target}>
                <div className="grow" style={{ minWidth: 0 }} tabIndex={0}>
                  <div style={{ fontWeight: 600, fontSize: 13 }}>{h.name}</div>
                  <div className={`${h.error ? "" : "faint"} ellipsis`} style={{ fontSize: 11.5, color: h.error ? "var(--broken)" : undefined }}>{h.error || h.target}</div>
                </div>
              </Tip>
              <Tip content={h.error ? "Can not be switched while its target is broken" : h.enabled ? "Turn this hook off" : "Turn this hook on"}>
                <span>
                  <Switch checked={h.enabled} disabled={!!h.error} label={`Hook ${h.name}`} onChange={async (on) => {
                    try { await t.request("hooks.toggle", { name: h.name, on }); reload(); } catch (e) { toast("error", "Could not switch the hook", errText(e)); }
                  }} />
                </span>
              </Tip>
            </div>
          ))}
        </div>
      )}
    </div>
  );
}

function LogCard() {
  const { t } = useStore();
  const [lines, setLines] = useState<LogLine[]>([]);
  const [level, setLevel] = useState<"all" | "info" | "warn" | "error">("all");
  const [q, setQ] = useState("");
  const [follow, setFollow] = useState(true);
  const box = useRef<HTMLDivElement>(null);

  useLoad(() => t.request<LogLine[]>("logs.tail", { after: 0, max: 1000 }).then(setLines).catch(() => {}), [t]);
  useEvent<LogLine>("log", (l) => setLines((x) => (x.length > 3000 ? [...x.slice(-2500), l] : [...x, l])));

  const rank = { debug: 0, info: 1, warn: 2, error: 3 };
  const shown = useMemo(() => {
    const f = q.toLowerCase();
    const min = level === "all" ? 0 : rank[level];
    return lines.filter((l) => rank[l.level] >= min && (!f || l.text.toLowerCase().includes(f) || l.tag.toLowerCase().includes(f)));
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [lines, level, q]);

  const v = useVirtualizer({ count: shown.length, getScrollElement: () => box.current, estimateSize: () => 20, overscan: 20 });
  useEffect(() => {
    if (follow && shown.length) v.scrollToIndex(shown.length - 1, { align: "end" });
  }, [shown.length, follow, v]);

  return (
    <div className="card">
      <div className="card-head wrap">
        <h2 className="grow">Live log</h2>
        <label className="search" style={{ width: 200 }}>
          <Icon name="search" size={13} />
          <span className="sr-only">Search the log</span>
          <input className="input sm" placeholder="Search" value={q} onChange={(e) => setQ(e.target.value)} />
        </label>
        <Seg label="Level" value={level} onChange={setLevel} options={[{ value: "all", label: "All", tip: "Every line, debug details included" }, { value: "info", label: "Info+", tip: "Hide debug lines" }, { value: "warn", label: "Warn+", tip: "Warnings and errors" }, { value: "error", label: "Errors", tip: "Errors only" }]} />
        <Tip content={follow ? "Stop scrolling to new lines" : "Scroll to new lines as they come in"}>
          <Tip content="Keep scrolling to the newest line"><label className="row" style={{ gap: 6, fontSize: 12.5, color: "var(--muted)" }}>Follow <Switch checked={follow} onChange={setFollow} label="Follow new lines" /></label></Tip>
        </Tip>
        <CopyButton text={shown.map((l) => `${l.time} ${l.level.toUpperCase()} [${l.tag}] ${l.text}`).join("\n")} label="Copy shown lines" />
      </div>
      <div ref={box} className="log" role="log" aria-label="Runtime log" tabIndex={0} onWheel={(e) => { if (e.deltaY < 0) setFollow(false); }}>
        <div style={{ height: v.getTotalSize(), position: "relative" }}>
          {v.getVirtualItems().map((it) => {
            const l = shown[it.index];
            return (
              <div key={l.seq} className="log-line" style={{ top: it.start }}>
                <span className="t">{l.time}</span>
                <span className={`lv-${l.level}`}>{l.level.toUpperCase()}</span>
                <span className="tag" title={l.tag}>[{l.tag}]</span>
                <span className="msg" title={l.text}>{l.text}</span>
              </div>
            );
          })}
        </div>
      </div>
    </div>
  );
}

export function Health({ onSave, unsaved }: { onSave: () => void; unsaved: boolean }) {
  const { t, settings, setSettings } = useStore();
  const toast = useToast();
  return (
    <div className="page">
      <div className="page-head wrap">
        <div className="grow">
          <h1>Signature Health &amp; Watches</h1>
          <p>What was found after this game update, what moved, and what needs you.</p>
        </div>
        <div className="row">
          <span className="muted" style={{ fontSize: 12.5 }}>When a target moves</span>
          <Seg
            label="Repair policy"
            value={settings?.repairPolicy ?? "auto"}
            onChange={(v) => setSettings({ repairPolicy: v }).catch((e) => toast("error", "Could not change the policy", errText(e)))}
            options={[
              { value: "auto", label: "Apply one strong match", tip: "Rebind on its own when exactly one strong match is found (two anchors agree, or one unique match that passes verify). Anything else waits for you." },
              { value: "ask", label: "Always ask", tip: "Never rebind on its own. Every moved target waits here for you to pick." },
            ]}
          />
        </div>
        <Tip content="Write a dated copy, mod_offsets(date).json, with everything found this session. Does not change mod_offsets.json.">
          <button className="btn" onClick={async () => {
            try {
              const r = await t.request<{ path: string; doc: unknown }>("targets.dump", { reason: "dashboard" });
              const name = r.path.split(/[\\/]/).pop() ?? "mod_offsets_dump.json";
              download(name, JSON.stringify(r.doc, null, 2));
              toast("success", "Dump written", name);
            } catch (e) { toast("error", "Dump failed", errText(e)); }
          }}><Icon name="download" size={14} /> Dump</button>
        </Tip>
        <Tip content={unsaved ? "Write repairs and pins to mod_offsets.json. The old file is kept as .bak." : "Nothing new to save. Save writes the current offsets anyway."}>
          <button className="btn" onClick={onSave}><Icon name="save" size={14} /> Save</button>
        </Tip>
      </div>
      <div className="health-grid">
        <div className="col" style={{ gap: 14, minWidth: 0 }}>
          <TargetsCard />
          <LogCard />
        </div>
        <div className="col" style={{ gap: 14, minWidth: 0 }}>
          <WatchesCard />
          <HooksCard />
        </div>
      </div>
    </div>
  );
}
