// Shows one object: its sections, members and methods. Values refresh live,
// editable values save on Enter, links open the linked object.
import { useEffect, useRef, useState } from "react";
import type { EngineId, Inspection, Json, Member } from "../../protocol";
import { usePoll, useStore } from "../../lib/store";
import { pickMember, type Picked } from "../../lib/refs";
import { parseFor } from "../../lib/num";
import { Icon } from "../../ui/Icon";
import { Empty, IconBtn, Switch } from "../../ui/controls";
import { Tip } from "../../ui/Tooltip";
import { useToast } from "../../ui/Toast";
import { CallDialog, inspectorParams, show } from "../CallDialog";
import type { UsedTarget } from "../../lib/usedby";

function ValueCell({ m, onSave }: { m: Member; onSave: (v: Json) => Promise<void> }) {
  const [text, setText] = useState(show(m.value));
  const [focused, setFocused] = useState(false);
  const [flash, setFlash] = useState(false);
  const prev = useRef(m.value);
  // Only what the user typed is sent: the box holds its old copy while focused.
  const typed = useRef(false);
  const toast = useToast();
  useEffect(() => {
    if (!focused) setText(show(m.value));
    if (JSON.stringify(prev.current) !== JSON.stringify(m.value)) {
      prev.current = m.value;
      setFlash(true);
      const id = setTimeout(() => setFlash(false), 600);
      return () => clearTimeout(id);
    }
  }, [m.value, focused]);

  if (typeof m.value === "boolean" && m.editable)
    return <Switch checked={m.value} label={m.name} onChange={(v) => onSave(v)} />;
  if (!m.editable) return <span className={`ellipsis ${flash ? "flash" : ""}`} style={{ padding: "0 6px", display: "block", color: "var(--text-2)" }} title={show(m.value)}>{show(m.value)}</span>;
  return (
    <input
      className={`val-edit ${flash ? "flash" : ""}`}
      value={text}
      aria-label={`${m.name} value`}
      onFocus={() => setFocused(true)}
      onBlur={() => { typed.current = false; setFocused(false); setText(show(m.value)); }}
      onChange={(e) => { typed.current = true; setText(e.target.value); }}
      onKeyDown={async (e) => {
        if (e.key === "Escape") { setText(show(m.value)); (e.target as HTMLInputElement).blur(); }
        if (e.key !== "Enter") return;
        // The box can hold a rounded or older copy. Writing it back unedited would change the value.
        if (typed.current && text !== show(m.value)) {
          try { await onSave(parseFor(m.type, text)); }
          catch (err) { toast("error", "Could not change it", err instanceof Error ? err.message : String(err)); }
        }
        (e.target as HTMLInputElement).blur();
      }}
    />
  );
}

export function Inspector({
  engine, id, onFindValue, onOpen, onFeature, onPin, onWatch, onUsedBy, onCode, onWatchCalls, history, onBack, highlight,
}: {
  engine: EngineId; id: string; onFindValue?: (limit: { engine: EngineId; id: string; name: string }) => void; onOpen: (id: string, name: string) => void; onFeature: (p: Picked) => void; onPin: (p: Picked) => void;
  onWatch: (p: Picked) => void; onUsedBy: (u: UsedTarget) => void; onCode: (u: UsedTarget) => void; onWatchCalls: (u: UsedTarget) => void; history: { id: string; name: string }[]; onBack: (i: number) => void; highlight?: string;
}) {
  const { t } = useStore();
  const toast = useToast();
  const [data, setData] = useState<Inspection | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [live, setLive] = useState(true);
  const [closed, setClosed] = useState<Set<string>>(new Set());
  const [call, setCall] = useState<Member | null>(null);

  useEffect(() => { setData(null); setError(null); }, [engine, id]);
  // Opened from Search or Discover: scroll to the member once it has loaded.
  const scrolled = useRef("");
  useEffect(() => {
    if (!data || !highlight || scrolled.current === id + highlight) return;
    const row = document.querySelector<HTMLElement>(`tr[data-member="${CSS.escape(highlight)}"]`);
    if (!row) return;
    scrolled.current = id + highlight;
    row.scrollIntoView({ block: "center" });
  }, [data, highlight, id]);
  usePoll(async (alive) => {
    try {
      const r = await t.request<Inspection>("explorer.inspect", { engine, id });
      if (alive()) { setData(r); setError(null); }
    } catch (e) {
      if (alive()) setError(e instanceof Error ? e.message : String(e));
    }
  }, 1000, [t, engine, id], live);

  async function save(m: Member, value: Json) {
    try {
      await t.request("explorer.set", { engine, id, member: m.key || m.name, value });
      toast("success", `${m.name} = ${show(value)}`);
    } catch (e) {
      toast("error", `Could not set ${m.name}`, e instanceof Error ? e.message : String(e));
    }
  }

  async function invoke(m: Member, args: Json[]) {
    try {
      const signature = Array.isArray(m.params) ? m.params : undefined;
      const r = await t.request<{ result: Json }>("explorer.invoke", { engine, id, member: m.name, args, signature });
      toast("success", `${m.name} returned`, show(r?.result ?? null));
      setCall(null);
    } catch (e) {
      toast("error", `${m.name} failed`, e instanceof Error ? e.message : String(e));
    }
  }

  if (error) return <Empty icon="alert" title="Could not read this object">{error}</Empty>;
  if (!data) return <div className="col" style={{ padding: 16, gap: 10 }}>{Array.from({ length: 8 }, (_, i) => <div key={i} className="skeleton" style={{ height: 20 }} />)}</div>;

  const paramCount = (m: Member) => (Array.isArray(m.params) ? m.params.length : Number(m.params ?? 0));

  // Used by asks about the class, not this object: a class page has the id, an object names its type.
  const cls = data.type === "class" ? data.title : data.type;
  const asks = engine !== "native" && !["GameObject", "Assembly", "Scene"].includes(cls);
  const about = (member?: Member): UsedTarget => ({
    engine, on: data.type === "class" ? { id } : { type: { full: data.type } },
    name: member ? `${cls.split(".").pop()}.${member.name}` : cls, member: member?.name, isFunction: member?.kind === "method",
  });
  const usedBy = (member?: Member) => onUsedBy(about(member));

  return (
    <>
      <div className="insp-head">
        <div className="grow" style={{ minWidth: 0 }}>
          {history.length > 1 && (
            <nav aria-label="Breadcrumb" className="row wrap" style={{ gap: 2, fontSize: 12, marginBottom: 4 }}>
              {history.map((h, i) => (
                <span key={i} className="row" style={{ gap: 2 }}>
                  {i > 0 && <Icon name="chevron" size={11} className="faint" />}
                  {i < history.length - 1 ? <button className="val-link" style={{ fontFamily: "inherit", fontSize: 12, padding: "0 2px" }} onClick={() => onBack(i)}>{h.name}</button> : <span className="muted">{h.name}</span>}
                </span>
              ))}
            </nav>
          )}
          <div className="insp-title">{data.title}</div>
          <div className="row wrap" style={{ gap: 6, marginTop: 4 }}>
            <span className="badge">{data.type}</span>
            {data.address && <span className="badge mono">{data.address}</span>}
          </div>
        </div>
        {onFindValue && data.type === "class" && (engine === "unity" || engine === "dotnet" || engine === "unreal") && (
          <Tip content="Search only the objects of this class for a number">
            <button className="btn sm" onClick={() => onFindValue({ engine, id, name: data.title })}>Find a value in these objects</button>
          </Tip>
        )}
        {asks && (
          <Tip content="See what uses this class">
            <button className="btn sm" onClick={() => usedBy()}>Used by</button>
          </Tip>
        )}
        <Tip content={live ? "Values refresh every second. Turn off to freeze the view." : "Turn on to refresh values every second."}>
          <label className="row" style={{ gap: 6, fontSize: 12.5, color: "var(--muted)" }}>
            <span className={`badge ${live ? "ok live" : ""}`}><span className="dot" />Live</span>
            <Switch checked={live} onChange={setLive} label="Live refresh" />
          </label>
        </Tip>
      </div>
      {data.sections.map((s) => {
        const isClosed = closed.has(s.name);
        return (
          <section key={s.name}>
            <button className="sec-toggle" aria-expanded={!isClosed} onClick={() => setClosed((c) => { const n = new Set(c); if (n.has(s.name)) n.delete(s.name); else n.add(s.name); return n; })}>
              <Icon name="chevron" size={12} className={isClosed ? "" : "rot90"} />
              <span className="section-title">{s.name}</span>
              <span className="faint" style={{ fontSize: 11 }}>{s.members.length}</span>
            </button>
            {!isClosed && (s.members.length === 0 ? (
              <p className="faint" style={{ padding: "0 16px 8px", margin: 0, fontSize: 12.5 }}>Nothing in this section.</p>
            ) : (
              <table className="members">
                <tbody>
                  {s.members.map((m) => {
                    const picked = pickMember(engine, data, m);
                    return (
                      <tr key={m.kind + m.name + String(m.params ?? "")} data-member={m.name} className={highlight === m.name ? "hl" : undefined}>
                        <td className="m-name">
                          {m.kind === "method" ? <Icon name="play" size={11} className="faint" /> : m.kind === "link" ? <Icon name="link" size={11} className="faint" /> : null} {m.name}
                          {m.static && <span className="badge" style={{ marginLeft: 6, height: 17, fontSize: 10 }}>static</span>}
                        </td>
                        <td className="m-type">{m.offset ? <span className="faint">+{m.offset.replace(/^0x/i, "")} </span> : null}{m.type}{m.kind === "method" && Array.isArray(m.params) ? `(${m.params.join(", ")})` : ""}</td>
                        <td className="m-val">
                          {m.kind === "link" && m.link ? (
                            <button className="val-link" onClick={() => onOpen(m.link!, String(m.value ?? m.name))}>{show(m.value)}</button>
                          ) : m.kind === "method" ? (
                            m.editable ? (
                              <button className="btn sm" onClick={() => (paramCount(m) ? setCall(m) : invoke(m, []))}>
                                <Icon name="play" size={11} /> Call
                              </button>
                            ) : <span className="faint" style={{ padding: "0 6px" }}>not callable here</span>
                          ) : (
                            <ValueCell m={m} onSave={(v) => save(m, v)} />
                          )}
                        </td>
                        <td className="m-act">
                          {asks && m.type !== "value" && (
                            <Tip content="See what changes, reads or calls this">
                              <button className="btn ghost sm" aria-label={`Used by: ${m.name}`} onClick={() => usedBy(m)}>Used by</button>
                            </Tip>
                          )}
                          {asks && m.kind === "method" && (
                            <Tip content="See what this function does">
                              <button className="btn ghost sm" aria-label={`Code: ${m.name}`} onClick={() => onCode(about(m))}>Code</button>
                            </Tip>
                          )}
                          {asks && m.kind === "method" && (
                            <Tip content="Count how often this runs while you play">
                              <button className="btn ghost sm" aria-label={`Watch calls: ${m.name}`} onClick={() => onWatchCalls(about(m))}>Watch calls</button>
                            </Tip>
                          )}
                          {picked && !picked.isMethod && <IconBtn icon="eye" tip="Watch this value on Offsets & Log" onClick={() => onWatch(picked)} />}
                          {picked?.pin && <IconBtn icon="pin" tip="Pin to mod_offsets.json so it heals after updates" onClick={() => onPin(picked)} />}
                          {picked && m.editable && (
                            <Tip content={picked.isMethod ? "Make a feature that calls this. You can test it first." : "Make a feature that freezes, sets, scales or clamps this. You can test it first."}>
                              <button className="btn sm feat-add" onClick={() => onFeature(m.kind === "method" ? Object.assign({}, picked, { params: inspectorParams(m.params ?? 0) }) : picked)}><Icon name="plus" size={12} /> Feature</button>
                            </Tip>
                          )}
                        </td>
                      </tr>
                    );
                  })}
                </tbody>
              </table>
            ))}
          </section>
        );
      })}
      {call && (
        <CallDialog key={call.name} name={call.name} params={inspectorParams(call.params ?? 0)} onCall={(args) => invoke(call, args)} onClose={() => setCall(null)} />
      )}
    </>
  );
}
