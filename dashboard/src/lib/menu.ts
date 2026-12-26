// Menu layout rules shared by the builder, the preview and the mock.
// resolve() mirrors the runtime's menu.cpp.
import type { Choice, FeatureDef, FeatureView, MenuControl, MenuInput, MenuItem, ResolvedItem } from "../protocol";
import { parseValue } from "./num";

const unavailable = (why: string) => `Not available: ${why.replace(/[.!?]?$/, (end) => end || ".")}`;

function controlOf(style: string, hasValue: boolean, choices: number): MenuControl {
  if (!hasValue || style === "toggle-only") return "none";
  if (style === "dropdown") return choices ? "dropdown" : "number";
  return style === "stepper" || style === "number" ? style : choices ? "dropdown" : "slider";
}

const blank = { number: 0, bool: false, string: "" } as const;

// Only the inputs the player sees, in order: that order is what "input" actions count.
const inputsOf = (def?: FeatureDef): MenuInput[] => (def?.params ?? []).flatMap((p, i) => {
  if (!p.ask) return [];
  const value = def!.args?.[i] ?? (p.kind === "enum" ? p.choices?.[0]?.value ?? 0 : blank[p.kind]);
  return [{ name: p.name, kind: p.kind, value, ...(p.choices ? { choices: p.choices } : {}) }];
});

function fromFeature(f: FeatureView, def: FeatureDef | undefined, it: MenuItem): ResolvedItem {
  const style = it.style ?? "", choices = def?.choices ?? [];
  return {
    type: "feature", id: f.id, text: it.text || f.name, style, tip: f.description, help: it.help ?? "",
    enabled: f.enabled, available: f.available, reason: f.available === false ? unavailable(f.reason ?? "") : "", hasValue: f.hasValue, value: f.value,
    min: f.min, max: f.max, step: f.step, hotkey: f.hotkey, isAction: f.isAction, group: f.group,
    button: f.isAction || style === "button", control: controlOf(style, f.hasValue, choices.length), choices, inputs: inputsOf(def),
  };
}

export function resolve(items: MenuItem[], feats: FeatureView[], defs: FeatureDef[] = []): ResolvedItem[] {
  const out: ResolvedItem[] = [];
  const add = (f: FeatureView, it: MenuItem) => out.push(fromFeature(f, defs.find((d) => d.id === f.id), it));
  items.forEach((it, i) => {
    if (it.type === "all-features") {
      // Ungrouped first, then each group once.
      for (const group of new Set(["", ...feats.map((f) => f.group)])) {
        if (group) out.push({ type: "section", key: `${i}:${group}`, text: group, folded: false });
        for (const f of feats) if (f.group === group) add(f, { type: "feature" });
      }
      if (!feats.length) out.push({ type: "text", text: "No features yet. Make some in the web dashboard." });
    } else if (it.type === "feature") {
      const f = feats.find((x) => x.id === it.id);
      if (f) add(f, it);
      else out.push({ type: "feature", id: it.id, text: it.text || it.id || "(pick a feature)", available: false, reason: unavailable(it.id ? "this feature was deleted" : "pick a feature") });
    } else if (it.type === "script") {
      return;   // a script shows only what it adds while it runs
    } else if (it.type === "grid") {
      const f = feats.find((x) => x.id === it.feature);
      const why = !f ? (it.feature ? "this feature was deleted" : "pick a feature") : f.available === false ? f.reason ?? "" : null;
      out.push({
        type: "grid", key: String(i), id: it.feature, source: it.source, input: it.input ?? 0, title: it.title, columns: it.columns ?? 3,
        rows: it.source?.kind === "typed" ? it.source.rows : undefined, available: why === null, reason: why === null ? "" : unavailable(why),
        inputs: inputsOf(defs.find((d) => d.id === it.feature)).filter((_, n) => n !== (it.input ?? 0)),
      });
    } else if (it.type === "section") out.push({ type: "section", key: String(i), text: it.text || "Section", folded: !!it.folded });
    else if (it.type === "subtab") out.push({ type: "subtab", key: String(i), text: it.text || "Page" });
    else out.push(it);
  });
  return out;
}

export function stylesFor(f: FeatureView, choices = false): { value: string; label: string }[] {
  return [
    { value: "", label: f.hasValue ? (choices ? "Automatic (dropdown)" : "Slider") : f.isAction ? "Button" : "Checkbox" },
    ...(f.hasValue ? [
      { value: "stepper", label: "Minus and plus buttons" }, { value: "number", label: "Number box" },
      { value: "dropdown", label: "Dropdown list" }, { value: "toggle-only", label: f.isAction ? "Button only, no value" : "Checkbox only, no value" },
    ] : []),
    ...(f.isAction ? [] : [{ value: "button", label: "Button" }]),
  ];
}

const isMarker = (it?: MenuItem) => it?.type === "section" || it?.type === "subtab";

// Where a moved row lands, or null if it cannot move that way. A section takes its
// rows along and a subtab takes its page.
export function moveItem<T extends MenuItem>(items: T[], i: number, dir: -1 | 1): { items: T[]; to: number; count: number } | null {
  const type = items[i]?.type;
  const ends = (x: T) => x.type === "subtab" || (type === "section" && x.type === "section");
  let end = i + 1;
  if (isMarker(items[i])) while (end < items.length && !ends(items[end])) end++;
  const block = items.slice(i, end), rest = [...items.slice(0, i), ...items.slice(end)];
  let to = i + dir;
  if (type === "subtab") {
    // Only whole pages swap: rows above the first subtab show on every page.
    if (dir < 0) { to = i - 1; while (to >= 0 && items[to].type !== "subtab") to--; }
    else if (end < items.length) { to = i + 1; while (to < rest.length && rest[to].type !== "subtab") to++; }
    else to = -1;
  } else if (type === "section") {
    if (dir < 0) {
      // Over the whole section above, so its rows stay with it.
      let p = i - 1;
      while (p >= 0 && !isMarker(items[p])) p--;
      if (items[p]?.type === "section") to = p;
    } else if (end < items.length) {
      // Past the next section, or past the next page's loose rows, so none are swallowed.
      to = i + 1;
      while (to < rest.length && !isMarker(rest[to])) to++;
    } else to = -1;
  }
  if (to < 0 || to > rest.length) return null;
  return { items: [...rest.slice(0, to), ...block, ...rest.slice(to)], to, count: block.length };
}

/** A row dragged onto another one: the same moves as the arrows, repeated until it is there. */
export function dragItem<T extends MenuItem>(items: T[], from: number, onto: number): { items: T[]; to: number; count: number } | null {
  const dir = onto > from ? 1 : -1, target = items[onto];
  const first = from === onto || !target ? null : moveItem(items, from, dir);
  // A section or page cannot be dropped on one of its own rows.
  if (!first || (dir > 0 && onto < from + first.count)) return null;
  let moved = first;
  while (dir > 0 ? moved.to < moved.items.indexOf(target) : moved.to > moved.items.indexOf(target)) {
    const next = moveItem(moved.items, moved.to, dir);
    if (!next) break;
    moved = next;
  }
  return moved;
}

export function indented(items: MenuItem[]): boolean[] {
  let inside = false;
  return items.map((it) => {
    if (isMarker(it)) { inside = it.type === "section"; return false; }
    return inside;
  });
}

// The dropdown names typed in a feature dialog. Rows left completely empty are skipped.
export function parseChoices(rows: { name: string; value: string }[]): Choice[] {
  const out = rows.flatMap((r, i) => {
    const name = r.name.trim();
    if (!name && !r.value.trim()) return [];
    if (!name) throw new Error(`Choice ${i + 1} needs a name.`);
    try { return [{ name, value: parseValue(r.value.trim()) }]; }
    catch { throw new Error(`Choice "${name}" needs a number, like 1.`); }
  });
  if (out.length > 64) throw new Error("A dropdown holds at most 64 choices.");
  return out;
}
