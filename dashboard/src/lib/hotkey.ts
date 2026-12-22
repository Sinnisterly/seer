// Turns a key press into the text runtime/src/features/hotkey.cpp can parse.
// Keep the names here in step with its kNames table.
const names = ["Space", "Enter", "Tab", "Esc", "Backspace", "Insert", "Delete", "Home", "End", "PageUp", "PageDown", "Up", "Down", "Left", "Right"];
const aliases: Record<string, string> = { " ": "Space", ArrowUp: "Up", ArrowDown: "Down", ArrowLeft: "Left", ArrowRight: "Right" };

type Press = { key: string; code: string; ctrlKey: boolean; shiftKey: boolean; altKey: boolean };

// undefined: a modifier on its own, keep waiting. null: the game cannot use this key.
export function hotkeyFrom(e: Press): string | null | undefined {
  if (["Control", "Shift", "Alt", "AltGraph", "Meta"].includes(e.key)) return undefined;
  const digit = /^Digit(\d)$/.exec(e.code)?.[1];   // Shift+1 reports "!" as the key
  const pad = /^Numpad(\d)$/.exec(e.code)?.[1];
  let k: string | undefined;
  if (digit) k = digit;
  else if (pad && /^\d$/.test(e.key)) k = "Num" + pad;   // with NumLock off it is End, Up and so on
  else if (/^[a-z]$/i.test(e.key)) k = e.key.toUpperCase();   // follows the keyboard layout, as the game does
  else if (/^Key[A-Z]$/.test(e.code)) k = e.code.slice(3);     // other alphabets
  else if (/^F([1-9]|1\d|2[0-4])$/.test(e.key)) k = e.key;
  else k = names.find((n) => n === (aliases[e.key] ?? e.key));
  return k ? (e.ctrlKey ? "Ctrl+" : "") + (e.shiftKey ? "Shift+" : "") + (e.altKey ? "Alt+" : "") + k : null;
}
