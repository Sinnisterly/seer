// Turns code text into lines of colored pieces and links. Everything stays text.
import type { CodeLink } from "../protocol";

export interface Seg { text: string; cls?: "c" | "s" | "n" | "k"; to?: CodeLink["to"] }

const WORDS = "abstract as async await base bool break byte case catch char checked class const continue decimal default delegate do double else enum event explicit extern false finally fixed float for foreach func get goto if implicit in int interface internal is lock long namespace new null object operator out override params private protected public readonly ref return sbyte sealed set short sizeof stackalloc static string struct super switch this throw true try typeof uint ulong unchecked unsafe ushort using var virtual void volatile while yield elif extends match pass self signal and or not function local defaultproperties simulated final native exec";

function colors(language: string): RegExp {
  const comment = language === "gdscript" ? "#.*" : language === "asm" ? ";.*|//.*" : String.raw`\/\*[\s\S]*?(?:\*\/|$)|\/\/.*`;
  return new RegExp(String.raw`(${comment})|("(?:\\.|[^"\\\n])*"?|'(?:\\.|[^'\\\n])*'?)|(\b0x[0-9a-fA-F]+\b|\b\d+(?:\.\d+)?[fFdDmM]?\b)|\b(${WORDS.replace(/ /g, "|")})\b`, "g");
}

export function codeLines(text: string, links: CodeLink[], language: string): Seg[][] {
  // [start, end, piece] spans: links first, they win over coloring.
  const spans: [number, number, Omit<Seg, "text">][] = [];
  let last = 0;
  for (const l of [...links].sort((a, b) => a.start - b.start)) {
    if (!(Number.isInteger(l.start) && Number.isInteger(l.end) && l.start >= last && l.end > l.start && l.end <= text.length)) continue;
    spans.push([l.start, l.end, { to: l.to }]);
    last = l.end;
  }
  const linked = spans.length;
  let at = 0;
  for (const m of text.matchAll(colors(language))) {
    const start = m.index!, end = start + m[0].length;
    while (at < linked && spans[at][1] <= start) at++;
    if (at < linked && spans[at][0] < end) continue;
    spans.push([start, end, { cls: m[1] ? "c" : m[2] ? "s" : m[3] ? "n" : "k" }]);
  }
  spans.sort((a, b) => a[0] - b[0]);

  const lines: Seg[][] = [[]];
  const push = (part: string, piece: Omit<Seg, "text">) => part.split("\n").forEach((s, i) => {
    if (i) lines.push([]);
    if (s) lines[lines.length - 1].push({ text: s.replace(/\r$/, ""), ...piece });
  });
  let pos = 0;
  for (const [start, end, piece] of spans) {
    push(text.slice(pos, start), {});
    push(text.slice(start, end), piece);
    pos = end;
  }
  push(text.slice(pos), {});
  return lines;
}
