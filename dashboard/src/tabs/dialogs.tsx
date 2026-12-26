import { useEffect, useState } from "react";
import type { Choice, DiscoverParam, FeatureDef, FeatureKind, FeatureParam, Json } from "../protocol";
import { useStore } from "../lib/store";
import { refFromExpr, type Picked } from "../lib/refs";
import { parseNumber, parseValue, wireNumber } from "../lib/num";
import { parseChoices } from "../lib/menu";
import { Dialog } from "../ui/Dialog";
import { HotkeyInput, IconBtn } from "../ui/controls";
import { Icon } from "../ui/Icon";
import { useToast } from "../ui/Toast";
import { ParamFields, parseArgs, show } from "./CallDialog";

const kinds: { value: FeatureKind; label: string; help: string; method?: boolean }[] = [
  { value: "toggle", label: "On / off", help: "A switch. On writes the on value, off writes the off value. Good for god mode and other true or false settings." },
  { value: "freeze", label: "Freeze", help: "Keeps the value at what you set, every 50 ms, while the feature is on." },
  { value: "set", label: "Set once", help: "Writes the value one time when you press its button or hotkey." },
  { value: "scale", label: "Scale", help: "Multiplies a stat such as speed or damage. Not for health or money, which go up and down." },
  { value: "clamp", label: "Clamp", help: "Keeps the value between a minimum and a maximum." },
  { value: "patch", label: "Byte patch", help: "Replaces bytes in game code (for example NOP or RET) and puts them back when off." },
  { value: "call", label: "Call", help: "Calls the method or function once, from its button or hotkey.", method: true },
];
const types = ["float", "double", "int32", "uint32", "int64", "int16", "int8", "uint8", "bool"];

// "m_godMode" -> "God mode", "SetInvincible" -> "Set invincible". Only a starting point the user can change.
export function niceName(raw: string) {
  const words = raw.replace(/^(m_|_)/, "").replace(/^get_|^set_/, "").replace(/[_]+/g, " ").replace(/([a-z0-9])([A-Z])/g, "$1 $2").trim().toLowerCase();
  return words ? words[0].toUpperCase() + words.slice(1) : raw;
}

export type ChoiceRow = { name: string; value: string };
export const choiceRows = (choices?: { name: string; value: unknown }[]): ChoiceRow[] => (choices && choices.length > 64 ? [] : choices ?? []).map((c) => ({ name: c.name, value: String(c.value) }));

// The names a dropdown in a menu offers, each with the number the game gets.
export function ChoicesEditor({ rows, onChange }: { rows: ChoiceRow[]; onChange: (rows: ChoiceRow[]) => void }) {
  const set = (i: number, patch: Partial<ChoiceRow>) => onChange(rows.map((r, j) => (j === i ? { ...r, ...patch } : r)));
  return (
    <fieldset className="col" style={{ gap: 6, minWidth: 0 }}>
      <legend>Dropdown choices (optional)</legend>
      <small className="muted">Only needed if a menu shows this value as a dropdown list. Give each choice a name and the number the game uses for it.</small>
      {rows.map((r, i) => (
        <div key={i} className="row">
          <input className="input sm grow" size={8} aria-label={`Choice ${i + 1} name`} placeholder="Name, like Hard" maxLength={64} value={r.name} onChange={(e) => set(i, { name: e.target.value })} />
          <input className="input sm mono" style={{ width: 110, flex: "none" }} aria-label={`Choice ${i + 1} number`} placeholder="Number" inputMode="decimal" value={r.value} onChange={(e) => set(i, { value: e.target.value })} />
          <IconBtn icon="x" danger tip={`Remove choice ${i + 1}`} onClick={() => onChange(rows.filter((_, j) => j !== i))} />
        </div>
      ))}
      <button type="button" className="btn sm" style={{ alignSelf: "flex-start" }} disabled={rows.length >= 64} onClick={() => onChange([...rows, { name: "", value: "" }])}><Icon name="plus" size={12} /> Add a choice</button>
    </fieldset>
  );
}

export function featureParams(params: DiscoverParam[], ask: boolean[]): FeatureParam[] {
  return params.map((p, i) => ({
    name: p.name, kind: p.kind, ask: !!ask[i],
    ...(p.choices ? { choices: p.choices.map((c): Choice => ({ name: c.name, value: wireNumber(c.value as number | string) })) } : {}),
  }));
}

const noExtras = { ask: false, repeat: "", offAfter: "", every: false, skipPlayer: true };

/** The "More options" of a feature. Only what was turned on is sent. */
export function featureExtras(x: typeof noExtras, canEvery: boolean): Partial<FeatureDef> {
  const seconds = (text: string, min: number, name: string) => {
    if (!text.trim()) return undefined;
    const n = Number(text);
    if (!(n >= min && n <= 3600)) throw new Error(`"${name}" needs a number of seconds from ${min} to 3600.`);
    return n;
  };
  const repeat = seconds(x.repeat, 0.1, "Repeat every"), off = seconds(x.offAfter, 1, "Turn off after");
  return {
    ...(x.ask ? { ask: true } : {}), ...(repeat ? { repeat } : {}), ...(off ? { off_after: off } : {}),
    ...(canEvery && x.every ? { every: true, skip_player: x.skipPlayer } : {}),
  };
}

export function FeatureDialog({ picked, onClose, onSaved }: { picked: (Picked & { params?: DiscoverParam[] }) | null; onClose: () => void; onSaved?: () => void }) {
  const { t } = useStore();
  const toast = useToast();
  const [name, setName] = useState("");
  const [group, setGroup] = useState("");
  const [kind, setKind] = useState<FeatureKind>("freeze");
  const [valueType, setValueType] = useState("float");
  const [value, setValue] = useState("0");
  const [min, setMin] = useState("0");
  const [max, setMax] = useState("100");
  const [bytes, setBytes] = useState("90 90 90 90 90");
  const [hotkey, setHotkey] = useState("");
  const [onValue, setOnValue] = useState("1");
  const [offValue, setOffValue] = useState("0");
  const [hold, setHold] = useState(false);
  const [busy, setBusy] = useState(false);
  const [argText, setArgText] = useState<string[]>([]);
  const [ask, setAsk] = useState<boolean[]>([]);
  const [choices, setChoices] = useState<ChoiceRow[]>([]);
  const [extra, setExtra] = useState(noExtras);
  const isMethod = !!picked?.isMethod;
  const native = picked?.engine === "native";

  useEffect(() => {
    if (!picked) return;
    setName(niceName(picked.label.split(/[./]/).filter(Boolean).pop() ?? picked.label));
    setGroup("");
    setKind(picked.isMethod ? (picked.boolArg ? "toggle" : "call") : picked.bytes ? "patch" : picked.valueType === "bool" ? "toggle" : "freeze");
    setOnValue("1");
    // 64-bit values too large for a double arrive as strings of digits.
    const digits = typeof picked.value === "number" || (typeof picked.value === "string" && /^-?\d+$/.test(picked.value));
    setOffValue(digits && picked.valueType !== "bool" ? String(picked.value) : "0");
    setHold(false);
    setValueType(picked.valueType);
    const v = picked.value;
    setValue(digits ? String(v) : typeof v === "boolean" ? (v ? "1" : "0") : "0");
    setMin("0");
    setMax(digits && Number(v) > 100 ? String(Math.ceil(Number(v) * 2)) : "100");
    setBytes(picked.bytes ?? "90 90 90 90 90");
    setHotkey("");
    setArgText([]);
    setAsk([]);
    setExtra(noExtras);
    setChoices(choiceRows(picked.choices));
  }, [picked]);

  const boolArg = !!picked?.boolArg;
  const allowed = kinds.filter((k) =>
    isMethod
      ? k.method || (k.value === "toggle" && boolArg) || (k.value === "patch" && native)
      // Named choices are not amounts, so there is nothing to multiply or keep in a range.
      : !k.method && (k.value !== "patch" || native) && !(picked?.choices && (k.value === "scale" || k.value === "clamp")));
  const isBool = valueType === "bool";
  const num = (x: string) => (isBool ? Number(x) !== 0 : parseValue(x));
  const hasValue = ["freeze", "set", "scale", "clamp"].includes(kind);

  // A "call" feature keeps the values typed here and sends them every time it runs.
  const params = kind === "call" ? picked?.params ?? [] : [];

  // Writes the value (or calls the method) once, so the user sees it work before saving.
  const canTest = isMethod ? (kind === "call" && (params.length > 0 || !Number(picked?.ref.params ?? 0))) || kind === "toggle" : ["toggle", "freeze", "set", "clamp"].includes(kind);
  async function test() {
    if (!picked) return;
    setBusy(true);
    try {
      if (isMethod) {
        const r = await t.request<{ result?: Json } | null>("ref.call", { ref: picked.ref, args: kind === "toggle" ? [true] : parseArgs(params, argText) });
        toast("success", kind === "toggle" ? "Called it with true" : "Called it once", r?.result == null ? "Check the game to see what it did." : `It returned ${show(r.result)}.`);
      } else {
        const v = kind === "toggle" ? num(onValue) : num(value);
        const ref = native ? { ...picked.ref, value_type: valueType } : picked.ref;
        const r = await t.request<{ value: Json }>("ref.write", { ref, value: v });
        toast("success", "Wrote it once", `The game now reads ${JSON.stringify(r.value)}. Save it if it did what you wanted.`);
      }
    } catch (e) {
      toast("error", "The test did not work", e instanceof Error ? e.message : String(e));
    } finally {
      setBusy(false);
    }
  }

  async function save() {
    if (!picked) return;
    const def: FeatureDef = { name: name.trim(), group: group.trim(), kind, value_type: valueType, hotkey, target: picked.ref };
    try {
      if (hasValue) Object.assign(def, { value: parseValue(value), min: parseNumber(min), max: parseNumber(max), step: valueType.includes("int") ? 1 : kind === "scale" ? 0.1 : 0.5 });
      if (kind === "clamp") Object.assign(def, { clamp_min: parseNumber(min), clamp_max: parseNumber(max) });
      if (params.length) Object.assign(def, { args: parseArgs(params, argText), params: featureParams(params, ask) });
      if (hasValue && choices.length) def.choices = parseChoices(choices);
      Object.assign(def, featureExtras(extra, !native));
      if (kind === "toggle" && !isMethod) Object.assign(def, { on_value: Number(num(onValue)), off_value: Number(num(offValue)), hold });
    } catch (e) {
      return toast("warn", "Check the values", e instanceof Error ? e.message : String(e));
    }
    if (kind === "patch") def.bytes = bytes.trim();
    if (!def.name) return toast("warn", "Give the feature a name");
    setBusy(true);
    try {
      await t.request("features.add", { feature: def as unknown as Json });
      toast("success", `Saved "${def.name}"`, "It is in mod_features.json and shows up in your menu's Self-found tab.");
      onSaved?.();
      onClose();
    } catch (e) {
      toast("error", "Could not save the feature", e instanceof Error ? e.message : String(e));
    } finally {
      setBusy(false);
    }
  }

  return (
    <Dialog
      open={!!picked}
      onClose={onClose}
      title={<span className="row"><Icon name="features" size={18} /> Save as feature</span>}
      footer={
        <>
          <button className="btn" onClick={onClose}>Cancel</button>
          {canTest && <button className="btn" disabled={busy} onClick={test} title="Write the value once in the game, without saving"><Icon name="play" size={14} /> Test once</button>}
          <button className="btn primary" disabled={busy} onClick={save}><Icon name="save" size={14} /> Save feature</button>
        </>
      }
    >
      <div className="badge accent mono" style={{ alignSelf: "flex-start", height: "auto", padding: "4px 9px", whiteSpace: "normal" }}>{picked?.label}</div>
      <div className="grid2">
        <label className="field"><span>Name shown in menus</span><input className="input" value={name} placeholder="God mode" onChange={(e) => setName(e.target.value)} autoFocus /><small>Only a label. Rename it freely: it does not change what the feature controls.</small></label>
        <label className="field"><span>Group (optional)</span><input className="input" value={group} placeholder="Player, Combat, ..." onChange={(e) => setGroup(e.target.value)} /><small>The heading it shows under in menus.</small></label>
      </div>
      <div className="field">
        <span>What it does</span>
        <div className="col" style={{ gap: 6 }}>
          {allowed.map((k) => (
            <label key={k.value} className="row card" style={{ padding: "8px 10px", cursor: "pointer", borderColor: kind === k.value ? "var(--accent-line)" : undefined, boxShadow: "none" }}>
              <input type="radio" name="kind" checked={kind === k.value} onChange={() => setKind(k.value)} />
              <span style={{ fontWeight: 600, minWidth: 82 }}>{k.label}</span>
              <span className="muted" style={{ fontSize: 12.5 }}>{k.help}</span>
            </label>
          ))}
        </div>
      </div>
      {params.length > 0 && (
        <fieldset className="col" style={{ gap: 8 }}>
          <legend>Values sent when it runs</legend>
          <ParamFields params={params} text={argText} onChange={setArgText} ask={ask} onAsk={setAsk} />
        </fieldset>
      )}
      {hasValue && (
        <div style={{ display: "grid", gridTemplateColumns: "110px repeat(3, minmax(0, 1fr))", gap: 10 }}>
          <label className="field"><span>Type</span>
            <select className="select" value={valueType} onChange={(e) => setValueType(e.target.value)} disabled={!native && picked?.engine !== "godot"}>
              {types.map((x) => <option key={x}>{x}</option>)}
            </select>
          </label>
          <label className="field"><span>{kind === "scale" ? "Multiplier" : kind === "clamp" ? "Test value" : "Value"}</span><input className="input mono" inputMode="decimal" value={value} onChange={(e) => setValue(e.target.value)} /></label>
          <label className="field"><span>Min</span><input className="input mono" value={min} onChange={(e) => setMin(e.target.value)} /></label>
          <label className="field"><span>Max</span><input className="input mono" value={max} onChange={(e) => setMax(e.target.value)} /></label>
        </div>
      )}
      {hasValue && <ChoicesEditor rows={choices} onChange={setChoices} />}
      {kind === "toggle" && isMethod && (
        <p className="muted" style={{ margin: 0, fontSize: 12.5 }}>On calls <span className="mono">{picked?.label}(true)</span>. Off calls it with <span className="mono">false</span>.</p>
      )}
      {kind === "toggle" && !isMethod && (
        <div style={{ display: "grid", gridTemplateColumns: "110px repeat(2, minmax(0, 1fr))", gap: 10, alignItems: "end" }}>
          <label className="field"><span>Type</span>
            <select className="select" value={valueType} onChange={(e) => setValueType(e.target.value)} disabled={!native && picked?.engine !== "godot"}>
              {types.map((x) => <option key={x}>{x}</option>)}
            </select>
          </label>
          {isBool ? (
            <>
              <label className="field"><span>When on</span><select className="select" value={onValue} onChange={(e) => setOnValue(e.target.value)}><option value="1">true</option><option value="0">false</option></select></label>
              <label className="field"><span>When off</span><select className="select" value={offValue} onChange={(e) => setOffValue(e.target.value)}><option value="1">true</option><option value="0">false</option></select></label>
            </>
          ) : (
            <>
              <label className="field"><span>Value when on</span><input className="input mono" inputMode="decimal" value={onValue} onChange={(e) => setOnValue(e.target.value)} /></label>
              <label className="field"><span>Value when off</span><input className="input mono" inputMode="decimal" value={offValue} onChange={(e) => setOffValue(e.target.value)} /></label>
            </>
          )}
        </div>
      )}
      {kind === "toggle" && !isMethod && (
        <label className="row" style={{ gap: 8, fontSize: 13 }}>
          <input type="checkbox" checked={hold} onChange={(e) => setHold(e.target.checked)} />
          <span>Keep it on <span className="muted">(writes the on value again every 50 ms, for games that reset it on respawn or level load)</span></span>
        </label>
      )}
      {kind === "patch" && (
        <label className="field"><span>Bytes</span><input className="input mono" value={bytes} onChange={(e) => setBytes(e.target.value)} /><small>Hex bytes written at the address. 90 is NOP, C3 is RET. The original bytes come back when the feature is off.</small></label>
      )}
      <div className="row">
        <span className="field grow"><span>Hotkey (optional)</span><small>Toggles the feature in game. Menus can change it too.</small></span>
        <HotkeyInput value={hotkey} onChange={setHotkey} size="md" />
      </div>
      <details className="more-options">
        <summary>More options</summary>
        <div className="col" style={{ gap: 10 }}>
          <label className="item-check"><input type="checkbox" checked={extra.ask} onChange={(e) => setExtra({ ...extra, ask: e.target.checked })} /> Ask first: players confirm before it runs</label>
          <label className="field"><span>Repeat every N seconds</span><input className="input" inputMode="decimal" placeholder="Off" value={extra.repeat} onChange={(e) => setExtra({ ...extra, repeat: e.target.value })} /></label>
          <label className="field"><span>Turn off after N seconds</span><input className="input" inputMode="decimal" placeholder="Never" value={extra.offAfter} onChange={(e) => setExtra({ ...extra, offAfter: e.target.value })} /></label>
          {!native && (
            <>
              <label className="item-check"><input type="checkbox" checked={extra.every} onChange={(e) => setExtra({ ...extra, every: e.target.checked })} /> Every one of these: use all of this kind in the game, not only one</label>
              {extra.every && <label className="item-check"><input type="checkbox" checked={extra.skipPlayer} onChange={(e) => setExtra({ ...extra, skipPlayer: e.target.checked })} /> Leave the player out</label>}
            </>
          )}
        </div>
      </details>
      <RiskNote />
    </Dialog>
  );
}

export function PinDialog({ picked, onClose }: { picked: Picked | null; onClose: () => void }) {
  const { t } = useStore();
  const toast = useToast();
  const [name, setName] = useState("");
  useEffect(() => setName(picked?.pin?.name ?? ""), [picked]);
  if (!picked?.pin) return null;
  const pin = picked.pin;
  return (
    <Dialog
      open
      onClose={onClose}
      title={<span className="row"><Icon name="pin" size={18} /> Pin to mod_offsets.json</span>}
      footer={
        <>
          <button className="btn" onClick={onClose}>Cancel</button>
          <button
            className="btn primary"
            onClick={async () => {
              try {
                await t.request("offsets.pin", { section: pin.section, name: name.trim(), entry: pin.entry });
                toast("success", `Pinned ${name}`, "Press Save at the top to write it to mod_offsets.json.");
                onClose();
              } catch (e) {
                toast("error", "Could not pin", e instanceof Error ? e.message : String(e));
              }
            }}
          >
            <Icon name="pin" size={14} /> Pin
          </button>
        </>
      }
    >
      <p className="muted" style={{ margin: 0 }}>Pinned entries are checked and healed after every game update like the built-in offsets. Code can read them by name.</p>
      <label className="field"><span>Name</span><input className="input mono" value={name} onChange={(e) => setName(e.target.value)} /></label>
      <div className="field"><span>Entry in "{pin.section}"</span><pre className="code" style={{ borderRadius: 8 }}>{JSON.stringify(pin.entry, null, 2)}</pre></div>
    </Dialog>
  );
}

export function RiskNote() {
  return (
    <div className="banner-inline risk" role="note">
      <Icon name="alert" size={15} />
      <span>Changing values the game does not expect can crash it or break a save. Try it on a spare save first, and keep a backup of your saves.</span>
    </div>
  );
}

const unityTypeName: Record<string, string> = { float: "Single", double: "Double", int32: "Int32", uint32: "UInt32", int64: "Int64", int16: "Int16", int8: "SByte", uint8: "Byte", bool: "Boolean" };

// "Add custom" on the Features page: build a target by hand, check it reads, then open the feature dialog.
export function CustomTargetDialog({ open, onClose, onPick }: { open: boolean; onClose: () => void; onPick: (p: Picked) => void }) {
  const { t, hello } = useStore();
  const toast = useToast();
  // C# games: Unity Mono or .NET. Both take a class and member name.
  const managed = (hello?.engines.find((e) => (e.id === "unity" || e.id === "dotnet") && e.ready)?.id ?? hello?.engines.find((e) => e.id === "unity" || e.id === "dotnet")?.id) as "unity" | "dotnet" | undefined;
  const hasUnity = !!managed;
  const [where, setWhere] = useState<"unity" | "native">(hasUnity ? "unity" : "native");
  const [cls, setCls] = useState("");
  const [member, setMember] = useState("");
  const [kind, setKind] = useState<"field" | "property" | "method">("field");
  const [expr, setExpr] = useState("");
  const [valueType, setValueType] = useState("float");
  const [read, setRead] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  useEffect(() => {
    if (!open) return;
    setWhere(hasUnity ? "unity" : "native");
    setRead(null);
  }, [open, hasUnity]);

  function build(): Picked | null {
    if (where === "native") {
      const ref = refFromExpr(expr);
      return ref ? { engine: "native", label: expr.trim(), ref, valueType } : null;
    }
    const full = cls.trim();
    const name = member.trim();
    if (!full || !name) return null;
    const dot = full.lastIndexOf(".");
    const entry: Record<string, Json> = { ns: dot > 0 ? full.slice(0, dot) : "", class: dot > 0 ? full.slice(dot + 1) : full, [kind]: name };
    if (kind === "method") entry.params = 0;
    else entry.type = unityTypeName[valueType] ?? "Single";
    const engine = managed ?? "unity";
    return { engine, label: `${entry.class}.${name}`, ref: { engine, ...entry, instance: "first" }, valueType, isMethod: kind === "method" };
  }

  async function check() {
    const p = build();
    if (!p) return toast("warn", where === "native" ? "That address does not look right" : "Fill in the class and the member");
    if (p.isMethod) return toast("info", "Methods cannot be read", "Press Next and use Test once to call it.");
    setBusy(true);
    try {
      const r = await t.request<{ value: Json }>("ref.read", { ref: p.engine === "native" ? { ...p.ref, value_type: valueType } : p.ref });
      setRead(JSON.stringify(r.value));
    } catch (e) {
      setRead(null);
      toast("error", "Could not read it", e instanceof Error ? e.message : String(e));
    } finally {
      setBusy(false);
    }
  }

  function next() {
    const p = build();
    if (!p) return toast("warn", where === "native" ? "That address does not look right" : "Fill in the class and the member");
    onPick(p);
  }

  return (
    <Dialog
      open={open}
      onClose={onClose}
      title={<span className="row"><Icon name="edit" size={18} /> Add a custom feature</span>}
      footer={
        <>
          <button className="btn" onClick={onClose}>Cancel</button>
          <button className="btn" disabled={busy} onClick={check}><Icon name="eye" size={14} /> Check it reads</button>
          <button className="btn primary" onClick={next}>Next <Icon name="chevron" size={14} /></button>
        </>
      }
    >
      <div className="seg" role="radiogroup" aria-label="Where the value lives" style={{ alignSelf: "flex-start" }}>
        {hasUnity && <button role="radio" aria-checked={where === "unity"} onClick={() => { setWhere("unity"); setRead(null); }}>{managed === "dotnet" ? "C# class member" : "Unity class member"}</button>}
        <button role="radio" aria-checked={where === "native"} onClick={() => { setWhere("native"); setRead(null); }}>Memory address</button>
      </div>
      {where === "unity" ? (
        <>
          <div className="grid2">
            <label className="field"><span>Class</span><input className="input mono" value={cls} placeholder="Player" onChange={(e) => { setCls(e.target.value); setRead(null); }} autoFocus /><small>Add the namespace if it has one: Game.Player</small></label>
            <label className="field"><span>Member</span><input className="input mono" value={member} placeholder="m_maxFoods" onChange={(e) => { setMember(e.target.value); setRead(null); }} /></label>
          </div>
          <div className="grid2">
            <label className="field"><span>Kind</span>
              <select className="select" value={kind} onChange={(e) => setKind(e.target.value as typeof kind)}>
                <option value="field">Field</option><option value="property">Property</option><option value="method">Method (no arguments)</option>
              </select>
            </label>
            {kind !== "method" && (
              <label className="field"><span>Type</span>
                <select className="select" value={valueType} onChange={(e) => setValueType(e.target.value)}>{types.map((x) => <option key={x}>{x}</option>)}</select>
              </label>
            )}
          </div>
          <small className="muted">It uses the game's own copy when there is one (like the local player), otherwise the first live object of that class.</small>
        </>
      ) : (
        <div className="grid2">
          <label className="field"><span>Address or pointer chain</span><input className="input mono" value={expr} placeholder="[[Game.exe+0xC030]+0x8]+0x10" onChange={(e) => { setExpr(e.target.value); setRead(null); }} autoFocus /><small>Game.exe+0x1234, a raw address, or a chain from Find a value</small></label>
          <label className="field"><span>Type</span>
            <select className="select" value={valueType} onChange={(e) => setValueType(e.target.value)}>{types.map((x) => <option key={x}>{x}</option>)}</select>
          </label>
        </div>
      )}
      {read !== null && <div className="badge accent mono" style={{ alignSelf: "flex-start" }}>Reads {read} right now</div>}
      <RiskNote />
    </Dialog>
  );
}
