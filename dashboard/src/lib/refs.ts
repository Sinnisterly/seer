// Builds feature targets and offset pins from what the user is looking at.
import type { EngineId, Inspection, Json, Member } from "../protocol";

export interface Picked {
  engine: EngineId;
  label: string;           // shown in dialogs, e.g. "PlayerHealth.currentHealth"
  ref: Record<string, Json>;
  valueType: string;       // float, int32, bool, ...
  value?: Json;
  isMethod?: boolean;
  boolArg?: boolean;        // a method that takes one bool: SetGodMode(bool)
  bytes?: string;          // default bytes for a patch feature
  choices?: { name: string; value: Json }[];   // names the game has for this value
  pin?: { section: string; name: string; entry: Record<string, Json> };
}

const unityType: Record<string, string> = { Single: "float", Double: "double", Int32: "int32", UInt32: "uint32", Int64: "int64", long: "int64", UInt64: "uint64", ulong: "uint64", Int16: "int16", Byte: "uint8", Boolean: "bool", float: "float", int32: "int32", bool: "bool" };
const ueType: Record<string, string> = { FloatProperty: "float", DoubleProperty: "double", IntProperty: "int32", UInt32Property: "uint32", Int64Property: "int64", UInt64Property: "uint64", ByteProperty: "uint8", BoolProperty: "bool", Int16Property: "int16" };

export function valueTypeOf(engine: EngineId, type: string) {
  if (engine === "unity" || engine === "dotnet") return unityType[type] ?? "float";
  if (engine === "unreal") return ueType[type] ?? "float";
  return ["float", "double", "int32", "uint32", "int64", "uint64", "int16", "int8", "uint8", "bool"].includes(type) ? type : "float";
}

export function pickMember(engine: EngineId, insp: Inspection, m: Member): Picked | null {
  const picked = pickRef(engine, insp, m);
  if (!picked || picked.isMethod || !m.choices) return picked;
  // Managed engines show an enum by name, and a feature needs its number.
  const value = m.choices.find((c) => c.name === m.value)?.value ?? m.value;
  const wide = m.choices.some((c) => Math.abs(Number(c.value)) > 0x7fffffff);
  const valueType = wide ? "int64" : picked.valueType.includes("int") ? picked.valueType : "int32";
  return { ...picked, choices: m.choices, value, valueType };
}

function pickRef(engine: EngineId, insp: Inspection, m: Member): Picked | null {
  // Unity and .NET games share the C# bridge, so their refs look the same.
  if (engine === "unity" || engine === "dotnet") {
    // A class page (statics) has type "class" and the class name as its title.
    const full = insp.type === "class" ? insp.title : insp.type;
    const dot = full.lastIndexOf(".");
    const cls = dot > 0 ? full.slice(dot + 1) : full;
    const ns = dot > 0 ? full.slice(0, dot) : "";
    if (cls === "GameObject" || cls === "class" || cls === "Assembly" || cls === "Scene") return null;
    const kind = m.kind === "method" ? "method" : m.property ? "property" : "field";
    const entry: Record<string, Json> = { ns, class: cls, [kind]: m.name };
    if (insp.instance && !m.static && insp.type !== "class") entry.instance = insp.instance;
    if (kind !== "method") entry.type = m.type;
    if (kind === "method") {
      entry.params = Array.isArray(m.params) ? m.params.length : 0;
      if (Array.isArray(m.params)) entry.signature = m.params;  // tells overloads apart
    }
    return {
      engine, label: `${cls}.${m.name}`, ref: { engine, ...entry, instance: m.static || insp.type === "class" ? "static" : insp.instance || "first" },
      valueType: valueTypeOf(engine, m.type), value: m.value, isMethod: kind === "method",
      boolArg: kind === "method" && Array.isArray(m.params) && m.params.length === 1 && /bool/i.test(String(m.params[0])),
      pin: { section: engine, name: `${cls}.${m.name}`, entry },
    };
  }
  if (engine === "unreal") {
    const page = insp.type === "class", cls = page ? insp.title : insp.type;
    if (m.kind === "method") return { engine, label: `${cls}.${m.name}`, ref: { engine: "unreal", class: cls, function: m.name }, valueType: "float", isMethod: true,
      boolArg: Array.isArray(m.params) && m.params.length === 1 && m.params[0].startsWith("bool") };
    if (!m.offset) return null;
    const entry: Record<string, Json> = { class: cls, property: m.name, type: m.type };
    if (insp.title && !page) entry.object = insp.title;
    return { engine, label: `${cls}.${m.name}`, ref: { engine: "unreal", ...entry }, valueType: valueTypeOf(engine, m.type), value: m.value, pin: { section: "unreal.bindings", name: `${cls}.${m.name}`, entry } };
  }
  if (engine === "godot") {
    if (m.ref) {
      const isMethod = m.kind === "method";
      return { engine, label: `${insp.title}.${m.name}`, ref: m.ref, valueType: isMethod ? "float" : valueTypeOf(engine, m.type), value: m.value, isMethod,
        boolArg: isMethod && Array.isArray(m.params) && m.params.length === 1 && m.params[0].startsWith("bool") };
    }
    const path = insp.sections.flatMap((s) => s.members).find((x) => x.name === "path")?.value;
    if (!m.offset || typeof path !== "string") return null;
    return { engine, label: `${path} @ ${m.offset}`, ref: { engine: "godot", path, offset: m.offset, type: m.type === "raw" ? "float" : m.type }, valueType: m.type === "raw" ? "float" : valueTypeOf(engine, m.type), value: m.value };
  }
  return null;
}

// "[[Game.exe+0xC030]+0x8]+0x10" -> {type:"module", module, rva, offsets:["0x8","0x10"]}
export function refFromExpr(expr: string): Record<string, Json> | null {
  const s = expr.replace(/\s+/g, "");
  let depth = 0;
  while (s[depth] === "[") depth++;
  const m = s.slice(depth).match(/^([^\]+]+\.(?:exe|dll))(?:\+(0x[0-9a-f]+|[0-9a-f]+))?/i);
  const t = s.slice(depth).match(/^(?:target:)?([A-Za-z_][\w.]*)(?![\w.]*\.(?:exe|dll))/i);
  let rest: string;
  let base: Record<string, Json>;
  if (m) {
    base = { type: "module", module: m[1], rva: m[2] ? (m[2].startsWith("0x") ? m[2] : "0x" + m[2]) : "0x0" };
    rest = s.slice(depth + m[0].length);
  } else if (t && !/^(0x)?[0-9a-f]+$/i.test(t[1])) {
    base = { type: "target", name: t[1] };
    rest = s.slice(depth + t[0].length);
  } else {
    const h = s.match(/^(0x[0-9a-f]+)(?:\+(0x[0-9a-f]+))?$/i);
    return h ? { type: "address", address: "0x" + (parseInt(h[1], 16) + (h[2] ? parseInt(h[2], 16) : 0)).toString(16).toUpperCase() } : null;
  }
  const offsets: string[] = [];
  for (let i = 0; i < depth; i++) {
    const r = rest.match(/^\](?:\+(0x[0-9a-f]+|\d+))?/i);
    if (!r) return null;
    offsets.push(r[1] ?? "0x0");
    rest = rest.slice(r[0].length);
  }
  if (rest) {
    // A trailing "+0x10" adds to the last offset, or to the rva with no chain.
    const tail = rest.match(/^\+(0x[0-9a-f]+)$/i);
    if (!tail) return null;
    const add = parseInt(tail[1], 16);
    if (offsets.length) offsets[offsets.length - 1] = "0x" + (parseInt(offsets[offsets.length - 1], 16) + add).toString(16).toUpperCase();
    else if (base.type === "module") base.rva = "0x" + (parseInt(String(base.rva), 16) + add).toString(16).toUpperCase();
    else return null;
  }
  return offsets.length ? { ...base, offsets } : base;
}
