// "Find a value" in the game's objects, over a small made-up set of fields.
import type { FieldRow, Json } from "../protocol";

type Args = Record<string, unknown>;
interface Slot { cls: string; field: string; type: string; object: string; value: number | boolean; last: number | boolean; picked?: boolean }

const slot = (cls: string, field: string, type: string, object: string, value: number | boolean, picked?: boolean): Slot => ({ cls, field, type, object, value, last: value, picked });
const world = (): Slot[] => [
  slot("PlayerStats", "gold", "int32", "Player", 250),
  slot("PlayerHealth", "current", "float", "Player", 100),
  slot("PlayerHealth", "godMode", "bool", "Player", false),
  slot("Inventory", "arrows", "int32", "Player", 100),
  ...Array.from({ length: 12 }, (_, i) => slot("Enemy", "health", "float", `Slime ${i + 1}`, 100, true)),
];
const whole = (type: string) => type.startsWith("int") || type.startsWith("uint");
const matches = (s: Slot, v: unknown) =>
  typeof v === "boolean" ? s.value === v
    : s.type === "bool" ? false
      : whole(s.type) ? s.value === Number(v)
        : Math.abs(Number(s.value) - Number(v)) <= (Number.isInteger(Number(v)) ? 0.5 : 1e-4);

export class MockFields {
  private slots = world();
  private found: number[] = [];
  private round = 0;
  private message = "";

  private status() {
    return { can: true, running: false, progress: 100, objects: 15, fields: this.slots.length, count: this.found.length, first_done: this.round > 0, message: this.message };
  }

  handle(op: string, a: Args): unknown | undefined {
    if (!op.startsWith("fields.")) return undefined;
    if (a.engine === "godot" || a.engine === "native") {
      return op === "fields.status" ? { can: false, running: false, note: "Seer cannot look inside this game's objects. Search everywhere in memory instead." } : undefined;
    }
    switch (op) {
      case "fields.status": return this.status();
      case "fields.first": {
        const kind = String(a.kind ?? "any"), only = typeof a.type === "string" ? a.type : "";
        this.slots = world();
        this.found = this.slots.map((_, i) => i).filter((i) => {
          const s = this.slots[i];
          const k = s.type === "bool" ? "bool" : whole(s.type) ? "whole" : "decimal";
          return (kind === "any" || kind === k) && (!only || only.includes(s.cls)) && (a.value === undefined || matches(s, a.value));
        });
        this.round = 1;
        this.message = `Found ${this.found.length} value${this.found.length === 1 ? "" : "s"}.`;
        return this.status();
      }
      case "fields.next": {
        if (!this.round) throw new Error("start with a first search");
        const mode = String(a.mode ?? "exact");
        this.found = this.found.filter((i) => {
          const s = this.slots[i];
          const keep = mode === "exact" ? matches(s, a.value) : mode === "changed" ? s.value !== s.last : mode === "unchanged" ? s.value === s.last
            : mode === "increased" ? s.value > s.last : s.value < s.last;
          s.last = s.value;
          return keep;
        });
        this.round++;
        this.message = this.found.length ? `${this.found.length} left. Change the value in game and search again.` : "Nothing left. It may be kept as another kind of number. Start a new search.";
        return this.status();
      }
      case "fields.results": {
        const same = (s: Slot) => this.found.filter((i) => this.slots[i].cls === s.cls && this.slots[i].field === s.field).length;
        const rows: FieldRow[] = [];
        const shown = new Map<string, number>();
        for (const i of [...this.found].sort((x, y) => same(this.slots[x]) - same(this.slots[y]))) {
          const s = this.slots[i], key = `${s.cls}.${s.field}`, n = shown.get(key) ?? 0;
          if (n === 5) continue;
          shown.set(key, n + 1);
          const ref: Record<string, Json> = { engine: String(a.engine), ns: "", class: s.cls, field: s.field, type: s.type, instance: s.picked ? `object:${i}` : "first" };
          rows.push({ row: i, object: s.object, id: `obj:${i}`, class: s.cls, field: s.field, type: s.type, value: s.value, previous: s.last, same: same(s), ref, picked: s.picked });
        }
        return { total: rows.length, offset: 0, count: this.found.length, rows };
      }
      case "fields.set": {
        const s = this.slots[Number(a.row)];
        if (!s) throw new Error("search again: that row is out of date");
        s.value = typeof s.value === "boolean" ? a.value === true || a.value === 1 : Number(a.value);
        return { value: s.value };
      }
      case "fields.reset":
        this.found = [];
        this.round = 0;
        this.message = "";
        return this.status();
    }
    return undefined;
  }
}
