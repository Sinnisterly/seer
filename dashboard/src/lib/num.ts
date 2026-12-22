// Turns what the user typed into the value sent to the game.
import type { Json } from "../protocol";

// Blank and non-finite text is refused: Number("") is 0 and NaN reaches the game as null.
export function parseNumber(text: string): number {
  const n = text.trim() === "" ? NaN : Number(text);
  if (!Number.isFinite(n)) throw new Error("that is not a number");
  return n;
}

export function parseFor(type: string, text: string): Json {
  const t = type.toLowerCase();
  if (/bool/.test(t)) return text === "true" || text === "1";
  if (/(int|single|float|double|byte|short|long|property$)/.test(t) && !/str/.test(t)) return parseNumber(text);
  return text;
}
