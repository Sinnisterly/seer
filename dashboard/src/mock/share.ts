// The mock's side of sharing menus: share.get, menu.open.check, menu.open and its undo.
import { packScripts } from "../lib/scripts";
import type { FeatureDef, MenuItem, MenuTab, OpenCheck, OpenResult } from "../protocol";
import { usedFiles } from "../lib/menuFiles";
import { DEFAULT_LOOK, fillLook } from "../lib/menuLooks";

type Obj = Record<string, unknown>;

export interface ShareHost {
  layout: () => Obj;
  setLayout: (l: Obj) => void;
  files: Map<string, string>;
  defs: () => FeatureDef[];
  add: (def: FeatureDef) => string;
  remove: (ids: string[]) => void;
  dashboardKeys: () => string[];
}

const game = { id: "mock", display: "Mock Game (all engines)", engine: "unity", exes: ["ExampleGame.exe"], build: "1.4.2.0 pe-6578A1F0" };
const KINDS = ["toggle", "freeze", "set", "patch", "call", "scale", "clamp"];

const obj = (v: unknown) => (v && typeof v === "object" && !Array.isArray(v) ? v : {}) as Obj;
const list = (v: unknown): unknown[] => (Array.isArray(v) ? v : []);
const str = (v: unknown, max = 120) => (typeof v === "string" ? v.slice(0, max) : "");
const credits = (v: unknown) => list(v).map((f) => ({ title: str(obj(f).title, 64), by: str(obj(f).by, 40) })).slice(-8);

// Key order and missing values do not count as a change.
// Big whole numbers come back from a file as digits.
const stable = (v: unknown): string => JSON.stringify(v, (_, x) => (typeof x === "bigint" || (Number.isInteger(x) && !Number.isSafeInteger(x)) ? String(BigInt(x))
  : x && typeof x === "object" && !Array.isArray(x) ? Object.fromEntries(Object.entries(x).sort()) : x));
const identity = (d: Obj) => { const { id: _i, hotkey: _h, enabled: _e, name: _n, group: _g, description: _d, defaults: _f, ...rest } = d; return stable(rest); };

const pagesOf = (menu: Obj): MenuTab[] => list(menu.tabs).map((t) => ({
  name: str(obj(t).name, 32) || "Tab", icon: str(obj(t).icon, 90),
  items: list(obj(t).items).map(obj).map((i) => ({ ...i }) as unknown as MenuItem),
}));

export class ShareMock {
  private undo: null | { title: string; layout: Obj; ids: string[]; files: string[]; after: string } = null;

  constructor(private h: ShareHost) {}

  private snapshot(ids: string[]) {
    const { enabled: _e, renderer: _r, ...menu } = this.h.layout();
    return stable([menu, this.h.defs().filter((d) => ids.includes(d.id!)).map(({ defaults: _d, ...d }) => d)]);
  }

  undoInfo() {
    return this.undo && { title: this.undo.title, edited: this.snapshot(this.undo.ids) !== this.undo.after };
  }

  get(a: Obj) {
    const layout: Obj = { ...this.h.layout(), by: str(a.by, 40), note: str(a.note, 300) };
    this.h.setLayout(layout);
    const tabs = layout.tabs as MenuTab[];
    const all = tabs.some((t) => t.items.some((i) => i.type === "all-features"));
    const shown = new Set(tabs.flatMap((t) => t.items.map((i) => i.id)));
    const features = this.h.defs().filter((d) => all || shown.has(d.id)).map(({ defaults: _d, ...d }) => d);
    const { enabled: _e, ...menu } = layout;
    return {
      pack: { format: 1, kind: "menu", seer: "0.5.0-beta.1", made: new Date().toISOString(), game, menu: { ...menu, look: fillLook(layout.look) }, features, offsets: {} },
      files: usedFiles(fillLook(layout.look), tabs).filter((n) => this.h.files.has(n)),
    };
  }

  private read(a: Obj) {
    const pack = obj(a.pack);
    if (typeof pack.format !== "number" || !pack.menu) throw new Error("That is not a menu file.");
    if (pack.format > 1) throw new Error("This menu was made with a newer Seer. Update Seer to open it.");
    if (list(pack.features).length > 500) throw new Error("That menu has more than 500 features, so it cannot be opened.");
    return { pack, menu: obj(pack.menu), theirGame: obj(pack.game), features: list(pack.features).map(obj) };
  }

  private takenKeys() {
    return new Set([...this.h.defs().map((d) => d.hotkey), str(this.h.layout().hotkey), ...this.h.dashboardKeys()].filter(Boolean).map((k) => k!.toLowerCase()));
  }

  private problem(f: Obj) {
    if (!str(f.name)) return "it has no name";
    if (!KINDS.includes(f.kind as string)) return "this Seer does not know its kind";
    if (!f.target || typeof f.target !== "object") return "it does not say what to change";
    return "";
  }

  check(a: Obj): OpenCheck {
    const { pack, menu, theirGame, features } = this.read(a);
    const mine = new Set(this.h.defs().map((d) => identity(d as unknown as Obj))), keys = this.takenKeys();
    const pages = pagesOf(menu);
    return {
      title: str(menu.title, 64), by: str(menu.by, 40), note: str(menu.note, 300), from: credits(menu.from),
      made: str(pack.made, 40), seer: str(pack.seer, 40),
      game: { display: str(theirGame.display, 80), build: str(theirGame.build, 60) },
      sameGame: theirGame.id === game.id, sameBuild: theirGame.id === game.id && theirGame.build === game.build,
      thisGame: game.display, thisBuild: game.build,
      features: features.map((f) => {
        const hotkey = str(f.hotkey, 40), problem = this.problem(f), have = !problem && mine.has(identity(f));
        const hotkeyTaken = !!hotkey && keys.has(hotkey.toLowerCase());
        if (hotkey) keys.add(hotkey.toLowerCase());
        return {
          name: str(f.name, 120) || "(no name)", group: str(f.group, 60), kind: str(f.kind, 20), valueType: str(f.value_type, 20),
          hotkey, hotkeyTaken, have, code: f.kind === "patch" || f.kind === "call", problem,
        };
      }),
      pages: pages.map((p) => p.name),
      scripts: packScripts(menu),
      room: (this.h.layout().tabs as MenuTab[]).length + pages.length <= 12,
      hasLook: !!menu.look && stable(fillLook(menu.look)) !== stable(DEFAULT_LOOK),
      problems: [],
    };
  }

  open(a: Obj): OpenResult {
    const { theirGame, menu, features } = this.read(a);
    const mode = str(a.mode), layout = this.h.layout(), old = layout.tabs as MenuTab[];
    if (mode !== "add" && mode !== "replace" && mode !== "look") throw new Error("unknown way to open a menu");
    if (mode !== "look" && theirGame.id !== game.id) throw new Error("This menu was made for another game. Only its look can be used.");
    const pages = mode === "look" ? [] : pagesOf(menu);
    if (mode === "add" && old.length + pages.length > 12) throw new Error("A menu holds 12 pages at most.");
    const ids: string[] = [], remap = new Map<unknown, string>(), made: { id: string; name: string; group: string }[] = [];
    const skipped: OpenResult["skipped"] = [], clearedHotkeys: OpenResult["clearedHotkeys"] = [];
    const myOwn = this.h.defs().length > 0;
    let reused = 0;
    const keys = this.takenKeys();
    for (const f of mode === "look" ? [] : features) {
      const name = str(f.name, 120) || "(no name)", why = this.problem(f);
      if (why) { skipped.push({ name, why }); continue; }
      const same = this.h.defs().find((d) => identity(d as unknown as Obj) === identity(f));
      let id = same?.id;
      if (id) reused++;
      else {
        let hotkey = str(f.hotkey, 40);
        if (hotkey && keys.has(hotkey.toLowerCase())) { clearedHotkeys.push({ name, hotkey }); hotkey = ""; }
        if (hotkey) keys.add(hotkey.toLowerCase());
        id = this.h.add({ ...f, id: undefined, name, hotkey } as unknown as FeatureDef);
        ids.push(id);
      }
      remap.set(f.id, id);
      made.push({ id, name, group: str(f.group, 60) });
    }
    const files = obj(a.files) as Record<string, string>;
    const file = (n: string) => { const to = Object.hasOwn(files, n) ? files[n] : ""; return this.h.files.has(to) ? to : ""; };
    const names = new Set(mode === "add" ? old.map((t) => t.name) : []);
    for (const page of pages) {
      let name = page.name;
      for (let n = 2; names.has(name); n++) name = `${page.name} ${n}`;
      names.add(name);
      page.name = name;
      if (page.icon?.startsWith("file:")) page.icon = file(page.icon.slice(5)) ? `file:${file(page.icon.slice(5))}` : "";
      page.items = page.items.flatMap((i) => {
        if (i.type === "all-features" && (mode === "add" || myOwn)) {
          return [...new Set(made.map((m) => m.group))].flatMap((g) => [
            ...(g ? [{ type: "header" as const, text: g }] : []),
            ...made.filter((m) => m.group === g).map((m) => ({ type: "feature" as const, id: m.id })),
          ]);
        }
        return i.type === "feature" ? [{ ...i, id: remap.get(i.id) ?? "" }] : [i];
      });
    }
    const next: Obj = { ...layout };
    if (mode === "add") next.tabs = [...old, ...pages];
    if (mode === "replace") {
      for (const k of ["title", "hotkey", "width", "accent", "by", "note"]) if (menu[k] !== undefined) next[k] = menu[k];
      next.tabs = pages.length ? pages : old;
    }
    if (a.look && menu.look) {
      const look = fillLook(menu.look);
      look.logo = look.logo && file(look.logo);
      if (look.background.kind === "image") look.background.image = file(look.background.image);
      if (look.font.kind === "file") look.font.name = file(look.font.name);
      next.look = look;
    }
    if (mode !== "look") next.from = credits([...list(menu.from), { title: menu.title, by: menu.by }]);
    this.h.setLayout(next);
    this.undo = { title: str(menu.title, 64), layout, ids, files: list(a.added).map(String), after: this.snapshot(ids) };
    return { layout: next as unknown as OpenResult["layout"], ids, reused, skipped, clearedHotkeys, renamedOffsets: 0 };
  }

  revert() {
    const u = this.undo;
    if (!u) throw new Error("There is nothing to undo.");
    this.h.setLayout({ ...u.layout, enabled: this.h.layout().enabled });
    this.h.remove(u.ids);
    for (const f of u.files) this.h.files.delete(f);
    this.undo = null;
  }
}
