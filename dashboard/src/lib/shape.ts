// What the "Find by shape" panel holds, and the explorer.shape request it makes.
export const typeChoices = [
  ["int", "Whole number"], ["float", "Decimal"], ["bool", "Yes or no"], ["string", "Text"], ["position", "Position"], ["other", "Other..."],
] as const;
export type TypeChoice = (typeof typeChoices)[number][0];

export interface ShapeForm {
  base: string;
  contains: { type: TypeChoice; other: string; min: string }[];
  from: string; to: string;
  ordered: string; returns: string; params: string; module: string;
}
export const emptyShape: ShapeForm = { base: "", contains: [], from: "", to: "", ordered: "", returns: "", params: "", module: "" };

// The words on the page, as the engine spells the type.
export function typeName(word: string, engine: string): string {
  const w = word.trim();
  const plain = w.toLowerCase();
  if (plain === "position") return engine === "unreal" ? "Vector" : "Vector3";
  return typeChoices.find(([v, label]) => label.toLowerCase() === plain && v !== "other")?.[0] ?? w;
}

const count = (s: string) => (/^\d+$/.test(s.trim()) ? Number(s) : null);
const types = (s: string, engine: string) => s.split(",").map((x) => x.trim()).filter(Boolean).map((x) => typeName(x, engine));

// Only what was filled in. null: nothing to look for yet.
export function shapeArgs(f: ShapeForm, engine: string): Record<string, unknown> | null {
  const a: Record<string, unknown> = {};
  if (f.base.trim()) a.base = f.base.trim();
  const fields = f.contains
    .map((c) => ({ type: typeName(c.type === "other" ? c.other : c.type, engine), min: count(c.min) || 1 }))
    .filter((c) => c.type);
  if (fields.length) a.fields = fields;
  const min = count(f.from), max = count(f.to);
  if (min !== null || max !== null) a.field_count = { ...(min !== null ? { min } : {}), ...(max !== null ? { max } : {}) };
  const ordered = types(f.ordered, engine);
  if (ordered.length) a.ordered = ordered;
  if (f.returns.trim()) a.returns = typeName(f.returns, engine);
  // "none" asks for a function that takes nothing.
  if (f.params.trim()) a.params = f.params.trim().toLowerCase() === "none" ? [] : types(f.params, engine);
  if (f.module.trim()) a.module = f.module.trim();
  return Object.keys(a).length ? a : null;
}
