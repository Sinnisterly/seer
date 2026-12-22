// The Min, Max and Step boxes of the edit dialog. A clamp feature is bounded in
// game by clamp_min and clamp_max, so those are what its boxes show and change.
import type { FeatureDef } from "../protocol";
import { parseNumber } from "./num";

export type Range = { min: string; max: string; step: string };

export function rangeText(def: FeatureDef | null): Range {
  const clamp = def?.kind === "clamp";
  return {
    min: String((clamp ? def.clamp_min : undefined) ?? def?.min ?? 0),
    max: String((clamp ? def.clamp_max : undefined) ?? def?.max ?? 100),
    step: String(def?.step ?? 1),
  };
}

// Only boxes the user changed are saved: opening and renaming must not move a bound.
export function rangePatch(def: FeatureDef, range: Range): Partial<FeatureDef> {
  const before = rangeText(def);
  const clamp = def.kind === "clamp";
  const patch: Partial<FeatureDef> = {};
  for (const k of ["min", "max", "step"] as const) {
    if (range[k] === before[k]) continue;
    patch[k] = parseNumber(range[k]);
    if (clamp && k !== "step") patch[`clamp_${k}`] = patch[k];
  }
  if (clamp && (patch.min !== undefined || patch.max !== undefined)) {
    const lo = parseNumber(range.min), hi = parseNumber(range.max);
    if (lo > hi) throw new Error("Min must not be above Max");
    // The start value stays inside the new bounds.
    const start = Number(def.value ?? lo), inside = Math.min(hi, Math.max(lo, start));
    if (inside !== start) patch.value = inside;
  }
  return patch;
}
