// The ready-made menu pieces: what a new one starts with and what it still needs.
import type { ListSource, MenuItem, ResolvedItem, WorldStatus } from "../protocol";
import { parseValue } from "./num";

export type PieceType = "grid" | "spots" | "esp" | "radar" | "aim";

export const pieceKinds: { type: PieceType; label: string; tip: string; world: boolean }[] = [
  { type: "grid", label: "Items", tip: "Pick an item from a list", world: false },
  { type: "spots", label: "Teleport", tip: "Save places and jump back", world: true },
  { type: "esp", label: "ESP", tip: "Boxes over enemies or loot", world: true },
  { type: "radar", label: "Radar", tip: "A small map of what ESP finds", world: true },
  { type: "aim", label: "Aim assist", tip: "Turns your view to an enemy", world: true },
];
export const isPiece = (type: string): type is PieceType => pieceKinds.some((k) => k.type === type);

/** Why a piece cannot work in this game, or "" when it can (or nobody has said yet). */
export const worldBlock = (type: string, status: WorldStatus | null) =>
  pieceKinds.some((k) => k.type === type && k.world) && status && !status.supported ? status.note || "Seer cannot find positions and the camera in this game." : "";

export const COLORS = ["#ff4d4d", "#4c9dff", "#3ddc84", "#ffc83d", "#c77dff", "#ff8a3d", "#2ee6d6", "#ffffff"];
export const AIM_KEYS: [string, string][] = [["MouseRight", "Right mouse button"], ["Mouse4", "Side mouse button (back)"], ["Mouse5", "Side mouse button (forward)"], ["MouseMiddle", "Middle mouse button"]];
export const RANGE = { min: 1, max: 10000 };

export const shortId = (type: string) => `${type}-${Math.random().toString(36).slice(2, 8)}`;

export function newPiece(type: PieceType, esp = ""): MenuItem {
  if (type === "grid") return { type, title: "Items", feature: "", input: 0, columns: 3, source: { kind: "typed", rows: [] } };
  if (type === "spots") return { type, title: "Teleport" };
  if (type === "esp") return { type, id: shortId(type), title: "ESP", groups: [], show: { box: true, name: true, distance: true, health: true, line: false }, range: 100 };
  if (type === "radar") return { type, id: shortId(type), title: "Radar", esp, corner: "tr", size: 160, range: 50 };
  return { type, id: shortId(type), title: "Aim assist", groups: [], key: "MouseRight", mode: "hold", radius: 120, smooth: 8, range: 60, height: 0.65 };
}

// The game refuses to aim at players, so say so while picking.
export const looksLikePlayer = (name: string) => /player/i.test(name);

/** What still has to be filled in before the piece can be added, in plain words. */
export function pieceProblem(it: MenuItem, needLook = false): string {
  if (it.type === "grid") {
    if (!it.feature) return "Pick the feature that uses the chosen item.";
    const s = it.source;
    if (!s) return "Choose where the list comes from.";
    if (s.kind === "typed" ? !s.rows.length : !s.ref.engine) return s.kind === "typed" ? "Type at least one item." : "Choose where the list comes from.";
  }
  if ((it.type === "esp" || it.type === "aim") && !it.groups?.length) return "Add at least one kind of thing.";
  if (it.type === "radar" && !it.esp) return "Add an ESP piece first. The radar shows what ESP finds.";
  if (it.type === "aim") {
    if (it.groups?.some((g) => looksLikePlayer(String(g.ref.class ?? "")))) return "Aim assist does not aim at players. Remove that kind.";
    if (needLook && !it.look) return "Choose which value turns your view.";
  }
  return "";
}

/** "Potion = 5" lines become rows. A line with no "=" uses the name as its value. */
export function typedRows(text: string): Extract<ListSource, { kind: "typed" }>["rows"] {
  return text.split("\n").flatMap((line) => {
    const at = line.lastIndexOf("=");
    const name = (at < 0 ? line : line.slice(0, at)).trim(), raw = (at < 0 ? line : line.slice(at + 1)).trim();
    if (!name) return [];
    let value: ReturnType<typeof parseValue> | string = raw;
    try { value = parseValue(raw); } catch { /* words stay words */ }
    return [{ name, value }];
  });
}
export const typedText = (rows: { name: string; value: unknown }[]) => rows.map((r) => `${r.name} = ${r.value}`).join("\n");

// The player's own choices live in the game; the builder's preview borrows them.
export function withPlayerState(items: ResolvedItem[], live: ResolvedItem[]): ResolvedItem[] {
  const features = new Map(live.filter((x) => x.type === "feature").map((x) => [x.id, x]));
  const spots = live.find((x) => x.type === "spots");
  return items.map((it) => {
    if (it.type === "feature") { const f = features.get(it.id); return f ? { ...it, favorite: f.favorite, pinned: f.pinned } : it; }
    if (it.type === "spots") return { ...it, spots: spots?.spots ?? [], back: spots?.back };
    if (it.type === "esp" || it.type === "radar" || it.type === "aim") return { ...it, on: live.find((x) => x.id === it.id)?.on ?? false };
    return it;
  });
}
