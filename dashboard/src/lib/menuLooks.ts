// Layout presets, themes and the defaults of a menu's look. A layout never touches colors, and a
// theme never touches where things are.
import type { MenuLayout, MenuLook } from "../protocol";

// The same values the runtime fills in (runtime/src/self/look.cpp).
export const DEFAULT_LOOK: MenuLook = {
  preset: "", theme: "",
  layout: { pages: "top", columns: 1, details: false, split: false, height: 0, spacing: 6 },
  colors: { text: "#F0F2F5", dim: "#9AA3AE", row: "#FFFFFF", field: "#0A0B0E", line: "#2A2F37" },
  corners: 8, border: 1, row_opacity: 5,
  background: { kind: "color", color: "#111418", color2: "#1D2128", angle: 180, opacity: 96, texture: "none", strength: 10, image: "", fit: "fill" },
  font: { kind: "system", name: "Segoe UI", size: 17 },
  logo: "",
};

export const SYSTEM_FONTS = ["Segoe UI", "Bahnschrift", "Georgia", "Trebuchet MS", "Verdana", "Consolas", "Impact", "Comic Sans MS"];

type Shape = Omit<MenuLook["layout"], "spacing">;
export const LAYOUTS: { id: string; name: string; tip: string; width: number; shape: Shape }[] = [
  { id: "sidebar", name: "Sidebar", tip: "Pages down the left side", width: 640, shape: { pages: "left", columns: 1, details: false, split: false, height: 520 } },
  { id: "topbar", name: "Top bar", tip: "Pages along the top, with a details panel", width: 760, shape: { pages: "top", columns: 1, details: true, split: false, height: 480 } },
  { id: "dock", name: "Dock", tip: "Two columns with pages along the bottom", width: 820, shape: { pages: "bottom", columns: 2, details: false, split: false, height: 0 } },
  { id: "wide", name: "Wide", tip: "Two columns with a details panel", width: 960, shape: { pages: "left", columns: 2, details: true, split: false, height: 0 } },
  { id: "panels", name: "Panels", tip: "Separate floating panels", width: 860, shape: { pages: "left", columns: 1, details: true, split: true, height: 560 } },
  { id: "compact", name: "Compact", tip: "A small, simple window", width: 380, shape: { pages: "top", columns: 1, details: false, split: false, height: 0 } },
];

type Skin = Pick<MenuLook, "colors" | "corners" | "border" | "row_opacity" | "font"> & { background: Omit<MenuLook["background"], "image" | "fit"> };
export const THEMES: { id: string; name: string; accent: string; spacing: number; skin: Skin }[] = [
  {
    id: "slate", name: "Slate", accent: "#83CFFF", spacing: 6,
    skin: {
      colors: { text: "#FFFFFF", dim: "#C2C6D2", row: "#464B5C", field: "#1B1E27", line: "#565B6E" }, corners: 10, border: 0, row_opacity: 100,
      font: { kind: "system", name: "Segoe UI", size: 17 },
      background: { kind: "gradient", color: "#3E4251", color2: "#2D3140", angle: 160, opacity: 94, texture: "stripes", strength: 5 },
    },
  },
  {
    id: "orbit", name: "Orbit", accent: "#F5C518", spacing: 4,
    skin: {
      colors: { text: "#F2F2EE", dim: "#A5A7AD", row: "#22252F", field: "#0B0F17", line: "#3A3E4A" }, corners: 0, border: 1, row_opacity: 100,
      font: { kind: "system", name: "Bahnschrift", size: 17 },
      background: { kind: "gradient", color: "#161A24", color2: "#0B0F17", angle: 180, opacity: 94, texture: "none", strength: 10 },
    },
  },
  {
    id: "ember", name: "Ember", accent: "#E0B86B", spacing: 4,
    skin: {
      colors: { text: "#EDE8D9", dim: "#B0AD9C", row: "#2B2821", field: "#0E0E0D", line: "#4A4234" }, corners: 3, border: 1, row_opacity: 100,
      font: { kind: "system", name: "Georgia", size: 17 },
      background: { kind: "gradient", color: "#1D1B17", color2: "#131210", angle: 180, opacity: 97, texture: "none", strength: 10 },
    },
  },
  {
    id: "midnight", name: "Midnight", accent: "#FF5A68", spacing: 6,
    skin: {
      colors: { text: "#F0F2F5", dim: "#9AA3AE", row: "#1D2128", field: "#0A0B0E", line: "#2A2F37" }, corners: 6, border: 1, row_opacity: 100,
      font: { kind: "system", name: "Segoe UI", size: 17 },
      background: { kind: "color", color: "#111418", color2: "#1D2128", angle: 180, opacity: 96, texture: "dots", strength: 6 },
    },
  },
  {
    id: "paper", name: "Paper", accent: "#1F6F54", spacing: 6,
    skin: {
      colors: { text: "#24221E", dim: "#5C574D", row: "#E8E3D7", field: "#D9D4C8", line: "#CFC8B8" }, corners: 8, border: 1, row_opacity: 100,
      font: { kind: "system", name: "Segoe UI", size: 17 },
      background: { kind: "color", color: "#F6F3EB", color2: "#E8E3D7", angle: 180, opacity: 98, texture: "none", strength: 10 },
    },
  },
];

const HEX = /^#[0-9a-f]{6}$/i;

// Every key filled in and in range, like the runtime's clean_look.
export function fillLook(input: unknown): MenuLook {
  const obj = (v: unknown) => (v && typeof v === "object" && !Array.isArray(v) ? v : {}) as Record<string, unknown>;
  const src = obj(input), l = obj(src.layout), c = obj(src.colors), b = obj(src.background), f = obj(src.font);
  const num = (v: unknown, lo: number, hi: number, d: number) => (typeof v === "number" && Number.isFinite(v) ? Math.round(Math.min(hi, Math.max(lo, v))) : d);
  const one = <T,>(v: unknown, all: readonly T[], d: T) => (all.includes(v as T) ? (v as T) : d);
  const color = (v: unknown, d: string) => (typeof v === "string" && HEX.test(v) ? v : d);
  const text = (v: unknown) => (typeof v === "string" ? v.slice(0, 300) : "");
  const D = DEFAULT_LOOK, height = num(l.height, 0, 1400, 0), kind = one(f.kind, ["system", "file", "game"] as const, "system");
  return {
    preset: text(src.preset).slice(0, 40), theme: text(src.theme).slice(0, 40),
    layout: {
      pages: one(l.pages, ["top", "left", "right", "bottom"] as const, "top"), columns: num(l.columns, 1, 2, 1) as 1 | 2,
      details: l.details === true, split: l.split === true, height: height > 0 ? Math.max(height, 200) : 0, spacing: num(l.spacing, 0, 20, 6),
    },
    colors: { text: color(c.text, D.colors.text), dim: color(c.dim, D.colors.dim), row: color(c.row, D.colors.row), field: color(c.field, D.colors.field), line: color(c.line, D.colors.line) },
    corners: num(src.corners, 0, 24, 8), border: num(src.border, 0, 4, 1), row_opacity: num(src.row_opacity, 0, 100, 5),
    background: {
      kind: one(b.kind, ["color", "gradient", "image"] as const, "color"), color: color(b.color, D.background.color), color2: color(b.color2, D.background.color2),
      angle: num(b.angle, 0, 359, 180), opacity: num(b.opacity, 0, 100, 96), texture: one(b.texture, ["none", "stripes", "dots", "grid"] as const, "none"),
      strength: num(b.strength, 0, 100, 10), image: text(b.image), fit: one(b.fit, ["fill", "stretch", "tile"] as const, "fill"),
    },
    font: { kind, name: text(f.name) || "Segoe UI", size: num(f.size, 12, 28, 17) },
    logo: text(src.logo),
  };
}

export function applyLayout(menu: MenuLayout, id: string): MenuLayout {
  const p = LAYOUTS.find((x) => x.id === id);
  if (!p) return menu;
  const look = fillLook(menu.look);
  return { ...menu, width: p.width, look: { ...look, preset: id, layout: { ...look.layout, ...p.shape } } };
}

export function applyTheme(menu: MenuLayout, id: string): MenuLayout {
  const t = THEMES.find((x) => x.id === id);
  if (!t) return menu;
  const look = fillLook(menu.look), { background, ...skin } = t.skin;
  return {
    ...menu, accent: t.accent,
    look: { ...look, ...skin, theme: id, layout: { ...look.layout, spacing: t.spacing }, background: { ...look.background, ...background } },
  };
}

const channels = (hex: string) => [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16));
export const rgba = (hex: string, alpha: number) => `rgb(${channels(hex).join(" ")} / ${alpha})`;
const mix = (over: string, under: string, a: number) =>
  "#" + channels(over).map((v, i) => Math.round(v * a + channels(under)[i] * (1 - a)).toString(16).padStart(2, "0")).join("");
const luminance = (hex: string) => {
  const [r, g, b] = channels(hex).map((v) => (v / 255 <= 0.04045 ? v / 255 / 12.92 : ((v / 255 + 0.055) / 1.055) ** 2.4));
  return 0.2126 * r + 0.7152 * g + 0.0722 * b;
};
export function contrast(a: string, b: string) {
  const x = luminance(a), y = luminance(b);
  return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05);
}

// The worst case of a text color on the background and on rows. A picture cannot be judged, so it is not.
export function readability(look: MenuLook, text = look.colors.text): number {
  const b = look.background;
  if (b.kind === "image") return 21;
  const grounds = b.kind === "gradient" ? [b.color, b.color2] : [b.color];
  return Math.min(...grounds.flatMap((g) => [contrast(text, g), contrast(text, mix(look.colors.row, g, look.row_opacity / 100))]));
}
