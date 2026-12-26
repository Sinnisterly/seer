// Call tracing: watch how often one function runs, or find the function behind something
// you do in the game by comparing "doing nothing" with "doing it".
import { useEffect, useRef, useState } from "react";
import type { EngineId, TraceRow, TraceStatus, UsedRow } from "../protocol";
import type { Picked } from "../lib/refs";
import { useStore } from "../lib/store";
import { pickFunction, type ClassRef, type UsedTarget } from "../lib/usedby";
import { argsText, sortTrace, traceRef } from "../lib/trace";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";
import { Empty, Seg } from "../ui/controls";
import { useToast } from "../ui/Toast";
import { inspectorParams } from "./CallDialog";
import { CodeDialog, type CodeTarget } from "./CodeDialog";
import { FeatureDialog } from "./dialogs";
import { ClassPicker } from "./PieceDialog";
import { UsedByDialog } from "./UsedByDialog";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));

// Starts a trace when asked, follows it until it stops, and stops it on the way out.
function useTrace() {
  const { t } = useStore();
  const [status, setStatus] = useState<TraceStatus | null>(null);
  const [error, setError] = useState("");
  const [run, setRun] = useState(0);
  // Set from the moment a trace is asked for until it is seen to be over.
  const live = useRef(false);
  useEffect(() => () => { if (live.current) t.request("trace.stop").catch(() => {}); }, [t]);
  useEffect(() => {
    if (!run) return;
    let alive = true;
    let timer: ReturnType<typeof setTimeout> | undefined;
    const ask = async () => {
      try {
        const s = await t.request<TraceStatus>("trace.status");
        if (!alive) return;
        setStatus(s);
        live.current = s.running;
        if (s.running) timer = setTimeout(ask, 1000);
      } catch (e) {
        if (alive) setError(errText(e));
      }
    };
    ask();
    return () => { alive = false; clearTimeout(timer); };
  }, [t, run]);
  return {
    status, error,
    clear: () => { setRun(0); setStatus(null); setError(""); },
    start: async (args: object) => {
      setStatus(null);
      setError("");
      try {
        live.current = true;
        await t.request("trace.start", args as never);
        setRun((n) => n + 1);
        return true;
      } catch (e) {
        live.current = false;
        setError(errText(e));
        return false;
      }
    },
    send: async (op: "trace.phase" | "trace.stop", args?: object) => {
      try {
        await t.request(op, args as never);
        // Ask at once, so the last counts show without waiting a second.
        setRun((n) => n + 1);
      } catch (e) {
        setError(errText(e));
      }
    },
  };
}

function Refused({ list }: { list: TraceStatus["refused"] }) {
  if (!list?.length) return null;
  return (
    <details className="more-options">
      <summary>{list.length} {list.length === 1 ? "function" : "functions"} could not be watched</summary>
      <ul className="export-list">{list.map((r, i) => <li key={i}><span className="mono">{r.title}</span>: {r.why}</li>)}</ul>
    </details>
  );
}

function Numbers({ r }: { r: TraceRow }) {
  return (
    <small>
      Called {r.count.toLocaleString("en-US")} {r.count === 1 ? "time" : "times"}{r.count ? `, ${Math.round(r.per_second * 10) / 10} a second` : ""}
      {r.args != null && <>. Last values: <span className="mono">{argsText(r.args)}</span></>}
      {r.result != null && <>. Returned <span className="mono">{argsText(r.result)}</span></>}
      {r.caller && <>. Called by <span className="mono">{r.caller}</span></>}
      {r.note && <>. {r.note}</>}
    </small>
  );
}

export function WatchDialog({ target, onClose }: { target: CodeTarget | null; onClose: () => void }) {
  const trace = useTrace();
  const { status, error } = trace;
  const begin = () => trace.start({ engine: target!.engine, mode: "watch", functions: [{ ...target!.on, member: target!.member }] });
  useEffect(() => { if (target) begin(); else trace.clear(); }, [target]);
  const close = () => {
    if (status?.running !== false && !error) trace.send("trace.stop");
    onClose();
  };
  return (
    <Dialog open={!!target} onClose={close} wide title={<span className="row"><Icon name="eye" size={18} /> Watch calls: {target?.name}</span>}
      footer={status?.running
        ? <button className="btn primary" onClick={() => trace.send("trace.stop")}>Stop</button>
        : <><button className="btn" onClick={close}>Close</button>{status && <button className="btn primary" onClick={begin}>Watch again</button>}</>}>
      {error ? <div role="alert"><Empty icon="alert" title="Could not watch this function">{error}</Empty></div> : !status ? <p className="faint" role="status">Starting...</p> : (
        <>
          <p className="faint">
            {status.running ? <>Play the game. Seer counts every call. <span role="timer">Stops by itself in {Math.ceil(status.seconds_left)} seconds.</span></> : "Stopped. These are the last numbers."}
          </p>
          <ul className="trace-rows" aria-label="Calls">
            {status.rows.map((r, i) => <li key={i}><span className="grow"><strong>{r.title}</strong><Numbers r={r} /></span></li>)}
          </ul>
          <Refused list={status.refused} />
        </>
      )}
    </Dialog>
  );
}

export function FindByDoing({ engine }: { engine: EngineId }) {
  const { t } = useStore();
  const toast = useToast();
  const trace = useTrace();
  const { status, error } = trace;
  const [by, setBy] = useState<"class" | "search">("class");
  const [cls, setCls] = useState<{ name: string; ref: ClassRef } | null>(null);
  const [word, setWord] = useState("");
  const [step, setStep] = useState<0 | 1 | 2>(0);
  const [code, setCode] = useState<CodeTarget | null>(null);
  const [watch, setWatch] = useState<CodeTarget | null>(null);
  const [usedBy, setUsedBy] = useState<UsedTarget | null>(null);
  const [feature, setFeature] = useState<Picked | null>(null);
  useEffect(() => { setCls(null); setStep(0); trace.clear(); }, [engine]);

  const running = !!status?.running;
  const ready = by === "class" ? !!cls : !!word.trim();
  const start = async () => {
    const what = by === "class" ? { class: cls!.ref } : { search: word.trim() };
    if (await trace.start({ engine, mode: "find", limit: 200, ...what })) setStep(1);
  };
  const next = async () => { await trace.send("trace.phase", { phase: 2 }); setStep(2); };
  const makeFeature = async (on: ClassRef, member: string) => {
    try {
      const { picked, params } = await pickFunction(t, engine, on, member);
      setFeature(Object.assign({}, picked, { params: inspectorParams(params ?? 0) }));
    } catch (e) {
      toast("error", "Cannot make a feature from this", errText(e));
    }
  };

  const rows = (list: TraceRow[], label: string) => (
    <ul className="trace-rows" aria-label={label}>
      {list.map((r, i) => {
        const on = traceRef(r);
        const about = on && r.member ? { engine, name: r.title, on, member: r.member, isFunction: true } : null;
        return (
          <li key={i}>
            <span className="grow"><strong>{r.title}</strong><Numbers r={r} /></span>
            {about && (
              <>
                <button className="btn ghost sm" aria-label={`Code: ${r.title}`} onClick={() => setCode(about)}>Code</button>
                <button className="btn ghost sm" aria-label={`Used by: ${r.title}`} onClick={() => setUsedBy(about)}>Used by</button>
                <button className="btn sm" aria-label={`Make a feature from ${r.title}`} onClick={() => makeFeature(about.on, about.member)}><Icon name="plus" size={12} /> Feature</button>
              </>
            )}
          </li>
        );
      })}
    </ul>
  );
  const sorted = status ? sortTrace(status.rows) : null;

  return (
    <section className="card">
      <div className="card-body col" style={{ gap: 12 }}>
        {!running && (
          <>
            <p className="faint" style={{ margin: 0 }}>Do you want to find what runs when you jump, shoot or buy something? Choose where to listen, then follow two short steps.</p>
            <Seg label="Where to listen" value={by} onChange={setBy} options={[{ value: "class", label: "One kind of object" }, { value: "search", label: "Names with a word" }]} />
            {by === "class" ? (
              <>
                <ClassPicker engine={engine} label="Class" onPick={(name, ref) => setCls({ name, ref: { type: { full: ref.ns ? `${ref.ns}.${name}` : name } } })} />
                {cls && <p style={{ margin: 0 }}>Listening to <strong>{cls.name}</strong>.</p>}
              </>
            ) : (
              <label className="field"><span>Word in the function's name</span><input className="input" value={word} maxLength={64} placeholder="jump" onChange={(e) => setWord(e.target.value)} /></label>
            )}
            <div><button className="btn primary" disabled={!ready} onClick={start}><Icon name="play" size={14} /> Start listening</button></div>
          </>
        )}
        {running && (
          <div className="col" style={{ gap: 8 }}>
            <h3 style={{ margin: 0 }} role="status">{step === 2 ? "Step 2 of 2: now do it" : "Step 1 of 2: do nothing"}</h3>
            <p style={{ margin: 0 }}>{step === 2 ? "Do the thing in the game a few times, then press Stop." : "Stand still in the game for a few seconds, so Seer learns what runs all the time."}</p>
            <p className="faint" role="timer" style={{ margin: 0 }}>Stops by itself in {Math.ceil(status!.seconds_left)} seconds.</p>
            <div className="row">
              {step !== 2 && <button className="btn primary" onClick={next}>Next: I will do it now</button>}
              <button className={step === 2 ? "btn primary" : "btn"} onClick={() => trace.send("trace.stop")}>Stop</button>
            </div>
          </div>
        )}
        {error && <p className="banner-inline risk" role="alert">{error}</p>}
        {!running && sorted && (
          <>
            <h3 style={{ margin: 0 }}>Ran only while you did it ({sorted.only.length})</h3>
            {sorted.only.length ? rows(sorted.only, "Ran only while you did it") : <p className="faint">Nothing ran only the second time. Try again, or listen somewhere else.</p>}
            {sorted.other.length > 0 && (
              <details className="more-options">
                <summary>Also ran while you did nothing ({sorted.other.length})</summary>
                {rows(sorted.other, "Also ran while you did nothing")}
              </details>
            )}
          </>
        )}
        <Refused list={status?.refused ?? []} />
      </div>
      <CodeDialog target={code} onClose={() => setCode(null)} />
      <WatchDialog target={watch} onClose={() => setWatch(null)} />
      <UsedByDialog target={usedBy} onClose={() => setUsedBy(null)}
        onOpen={(eng, r: UsedRow) => { const on = traceRef(r); if (on) { setUsedBy(null); setCode({ engine: eng, name: r.title, on, member: r.member }); } }}
        onFeature={(_eng, r) => makeFeature(traceRef(r)!, r.member!)}
        onWatch={(eng, r) => setWatch({ engine: eng, name: r.title, on: traceRef(r)!, member: r.member })} />
      <FeatureDialog picked={feature} onClose={() => setFeature(null)} />
    </section>
  );
}
