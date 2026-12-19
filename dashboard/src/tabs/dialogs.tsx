import { useEffect, useState } from "react";
import type { FeatureDef, FeatureKind, Json } from "../protocol";
import { useStore } from "../lib/store";
import type { Picked } from "../lib/refs";
import { Dialog } from "../ui/Dialog";
import { HotkeyInput } from "../ui/controls";
import { Icon } from "../ui/Icon";
import { useToast } from "../ui/Toast";

const kinds: { value: FeatureKind; label: string; help: string; method?: boolean }[] = [
  { value: "freeze", label: "Freeze", help: "Keeps the value at what you set, every 50 ms, while the feature is on." },
  { value: "set", label: "Set once", help: "Writes the value one time when you press its button or hotkey." },
  { value: "scale", label: "Scale", help: "Multiplies the value it had when you turned the feature on." },
  { value: "clamp", label: "Clamp", help: "Keeps the value between a minimum and a maximum." },
  { value: "patch", label: "Byte patch", help: "Replaces bytes in game code (for example NOP or RET) and puts them back when off." },
  { value: "call", label: "Call", help: "Calls the method or function once, from its button or hotkey.", method: true },
];
const types = ["float", "double", "int32", "uint32", "int64", "int16", "int8", "uint8", "bool"];

export function FeatureDialog({ picked, onClose, onSaved }: { picked: Picked | null; onClose: () => void; onSaved?: () => void }) {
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
  const [busy, setBusy] = useState(false);
  const isMethod = !!picked?.isMethod;
  const native = picked?.engine === "native";

  useEffect(() => {
    if (!picked) return;
    setName(picked.label.split(/[./]/).filter(Boolean).pop() ?? picked.label);
    setGroup("");
    setKind(picked.isMethod ? "call" : picked.bytes ? "patch" : "freeze");
    setValueType(picked.valueType);
    const v = picked.value;
    setValue(typeof v === "number" ? String(v) : typeof v === "boolean" ? (v ? "1" : "0") : "0");
    setMin("0");
    setMax(typeof v === "number" && v > 100 ? String(Math.ceil(v * 2)) : "100");
    setBytes(picked.bytes ?? "90 90 90 90 90");
    setHotkey("");
  }, [picked]);

  const allowed = kinds.filter((k) => (isMethod ? k.method || (k.value === "patch" && native) : !k.method && (k.value !== "patch" || native)));
  const hasValue = ["freeze", "set", "scale", "clamp"].includes(kind);

  async function save() {
    if (!picked) return;
    const def: FeatureDef = { name: name.trim(), group: group.trim(), kind, value_type: valueType, hotkey, target: picked.ref };
    if (hasValue) Object.assign(def, { value: Number(value), min: Number(min), max: Number(max), step: valueType.includes("int") ? 1 : kind === "scale" ? 0.1 : 0.5 });
    if (kind === "clamp") Object.assign(def, { clamp_min: Number(min), clamp_max: Number(max) });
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
          <button className="btn primary" disabled={busy} onClick={save}><Icon name="save" size={14} /> Save feature</button>
        </>
      }
    >
      <div className="badge accent mono" style={{ alignSelf: "flex-start", height: "auto", padding: "4px 9px", whiteSpace: "normal" }}>{picked?.label}</div>
      <div className="grid2">
        <label className="field"><span>Name</span><input className="input" value={name} onChange={(e) => setName(e.target.value)} autoFocus /></label>
        <label className="field"><span>Group (optional)</span><input className="input" value={group} placeholder="Player, Combat, ..." onChange={(e) => setGroup(e.target.value)} /></label>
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
      {hasValue && (
        <div style={{ display: "grid", gridTemplateColumns: "110px repeat(3, minmax(0, 1fr))", gap: 10 }}>
          <label className="field"><span>Type</span>
            <select className="select" value={valueType} onChange={(e) => setValueType(e.target.value)} disabled={!native && picked?.engine !== "godot"}>
              {types.map((x) => <option key={x}>{x}</option>)}
            </select>
          </label>
          <label className="field"><span>{kind === "scale" ? "Multiplier" : kind === "clamp" ? "Start value" : "Value"}</span><input className="input mono" inputMode="decimal" value={value} onChange={(e) => setValue(e.target.value)} /></label>
          <label className="field"><span>Min</span><input className="input mono" value={min} onChange={(e) => setMin(e.target.value)} /></label>
          <label className="field"><span>Max</span><input className="input mono" value={max} onChange={(e) => setMax(e.target.value)} /></label>
        </div>
      )}
      {kind === "patch" && (
        <label className="field"><span>Bytes</span><input className="input mono" value={bytes} onChange={(e) => setBytes(e.target.value)} /><small>Hex bytes written at the address. 90 is NOP, C3 is RET. The original bytes come back when the feature is off.</small></label>
      )}
      <div className="row">
        <span className="field grow"><span>Hotkey (optional)</span><small>Toggles the feature in game. Menus can change it too.</small></span>
        <HotkeyInput value={hotkey} onChange={setHotkey} size="md" />
      </div>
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
