// Sharing menus: reading a menu file or an exported DLL, and matching its pictures
// and fonts to the ones already saved. The file is someone else's, so nothing in it is trusted.
import type { MenuItem, MenuPack, OpenCheck, OpenMode, OpenResult } from "../protocol";
import { plainName, usedFiles } from "./menuFiles";
import { fillLook } from "./menuLooks";
import { decodeWire } from "./num";

export const MAX_PACK = 32 * 1024 * 1024;
const MAGIC = "SEERPAK1";

const NOT_MENU = "That is not a menu file. Pick a .seermenu file, or a DLL exported from Seer.";
const NO_MENU = "That DLL has no Seer menu inside. Only a DLL exported from Seer can be opened.";
const TOO_LARGE = "That menu is too large to open. The limit is 32 MB.";
export const DAMAGED = "That file is damaged, so it cannot be opened. Ask for a new copy.";
const NEWER = "This menu was made with a newer Seer. Update Seer to open it.";

const isObject = (v: unknown): v is Record<string, unknown> => !!v && typeof v === "object" && !Array.isArray(v);
const arr = (v: unknown): unknown[] => (Array.isArray(v) ? v : []);

/** Only slices are read from a DLL: its first 2 bytes, its last 16 and the pack. */
export async function readPack(file: Blob): Promise<{ pack: MenuPack; files: Record<string, string> }> {
  const dll = (await file.slice(0, 2).text()) === "MZ";
  let body = file;
  if (dll) {
    const tail = new Uint8Array(await file.slice(Math.max(0, file.size - 16)).arrayBuffer());
    if (tail.length !== 16 || new TextDecoder().decode(tail.subarray(8)) !== MAGIC) throw new Error(NO_MENU);
    const length = new DataView(tail.buffer).getBigUint64(0, true);
    if (length > BigInt(MAX_PACK)) throw new Error(TOO_LARGE);
    const start = file.size - 16 - Number(length);
    if (length === 0n || start < 0) throw new Error(DAMAGED);
    body = file.slice(start, file.size - 16);
  }
  if (body.size > MAX_PACK) throw new Error(TOO_LARGE);
  let text = "", value: unknown;
  try {
    text = new TextDecoder("utf-8", { fatal: true }).decode(await body.arrayBuffer());
    value = decodeWire(text, true);
  } catch {
    throw new Error(dll || text.trimStart().startsWith("{") ? DAMAGED : NOT_MENU);
  }
  if (!isObject(value) || typeof value.format !== "number" || (value.kind !== undefined && value.kind !== "menu")) throw new Error(dll ? DAMAGED : NOT_MENU);
  if (value.format > 1) throw new Error(NEWER);
  const { files = {}, ...pack } = value;
  if (value.format !== 1 || !isObject(pack.menu) || (pack.features !== undefined && !Array.isArray(pack.features))
    || !isObject(files) || Object.values(files).some((d) => typeof d !== "string")) throw new Error(DAMAGED);
  return { pack: pack as unknown as MenuPack, files: files as Record<string, string> };
}

/** The pictures and fonts that opening would bring: the look's, the pages' icons, or both. */
export function packFileNames(pack: MenuPack, look: boolean, pages: boolean): string[] {
  const icons = pages ? arr(pack.menu.tabs).map((t) => ({ icon: isObject(t) && typeof t.icon === "string" ? t.icon : "" })) : [];
  return usedFiles(look && pack.menu.look ? fillLook(pack.menu.look) : undefined, icons);
}

/**
 * Which of the pack's files to upload and under what name. Same name and bytes as a
 * saved one is reused; same name with other bytes gets a free name. Windows ignores case.
 */
export async function planFiles(names: string[], files: Record<string, string>, saved: string[], read: (name: string) => Promise<string>) {
  const map: Record<string, string> = {};
  const upload: { name: string; data: string }[] = [];
  const same = (a: string, b: string) => a.toLowerCase() === b.toLowerCase();
  for (const old of names) {
    const ext = /\.(png|jpe?g|ttf|otf)$/i.exec(old)?.[1];
    if (!ext || !Object.hasOwn(files, old)) continue;
    const data = files[old];
    const base = /^[A-Za-z0-9_-][A-Za-z0-9 _.-]{0,79}$/.test(old) ? old : plainName(old, ext);
    for (let n = 1; ; n++) {
      const name = n === 1 ? base : `${base.slice(0, -ext.length - 1).slice(0, 70)}-${n}.${ext}`;
      const queued = upload.find((u) => same(u.name, name));
      const mine = queued ? undefined : saved.find((s) => same(s, name));
      if (queued && queued.data !== data) continue;
      if (mine && (await read(mine)) !== data) continue;
      map[old] = queued?.name ?? mine ?? name;
      if (!queued && !mine) upload.push({ name, data });
      break;
    }
  }
  return { map, upload };
}

export function fromBase64(data: string): Uint8Array {
  try {
    const s = atob(data);
    const out = new Uint8Array(s.length);
    for (let i = 0; i < s.length; i++) out[i] = s.charCodeAt(i);
    return out;
  } catch {
    throw new Error(DAMAGED);
  }
}

const KINDS: Record<string, string> = {
  toggle: "switches a value on and off", freeze: "holds a value", set: "changes a value", scale: "multiplies a value",
  clamp: "keeps a value in a range", patch: "changes game code", call: "runs a game function",
};
export const kindWords = (kind: string) => (Object.hasOwn(KINDS, kind) ? KINDS[kind] : "something this Seer does not know");

/** A menu nobody has worked on yet: nothing in it, or only the starting "All features" page. */
export const untouched = (tabs: { items: MenuItem[] }[]) =>
  tabs.every((t) => !t.items.length) || (tabs.length === 1 && tabs[0].items.every((i) => i.type === "all-features"));

export function reviewState(check: OpenCheck, tabs: { items: MenuItem[] }[]) {
  const mode: OpenMode = !check.sameGame ? "look" : !check.room || untouched(tabs) ? "replace" : "add";
  return {
    mode,
    onlyLook: !check.sameGame,
    canOpen: check.sameGame || check.hasLook,
    addBlocked: check.room ? "" : "A menu holds 12 pages at most, and adding these would go over that.",
    code: check.sameGame && check.features.some((f) => f.code && !f.problem),
  };
}

/** The features the opened pages show, for counting how many work right now. */
export function openedIds(result: OpenResult, mode: OpenMode, pagesBefore: number): string[] {
  if (mode === "look") return [];
  const pages = result.layout.tabs.slice(mode === "add" ? pagesBefore : 0);
  return [...new Set([...result.ids, ...pages.flatMap((t) => t.items.flatMap((i) => (i.type === "feature" && i.id ? [i.id] : [])))])];
}

/** "1.4.2.0 pe-6578A1F0 code-A2E76667" without the parts only Seer needs. */
export const plainBuild = (build: string) => build.replace(/ ?\b(pe|code)-[0-9a-f]+/gi, "").trim();

export const count = (n: number, word: string) => `${n} ${word}${n === 1 ? "" : "s"}`;

export function readyText(ready: number, total: number) {
  if (ready === total) return total === 1 ? "It is ready right now." : `All ${total} are ready right now.`;
  return `${ready} of ${total} ${ready === 1 ? "is" : "are"} ready right now. Many only work once you have loaded into the game (a level or a save), not on the main menu. Open Features to see why one is not ready.`;
}

export function menuFileName(title: string) {
  const stem = title.replace(/[\u0000-\u001f<>:"/\\|?*]+/g, " ").replace(/\s+/g, " ").slice(0, 60).replace(/^[ .]+|[ .]+$/g, "");
  return `${stem || "menu"}.seermenu`;
}
