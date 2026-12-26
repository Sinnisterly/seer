// "Used by" and the whole-game list it reads: waiting for answers, grouping rows.
import { pickMember } from "./refs";
import type { EngineId, Inspection, SearchResult, TypeRef, TypesStatus, UsedHow, UsedRow } from "../protocol";
import type { Transport } from "../transport/client";

// Asks until done() says so. stop() also drops a reply that is already on its way.
export function follow<T>(ask: () => Promise<T>, done: (r: T) => boolean, got: (r: T) => void, failed: (message: string) => void, ms = 800): () => void {
  let alive = true;
  let timer: ReturnType<typeof setTimeout> | undefined;
  const run = async () => {
    try {
      const r = await ask();
      if (!alive) return;
      got(r);
      if (!done(r)) timer = setTimeout(run, ms);
    } catch (e) {
      if (alive) failed(e instanceof Error ? e.message : String(e));
    }
  };
  run();
  return () => { alive = false; clearTimeout(timer); };
}

// The whole-game list: asks for it to be made if it is not there, then watches until it is.
export function followList(t: Pick<Transport, "request">, engine: string, refresh: boolean, got: (s: TypesStatus) => void, failed: (message: string) => void, ms?: number) {
  let first = true;
  return follow(async () => {
    if (!first) return t.request<TypesStatus>("types.status", { engine });
    first = false;
    if (!refresh) {
      const s = await t.request<TypesStatus>("types.status", { engine });
      if (s.state === "ready") return s;
    }
    return t.request<TypesStatus>("types.build", { engine, ...(refresh ? { refresh } : {}) });
  }, (s) => s.state !== "building", got, failed, ms);
}

export const searchKinds = ["value", "function", "type", "object"] as const;
export type SearchKind = (typeof searchKinds)[number];
export const kindOf = (r: SearchResult): SearchKind => (r.group === "object" ? "object" : r.group === "class" ? "type" : r.kind === "method" ? "function" : "value");

// A live or class id, or a type from the list. Null when the game gave neither.
export type ClassRef = { id: string } | { type: TypeRef };
export function classRef(row: { id?: string; type?: TypeRef | string }): ClassRef | null {
  return row.id ? { id: row.id } : row.type && typeof row.type === "object" ? { type: row.type } : null;
}

export interface UsedTarget { engine: string; name: string; on: ClassRef; member?: string; isFunction?: boolean }
export const usedArgs = (t: UsedTarget, dir: "to" | "from") => ({ engine: t.engine, ...t.on, ...(t.member ? { member: t.member } : {}), ...(dir === "from" ? { dir } : {}) });

// In the order shown. The second heading is for "What it uses".
const HOW: [UsedHow, string, string][] = [
  ["writes", "Changes it", "Changes"],
  ["maybe", "May change it", "May change"],
  ["reads", "Reads it", "Reads"],
  ["uses", "Uses it", "Uses"],
  ["calls", "Called by", "Calls"],
  ["creates", "Creates it", "Creates"],
  ["child", "Child classes", "Child classes"],
  ["typeof", "Used as a type in", "Used as a type in"],
];

export function groupUsed(rows: UsedRow[], dir: "to" | "from") {
  return HOW.map(([how, to, from]) => ({ how, title: dir === "to" ? to : from, rows: rows.filter((r) => r.how === how) })).filter((g) => g.rows.length);
}

// Whether what a row names is a function: the code doing something to the target,
// or, under "What it uses", something that gets called.
export function isFunctionRow(r: UsedRow, dir: "to" | "from") {
  return !!r.member && (dir === "from" ? r.how === "calls" : r.how !== "child" && r.how !== "typeof");
}

// A row only names a function. The open object's row has its parameters, so use that.
export async function pickFunction(t: Pick<Transport, "request">, engine: EngineId, on: ClassRef, member: string) {
  const at = await t.request<{ id: string }>("explorer.locate", { engine, ...on, member });
  const data = await t.request<Inspection>("explorer.inspect", { engine, id: at.id });
  const m = data.sections.flatMap((s) => s.members).find((x) => x.kind === "method" && x.name === member && x.editable);
  const picked = m && pickMember(engine, data, m);
  if (!m || !picked) throw new Error("Seer cannot call this function, or nothing it belongs to is in the game right now. Try another one, or try again in the game.");
  return { picked, params: m.params };
}
