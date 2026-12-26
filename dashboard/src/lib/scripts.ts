// Script examples a beginner can read, and the small text rules of the editor and shared menus.
export const EXAMPLES: { title: string; text: string }[] = [
  {
    title: "Heal on a key",
    text: `-- Press H to fill your health.
-- Change the name to the one in your game.
seer.on_key("H", function()
  local health = seer.find("PlayerHealth.currentHealth")
  seer.set(health, 100)
  seer.notify("Healed")
end)
`,
  },
  {
    title: "Repeating refill",
    text: `-- Every 2 seconds, top your gold up to 500.
seer.every(2, function()
  local gold = seer.find("Wallet.Gold")
  if seer.get(gold) < 500 then
    seer.set(gold, 500)
  end
end)
`,
  },
  {
    title: "Text on the screen",
    text: `-- Write a line near the top left corner, in green.
seer.draw(function(d)
  d:text(20, 20, "My mod is on", "#3ddc84")
end)
`,
  },
  {
    title: "Menu button",
    text: `-- Add a button to the menu that gives 100 gold.
seer.menu.button("Give 100 gold", function()
  local gold = seer.find("Wallet.Gold")
  seer.set(gold, seer.get(gold) + 100)
end)
`,
  },
];

/** What Tab does in the editor: two spaces where the cursor is. */
export const indentAt = (value: string, start: number, end: number) => ({ text: value.slice(0, start) + "  " + value.slice(end), caret: start + 2 });

/** The scripts inside a shared menu. Someone else wrote the file, so every level is checked. */
export function packScripts(menu: unknown): { title: string; text: string }[] {
  const list = (x: unknown): Record<string, unknown>[] => (Array.isArray(x) ? x.filter((v): v is Record<string, unknown> => !!v && typeof v === "object") : []);
  return list((menu as { tabs?: unknown } | null)?.tabs).flatMap((t) => list(t.items))
    .filter((i) => i.type === "script")
    .map((i) => ({ title: typeof i.title === "string" && i.title ? i.title : "Script", text: typeof i.text === "string" ? i.text : "" }));
}
