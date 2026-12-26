// A word with a dotted underline that explains itself on hover or focus.
// Keeps modding jargon usable for people who have never seen it.
import type { ReactNode } from "react";
import { Tip } from "./Tooltip";

export const glossary: Record<string, string> = {
  offset: "Where a value sits inside an object or the game's code. Game updates often move it.",
  rva: "An address counted from the start of the game's exe or DLL, so it stays the same between runs until the game updates.",
  target: "A named spot in the game (a function or a value) that Seer finds by itself, even after updates.",
  anchor: "A clue used to find a target again: a byte pattern, a text string the code uses, or a class name.",
  pin: "Saves where a value is into mod_offsets.json, so your mod can use it by name next time.",
  feature: "A cheat or tweak you made, like freezing health. It shows in the dashboard and in your in-game menu.",
  freeze: "Keeps writing the same value so the game cannot change it.",
  heap: "Memory the game hands out while it runs. Addresses here change every time you start the game.",
  static: "Inside the game's exe or a DLL, so the address works next time too (until the game updates).",
  hook: "A small detour Seer puts on a game function to watch or change what it does.",
  bridge: "The C# helper Seer loads into Unity games so it can see objects by name.",
  dump: "A set of text files that list everything Seer could find in the game, for reading or for other tools.",
  int32: "A whole number, like 100 or -5. Most counters (gold, ammo) use this.",
  esp: "Markers drawn over the game that show where things are, even behind walls.",
  radar: "A small round map in a corner of the screen. You are in the middle and dots show where things are.",
  assembly: "The lowest level of code, the steps the processor runs. Hard to read, but it names the functions it calls.",
  float: "A number with decimals, like 87.5. Health, speed and timers usually use this.",
};

export function Term({ k, children }: { k: keyof typeof glossary | string; children?: ReactNode }) {
  const text = glossary[k.toLowerCase()];
  if (!text) return <>{children ?? k}</>;
  return (
    <Tip content={text}>
      <span className="term" tabIndex={0}>{children ?? k}</span>
    </Tip>
  );
}
