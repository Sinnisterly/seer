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
export function decodeWire(text: string): unknown {
  if (/\d{16}/.test(text))
    text = text.replace(/"[^"\\]*(?:\\.[^"\\]*)*"|-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?/g, (m) =>
      m[0] !== '"' && /^-?\d+$/.test(m) && !Number.isSafeInteger(Number(m)) ? `"${m}"` : m);
  return JSON.parse(text);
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
