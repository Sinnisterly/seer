// Small rules for showing trace results.
import type { TraceRow } from "../protocol";
import { classRef, type ClassRef } from "./usedby";

/** Where a row's function lives. A type may arrive as its full name or as parts. */
export const traceRef = (r: { id?: string; type?: TraceRow["type"] }): ClassRef | null =>
  classRef({ id: r.id, type: typeof r.type === "string" && r.type ? { full: r.type } : r.type });

export const argsText = (v: unknown) => (typeof v === "string" ? v : Array.isArray(v) ? v.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(", ") : JSON.stringify(v));

/** What ran only while the player did the thing comes first, rarest first: that is usually the one. */
export function sortTrace(rows: TraceRow[]) {
  const by = (a: TraceRow, b: TraceRow) => a.count - b.count || a.title.localeCompare(b.title);
  return { only: rows.filter((r) => r.only_second).sort(by), other: rows.filter((r) => !r.only_second && r.count > 0).sort(by) };
}
