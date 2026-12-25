// Turns what the user typed into the value sent to the game.
import type { Json } from "../protocol";

// Blank and non-finite text is refused: Number("") is 0 and NaN reaches the game as null.
export function parseNumber(text: string): number {
  const n = text.trim() === "" ? NaN : Number(text);
  if (!Number.isFinite(n)) throw new Error("that is not a number");
  return n;
}

// A value to write. Whole numbers a double cannot hold stay exact as a BigInt.
export function parseValue(text: string): number | bigint {
  const n = parseNumber(text);
  return /^\s*-?\d+\s*$/.test(text) && !Number.isSafeInteger(n) ? BigInt(text.trim()) : n;
}

// The game sends 64-bit integers as JSON numbers, which JSON.parse would round.
// Those arrive here as strings of digits, and BigInts leave as plain numbers.
// `exact` makes them BigInts instead, for a menu pack that goes to a file and back.
export function decodeWire(text: string, exact = false): unknown {
  const mark = exact ? "\\u0001int:" : "";
  if (/\d{16}/.test(text))
    text = text.replace(/"[^"\\]*(?:\\.[^"\\]*)*"|-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?/g, (m) =>
      m[0] !== '"' && /^-?\d+$/.test(m) && !Number.isSafeInteger(Number(m)) ? `"${mark}${m}"` : m);
  return JSON.parse(text, exact ? (_, v) => (typeof v === "string" && /^\u0001int:-?\d+$/.test(v) ? BigInt(v.slice(5)) : v) : undefined);
}

// The marker must not be NUL: the page is inlined, and HTML turns a NUL into another character.
export function encodeWire(value: unknown): string {
  return JSON.stringify(value, (_, v) => (typeof v === "bigint" ? `\u0001int:${v}` : v)).replace(/"\\u0001int:(-?\d+)"/g, "$1");
}

export function parseFor(type: string, text: string): Json {
  const t = type.toLowerCase();
  if (/bool/.test(t)) return text === "true" || text === "1";
  if (/^(u?int(8|16|32|64)?|u?intptr|s?byte|u?short|u?long|float|double|single|decimal)(property)?$/.test(t)) return parseValue(text);
  return text;
}

// The feature value box. A string is a 64-bit value too large for a double.
export const showValue = (v: number | bigint | string): string =>
  typeof v === "number" && !Number.isInteger(v) ? String(Math.round(v * 1000) / 1000) : String(v);

// What to save after the box loses focus: nothing unless the text holds a different number.
export function typedValue(text: string, current: number | string): number | bigint | undefined {
  if (text === showValue(current) || !text.trim() || !Number.isFinite(Number(text))) return undefined;
  const v = parseValue(text);
  return String(v) === String(current) ? undefined : v;
}

// The +/- buttons on a large value. The range is stored as doubles, so it is not applied.
export const stepValue = (current: string, delta: number): bigint => BigInt(current) + BigInt(Math.round(delta));

// A value that came from the game, ready to send back exactly.
export const wireNumber = (v: number | bigint | string): number | bigint => (typeof v === "string" ? BigInt(v) : v);

// One press of a stepper's minus or plus.
export function stepped(current: number | string, dir: -1 | 1, step: number, min: number, max: number): number | bigint {
  if (typeof current === "string") return stepValue(current, dir * step);
  return Number(Math.min(max, Math.max(min, current + dir * step)).toFixed(6));
}
