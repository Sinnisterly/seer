// Mock of "Find by shape": enough of explorer.shape to try every part of the panel.
import type { ShapeReply, ShapeRow } from "../protocol";
import type { MockEngine } from "./engines";
import { typeRef, unloaded, type Step6 } from "./step6";

type Args = Record<string, unknown>;
type Range = { min?: number; max?: number };

const spell: Record<string, string> = { int32: "int", "system.int32": "int", single: "float", "system.single": "float", boolean: "bool", "system.boolean": "bool", "system.string": "string", fstring: "string" };
const norm = (t: string) => spell[t.toLowerCase()] ?? t.toLowerCase();
const within = (n: number, r?: Range) => !r || (n >= (r.min ?? 0) && n <= (r.max ?? Infinity));

export class Shape {
  constructor(private engines: Record<string, MockEngine>, private step6: Step6) {}

  handle(op: string, a: Args): ShapeReply | undefined {
    if (op !== "explorer.shape") return undefined;
    const engine = String(a.engine ?? "unity");
    const e = this.engines[engine];
    const list = this.step6.status(false);
    // .NET without Unity or Godot keeps no list of live objects.
    const cannot = a.live && engine === "dotnet" ? "Seer cannot tell which classes are in use in this kind of game." : "";
    const live = !!a.live && !cannot;
    const rows: ShapeRow[] = [];
    for (const c of e ? [...this.step6.classes(engine), ...(list.state === "ready" ? unloaded : [])] : []) {
      const info = c.id ? (e.classInfo(c.id) as { base?: string[]; methods?: { returns: string; params: string[] }[] }) : {};
      const chain = info.base ?? (engine === "unity" ? ["MonoBehaviour"] : []);
      const short = (n: string) => n.slice(n.lastIndexOf(".") + 1).toLowerCase();
      const types = c.fields.map((f) => norm(f.type));
      const ordered = (a.ordered as string[] | undefined)?.map(norm);
      const params = (a.params as string[] | undefined)?.map(norm);
      const returns = a.returns === undefined ? undefined : norm(String(a.returns));
      if (a.base && !chain.some((b) => b.toLowerCase() === String(a.base).toLowerCase() || short(b) === String(a.base).toLowerCase())) continue;
      if (a.name && !c.full.toLowerCase().includes(String(a.name).toLowerCase())) continue;
      if (a.hide_empty && !c.fields.length && !c.methods.length) continue;
      if (live && !c.id) continue; // only loaded classes can have objects
      if (a.module && !"assembly-csharp".includes(String(a.module).toLowerCase())) continue;
      if (!((a.fields as ({ type: string } & Range)[] | undefined) ?? []).every((w) => within(types.filter((t) => t === norm(w.type)).length, w))) continue;
      if (ordered && !types.some((_, i) => ordered.every((t, n) => types[i + n] === t))) continue;
      if (!within(c.fields.length, a.field_count as Range | undefined)) continue;
      if ((params || returns !== undefined) && !(info.methods ?? []).some((m) =>
        (returns === undefined || norm(m.returns) === returns) &&
        (!params || (m.params.length === params.length && params.every((p, i) => p === "*" || norm(m.params[i].split(" ")[0]) === p))))) continue;
      rows.push({
        type: typeRef(c), title: c.name, subtitle: c.full, kind: "class", base: chain[0] ?? "", fields: c.fields.length, methods: c.methods.length,
        sample: c.fields.slice(0, 3).map((f) => `${f.type} ${f.name}`), ...(live ? { live: 1 + (c.name.length % 3) } : {}),
      });
    }
    const limit = Math.min(Number(a.limit ?? 200), 500);
    return { results: rows.slice(0, limit), total: rows.length, partial: rows.length > limit, list, ...(cannot ? { live_note: cannot } : {}) };
  }
}
