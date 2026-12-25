// Features: everything users saved from the Explorer. The same list shows in
// game through the Self-found API, so changes here show there and back.
import { useEffect, useRef, useState } from "react";
import type { FeatureDef, FeatureView } from "../protocol";
import { useEvent, useRequest, useStore } from "../lib/store";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";
import { Empty, HotkeyInput, IconBtn, Slider, Switch } from "../ui/controls";
import { ChoicesEditor, choiceRows, CustomTargetDialog, FeatureDialog, type ChoiceRow } from "./dialogs";
import { parseChoices } from "../lib/menu";
import type { Picked } from "../lib/refs";
import { showValue, stepValue, typedValue } from "../lib/num";
import { rangePatch, rangeText } from "../lib/range";
import { Tip } from "../ui/Tooltip";
import { useToast } from "../ui/Toast";

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));
const kindText: Record<string, string> = { toggle: "Toggle", freeze: "Freeze", set: "Set", scale: "Scale", clamp: "Clamp", patch: "Patch", call: "Call" };
const kindTip: Record<string, string> = {
  toggle: "On sets it, off sets it back",
  freeze: "Holds the value while on",
  set: "Writes the value once",
  scale: "Multiplies a stat such as speed or damage. Not for health or money",
  clamp: "Keeps the value between min and max",
  patch: "Swaps code bytes while on",
  call: "Calls a function once",
};

function describe(target: Record<string, unknown>): string {
  if (target.engine === "unity" || target.engine === "dotnet") return target.binding ? `binding ${target.binding}` : `${target.ns ? target.ns + "." : ""}${target.class}.${target.field ?? target.property ?? target.method}`;
  if (target.engine === "unreal") return `${target.class}.${target.property ?? target.function}`;
  if (target.engine === "godot") return target.offset !== undefined ? `${target.path} +${target.offset}` : `${String(target.script ?? target.node).split("/").pop()}.${target.property ?? target.method}`;
  const offs = Array.isArray(target.offsets) ? ` -> [${(target.offsets as string[]).join(", ")}]` : "";
  if (target.type === "module") return `${target.module}+${target.rva}${offs}`;
  if (target.type === "target") return `${target.name}${offs}`;
  return `${target.address}${offs}`;
}

const fmt = showValue;

function ValueSlider({ f, onCommit }: { f: FeatureView; onCommit: (v: number | bigint) => Promise<boolean> }) {
  // v only places the slider, so it may be rounded. The box shows the exact value.
  const current = f.value ?? 0;
  const [v, setV] = useState(Number(current));
  const [text, setText] = useState(fmt(current));
  const dragging = useRef(false);
  const typing = useRef(false);   // a reload must not replace half typed text
  useEffect(() => {
    if (dragging.current || typing.current) return;
    setV(Number(current));
    setText(fmt(current));
  }, [current]);
  const step = f.step || 1;
  const commit = (x: number | bigint) => {
    dragging.current = false;
    setV(Number(x));
    setText(fmt(x));
    // A refused value goes back to what the game has.
    if (x !== current) onCommit(x).then((ok) => { if (!ok) { setV(Number(current)); setText(fmt(current)); } });
  };
  const nudge = (dir: number) => {
    if (typeof current === "string") return commit(stepValue(current, dir * step));
    const x = Math.min(f.max, Math.max(f.min, Math.round((v + dir * step) / step) * step));
    setV(x);
    commit(Number(x.toFixed(6)));
  };
  return (
    <div className="vs">
      <div className="vs-head">
        <span className="vs-label">{f.kind === "scale" ? "Multiplier" : f.kind === "clamp" ? "Lowest value" : "Value"}</span>
        <div className="stepper">
          <IconBtn icon="minus" tip={`Lower by ${fmt(step)}`} onClick={() => nudge(-1)} disabled={!f.available || v <= f.min} />
          <input
            className="input sm mono vs-num"
            value={text}
            inputMode="decimal"
            aria-label={`${f.name} exact value`}
            onChange={(e) => { typing.current = true; setText(e.target.value); }}
            onKeyDown={(e) => e.key === "Enter" && (e.currentTarget as HTMLInputElement).blur()}
            onBlur={() => {
              typing.current = false;
              const x = typedValue(text, current);
              if (x === undefined) return setText(fmt(current));
              commit(x);
            }}
            disabled={!f.available}
          />
          <IconBtn icon="plus" tip={`Raise by ${fmt(step)}`} onClick={() => nudge(1)} disabled={!f.available || v >= f.max} />
        </div>
      </div>
      <Slider
        value={v}
        min={f.min}
        max={f.max}
        step={step}
        label={`${f.name} value`}
        valueText={fmt(v)}
        disabled={!f.available}
        onChange={(x) => { dragging.current = true; setV(x); setText(fmt(x)); }}
        onCommit={(x) => { if (dragging.current) commit(x); }}
      />
      <div className="vs-scale" aria-hidden="true"><span>{fmt(f.min)}</span><span>{fmt(f.max)}</span></div>
    </div>
  );
}

function EditDialog({ def, onClose }: { def: FeatureDef | null; onClose: () => void }) {
  const { t } = useStore();
  const toast = useToast();
  const [form, setForm] = useState<FeatureDef | null>(def);
  // Held as text while typing: converting on every key turns "0." into 0 and "-" into NaN.
  const [range, setRange] = useState({ min: "", max: "", step: "" });
  const [choices, setChoices] = useState<ChoiceRow[]>([]);
  useEffect(() => {
    setForm(def);
    setRange(rangeText(def));
    setChoices(choiceRows(def?.choices));
  }, [def]);
  if (!form) return null;
  const set = (patch: Partial<FeatureDef>) => setForm({ ...form, ...patch });
  const hasValue = ["freeze", "set", "scale", "clamp"].includes(form.kind);
  return (
    <Dialog
      open={!!def}
      onClose={onClose}
      title={<span className="row"><Icon name="edit" size={17} /> Edit feature</span>}
      footer={
        <>
          <button className="btn" onClick={onClose}>Cancel</button>
          <button className="btn primary" onClick={async () => {
            try {
              const { id, target, ...patch } = form;
              void target;
              if (hasValue) Object.assign(patch, rangePatch(def!, range));
              if (JSON.stringify(choices) !== JSON.stringify(choiceRows(def?.choices))) patch.choices = parseChoices(choices);
              // Only what changed: a large value arrives as text and must not be saved back that way.
              const changed = Object.fromEntries(Object.entries(patch).filter(([k, v]) => v !== def?.[k as keyof FeatureDef]));
              await t.request("features.update", { id, patch: changed });
              toast("success", `Updated "${form.name}"`);
              onClose();
            } catch (e) { toast("error", "Could not update", errText(e)); }
          }}><Icon name="save" size={14} /> Save</button>
        </>
      }
    >
      <div className="grid2">
        <label className="field"><span>Name shown in menus</span><input className="input" value={form.name} onChange={(e) => set({ name: e.target.value })} /><small>Only a label. It does not change what the feature controls.</small></label>
        <label className="field"><span>Group</span><input className="input" value={form.group ?? ""} onChange={(e) => set({ group: e.target.value })} /></label>
      </div>
      <label className="field"><span>Description (shown in menus)</span><input className="input" value={form.description ?? ""} onChange={(e) => set({ description: e.target.value })} /></label>
      {hasValue && (
        <div className="grid3">
          {(["min", "max", "step"] as const).map((k) => (
            <label key={k} className="field"><span>{k[0].toUpperCase() + k.slice(1)}</span><input className="input mono" inputMode="decimal" value={range[k]} onChange={(e) => setRange({ ...range, [k]: e.target.value })} /></label>
          ))}
        </div>
      )}
      {hasValue && <ChoicesEditor rows={choices} onChange={setChoices} />}
      {!!form.params?.length && (
        <fieldset className="col" style={{ gap: 6, minWidth: 0 }}>
          <legend>Let the player change this</legend>
          {form.params.map((p, i) => (
            <label key={i} className="row">
              <input type="checkbox" checked={p.ask} onChange={(e) => set({ params: form.params!.map((x, j) => (j === i ? { ...x, ask: e.target.checked } : x)) })} />
              <span className="mono">{p.name}</span>
            </label>
          ))}
        </fieldset>
      )}
      {form.kind === "patch" && <label className="field"><span>Bytes</span><input className="input mono" value={form.bytes ?? ""} onChange={(e) => set({ bytes: e.target.value })} /></label>}
      <div className="field"><span>Target</span><pre className="code">{JSON.stringify(form.target, null, 2)}</pre><small>To point it somewhere else, save a new feature from the Explorer.</small></div>
    </Dialog>
  );
}

export function Features({ goExplorer }: { goExplorer: () => void }) {
  const { t } = useStore();
  const toast = useToast();
  const { data, reload } = useRequest<{ features: FeatureView[]; defs: FeatureDef[]; revision: number; saveFailed?: boolean }>("features.list", {});
  const [edit, setEdit] = useState<FeatureDef | null>(null);
  const [confirm, setConfirm] = useState<FeatureView | null>(null);
  const [custom, setCustom] = useState(false);
  const [picked, setPicked] = useState<Picked | null>(null);
  useEvent("features", () => reload());

  const run = async (op: string, args: Record<string, unknown>, fail: string) => {
    try { await t.request(op, args); reload(); return true; } catch (e) { toast("error", fail, errText(e)); return false; }
  };

  if (!data) return <div className="page"><div className="feat-list">{Array.from({ length: 4 }, (_, i) => <div key={i} className="card skeleton" style={{ height: 150 }} />)}</div></div>;

  const groups = new Map<string, FeatureView[]>();
  for (const f of data.features) {
    const g = f.group || "Other";
    groups.set(g, [...(groups.get(g) ?? []), f]);
  }
  const defOf = (id: string) => data.defs.find((d) => d.id === id) ?? null;
  const onCount = data.features.filter((f) => f.enabled).length;

  return (
    <div className="page">
      <div className="page-head">
        <div className="grow">
          <h1>Features</h1>
          <p>Saved into mod_features.json from the Explorer, Discover, Find a value or Add custom. Your menus show these in their Self-found tab.</p>
        </div>
        <span className="badge">{onCount} on / {data.features.length}</span>
        <Tip content="Type a class and member, or a memory address, and turn it into a feature"><button className="btn" onClick={() => setCustom(true)}><Icon name="edit" size={14} /> Add custom</button></Tip>
        <Tip content="Find a value in the Explorer, then press Feature on its row"><button className="btn primary" onClick={goExplorer}><Icon name="plus" size={14} /> New from Explorer</button></Tip>
      </div>
      {data.saveFailed && <div className="banner error"><Icon name="alert" size={14} />Your latest feature changes work in the game but are not saved. Check that the game folder can be written to and the disk is not full. Seer tries again after your next change and when the game closes.</div>}
      {data.features.length === 0 ? (
        <div className="card">
          <Empty icon="features" title="No features yet" action={<button className="btn primary" onClick={goExplorer}><Icon name="explorer" size={14} /> Open the Explorer</button>}>
            Find a value in the Explorer and press Feature on its row, or use Add custom if you already know the class and member or the address. It shows up here and in game.
          </Empty>
        </div>
      ) : (
        [...groups].map(([g, list]) => (
          <section key={g} style={{ marginBottom: 18 }}>
            <div className="section-title" style={{ margin: "0 2px 8px" }}>{g}</div>
            <div className="feat-list">
              {list.map((f) => {
                const def = defOf(f.id);
                return (
                  <article key={f.id} className={`card feat ${f.enabled ? "on" : ""} ${f.available ? "" : "off-grid"}`}>
                    <div className="row" style={{ alignItems: "flex-start" }}>
                      <div className="grow" style={{ minWidth: 0 }}>
                        <div className="row" style={{ gap: 8 }}>
                          <span className="feat-name">{f.name}</span>
                          <Tip content={kindTip[f.kind] ?? f.kind}><span className="badge" tabIndex={0}>{kindText[f.kind] ?? f.kind}</span></Tip>
                        </div>
                        {f.description && <div className="muted" style={{ fontSize: 12.5, marginTop: 2 }}>{f.description}</div>}
                        {def && <div className="feat-target" style={{ marginTop: 4 }}>{describe(def.target)}</div>}
                      </div>
                      {f.isAction ? (
                        <Tip content={f.available ? "Run it once" : f.reason}>
                          <button className="btn sm primary" disabled={!f.available} onClick={() => run("features.trigger", { id: f.id }, `Could not run ${f.name}`)}><Icon name="play" size={11} /> Run</button>
                        </Tip>
                      ) : (
                        <Tip content={f.available ? (f.enabled ? "Turn off" : "Turn on") : f.enabled ? `${f.reason}. You can still turn it off.` : f.reason}>
                          <span><Switch checked={f.enabled} disabled={!f.available && !f.enabled} label={`${f.name} on`} onChange={(on) => run("features.toggle", { id: f.id, on }, `Could not switch ${f.name}`)} /></span>
                        </Tip>
                      )}
                    </div>
                    {!f.available && (
                      <div className="banner error" style={{ margin: 0, padding: "7px 10px", fontSize: 12.5 }}><Icon name="alert" size={14} />{f.reason || "Its target could not be found."}</div>
                    )}
                    {f.hasValue && <ValueSlider f={f} onCommit={(v) => run("features.value", { id: f.id, value: v }, "Could not set the value")} />}
                    <div className="row" style={{ gap: 6 }}>
                      <HotkeyInput value={f.hotkey} onChange={(k) => run("features.hotkey", { id: f.id, hotkey: k }, "Could not set the hotkey")} />
                      <span className="grow" />
                      <IconBtn icon="edit" tip="Edit name, group, range" onClick={() => setEdit(def)} />
                      <IconBtn icon="trash" tip="Delete this feature" danger onClick={() => setConfirm(f)} />
                    </div>
                  </article>
                );
              })}
            </div>
          </section>
        ))
      )}
      <EditDialog def={edit} onClose={() => setEdit(null)} />
      <CustomTargetDialog open={custom} onClose={() => setCustom(false)} onPick={(p) => { setCustom(false); setPicked(p); }} />
      <FeatureDialog picked={picked} onClose={() => setPicked(null)} onSaved={reload} />
      <Dialog
        open={!!confirm}
        onClose={() => setConfirm(null)}
        title="Delete feature?"
        footer={
          <>
            <button className="btn" onClick={() => setConfirm(null)}>Keep it</button>
            <button className="btn danger" onClick={async () => { if (confirm) await run("features.remove", { id: confirm.id }, "Could not delete"); setConfirm(null); }}><Icon name="trash" size={14} /> Delete</button>
          </>
        }
      >
        <p style={{ margin: 0 }}>"{confirm?.name}" is turned off and removed from mod_features.json. Menus drop it on their next frame.</p>
      </Dialog>
    </div>
  );
}
