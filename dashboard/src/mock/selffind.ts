// Mock answers for the self-finding ops: game info, search, discover, the value
// scanner, the in-game menu and the dumper. Kept apart from backend.ts so the
// shapes are easy to compare with runtime/src/self/*.cpp.
import { fillLook } from "../lib/menuLooks";
import type { FeatureDef, FeatureView, GameHistory, Json, MenuTab, DumpChanges } from "../protocol";
import type { MockEngine } from "./engines";
import { sim } from "./engines";
import * as M from "./memory";
import { resolve } from "../lib/menu";
import { ShareMock } from "./share";

type Args = Record<string, Json>;
type Emit = (event: string, data: unknown) => void;

// Which situation the mock pretends to be in. In a browser: ?history=new and ?menu=1.
export interface MockOptions { history?: GameHistory["state"]; mainMenu?: boolean; engine?: string; changes?: DumpChanges["state"]; failed?: boolean }

function fromUrl(): MockOptions {
  const q = new URLSearchParams(globalThis.location?.search ?? "");
  return {
    history: (q.get("history") as GameHistory["state"] | null) ?? undefined, mainMenu: q.has("menu"),
    engine: q.get("engine") ?? undefined, changes: (q.get("changes") as DumpChanges["state"] | null) ?? undefined, failed: q.has("failed"),
  };
}

interface Hooks {
  options?: MockOptions;
  emit: Emit;
  engines: Record<string, MockEngine>;
  features: () => FeatureView[];
  defs: () => FeatureDef[];
  act: (a: Args) => void;
  input: (a: Args) => void;
  reset: () => void;
  add: (def: FeatureDef) => string;
  remove: (ids: string[]) => void;
  settings: () => { keyDashboard: string; hint: boolean; keyHint: string };
  log: (level: "info" | "warn" | "error", tag: string, text: string) => void;
}

const categories: { id: string; label: string; hint: string }[] = [
  { id: "health", label: "Health", hint: "Freeze it to stop taking damage" },
  { id: "stamina", label: "Stamina and energy", hint: "Freeze it to never get tired" },
  { id: "speed", label: "Movement speed", hint: "Raise it to move faster" },
  { id: "jump", label: "Jumping", hint: "Raise it to jump higher" },
  { id: "money", label: "Money", hint: "Set it to what you want" },
  { id: "damage", label: "Damage", hint: "Scale it to hit harder" },
  { id: "cheats", label: "Built-in cheats and debug", hint: "Developers often leave these in" },
  { id: "time", label: "Time of day", hint: "Change the time or stop it" },
];

export class SelfFind {
  private files = new Map<string, string>();   // name -> base64
  private parts: string[] = [];
  private scan = { busy: false, progress: 0, round: 0, type: "int32", message: "", tooMany: false, hits: [] as { addr: number; last: number; real: boolean }[] };
  private layout: Args = {
    version: 1, title: "Mod menu", hotkey: "Insert", accent: "", width: 380, renderer: "auto", enabled: false,
    // One of every row and control, so the menu can be checked without a game.
    tabs: [{ name: "Main", items: [
      { type: "header", text: "Cheats" },
      { type: "feature", id: "infinite-health-1", help: "You cannot die while this is on." },
      { type: "separator" },
      { type: "subtab", text: "Player" },
      { type: "section", text: "Movement", folded: false },
      { type: "feature", id: "stamina-boost-3", style: "stepper" },
      { type: "feature", id: "god-mode", help: "Takes no damage." },
      { type: "section", text: "World", folded: true },
      { type: "feature", id: "difficulty", style: "dropdown" },
      { type: "text", text: "Change this on the title screen." },
      { type: "subtab", text: "Items" },
      { type: "feature", id: "gold-2", style: "number" },
      { type: "feature", id: "big-score", style: "number" },
      { type: "feature", id: "give-item" },
      { type: "feature", id: "hide-hud-5", style: "button" },
      { type: "reset", text: "Reset to defaults" },
    ] }, { name: "Self-found", items: [{ type: "all-features" }] }],
  };
  private visible = false;
  private claimed = "";
  private dump: Args = { busy: false, files: [], notes: [], errors: [], folder: "C:\\Games\\Mock\\dump", step: "" };

  private history: GameHistory["state"];
  private mainMenu: boolean;
  private engine: string;
  private changes: DumpChanges["state"];
  private failed: boolean;

  constructor(private h: Hooks) {
    const o = h.options ?? fromUrl();
    this.history = o.history ?? "changed";
    this.mainMenu = !!o.mainMenu;
    this.engine = o.engine && o.engine in engineNames ? o.engine : "unity-mono";
    this.changes = o.changes ?? "changed";
    this.failed = !!o.failed;
  }

  handle(op: string, a: Args): unknown | undefined {
    switch (op) {
      case "game.info": return this.gameInfo();
      case "game.forget": this.history = "new"; return { ok: true };
      case "ref.read": {
        const r = (a.ref ?? {}) as Args;
        return { value: this.h.engines[String(r.engine ?? "native")]?.read(r) ?? null };
      }
      case "ref.write": {
        const r = (a.ref ?? {}) as Args;
        const e = this.h.engines[String(r.engine ?? "native")];
        if (!e || !e.write(r, a.value ?? null)) throw new Error("the game did not take that value");
        return { value: e.read(r) };
      }
      case "ref.call": {
        const r = (a.ref ?? {}) as Args;
        const args = (a.args as Json[]) ?? [];
        this.h.log("info", "Explorer", `Called ${r.method}(${args.map((x) => JSON.stringify(x)).join(", ")})`);
        if (r.method === "AddGold") return { result: (sim.gold += Number(args[0])) };
        return { result: null };
      }
      case "ref.many": {
        const refs = (a.refs as Args[]) ?? [];
        return { values: refs.map((r) => this.h.engines[String(r.engine ?? "native")]?.read(r) ?? null) };
      }
      case "explorer.locate": return this.locate(a);
      case "explorer.search": return this.search(a);
      case "discover": return this.discover(a);
      case "scan.first": return this.first(a);
      case "scan.next": return this.next(a);
      case "scan.status": return this.status();
      case "scan.results": return this.results(a);
      case "scan.reset":
        if (this.scan.busy) throw new Error("wait for the scan to finish");
        this.scan = { ...this.scan, round: 0, hits: [], message: "", progress: 0, tooMany: false };
        return this.status();
      case "export.info": return { leftOut: ["Coins (this run)"], file: "version.dll", game: "Mock Game (all engines)", exe: "ExampleGame.exe", features: this.h.features().length, title: this.layout.title, hotkey: this.layout.hotkey, renderer: this.layout.renderer ?? "auto", credit: "Made with Seer" };
      case "menu.get": return { layout: this.filled(), status: this.menuStatus(), hint: this.hint(), undo: this.share.undoInfo() };
      case "share.get": return this.share.get(a);
      case "menu.open.check": return this.share.check(a);
      case "menu.open": { const r = this.share.open(a); this.h.emit("menu", { revision: Date.now() }); return { ...r, layout: this.filled() }; }
      case "menu.open.undo": this.share.revert(); this.h.emit("menu", { revision: Date.now() }); return { layout: this.filled() };
      case "menu.set": {
        const l = (a.layout ?? {}) as Args;
        this.layout = { ...this.layout, ...l, ...(l.look ? { look: fillLook(l.look) as unknown as Args } : {}), enabled: a.send ? true : (l.enabled ?? this.layout.enabled) };
        if (!this.layout.enabled) this.visible = false;
        if (a.send) {
          this.visible = true;
          this.h.log("info", "Menu", `Menu sent to the game. ${this.layout.hotkey} shows or hides it.`);
        }
        this.h.emit("menu", { revision: Date.now() });
        return { layout: this.filled(), status: this.menuStatus(), problems: [] };
      }
      case "menu.status": return { status: this.menuStatus(), hint: this.hint() };
      case "menu.resolved": return { menu: this.resolved(), revision: Date.now() };
      case "menu.act":
        if (a.op === "close") this.visible = false;
        else if (a.op === "input") this.h.input(a);
        else if (a.op === "reset") this.h.reset();
        else if (a.op !== "typing" && a.op !== "place") this.h.act(a);   // the mock has no hotkeys to hold back
        return { ok: true };
      case "menu.files": return { files: this.savedFiles(), gameFonts: ["Data/Fonts/GameSans.ttf"] };
      case "menu.file.get": {
        const data = this.files.get(String(a.name));
        if (!data) throw new Error("that file is not there anymore");
        return { data };
      }
      case "menu.file.add": {
        const part = Number(a.part ?? 0), parts = Number(a.parts ?? 1);
        if (!/^[A-Za-z0-9_-][A-Za-z0-9 _.-]{0,79}$/.test(String(a.name)) || !/\.(png|jpe?g|ttf|otf)$/i.test(String(a.name)))
          throw new Error("Use a PNG, JPG, TTF or OTF file with a plain name (letters, numbers, spaces, dots and dashes).");
        if (part === 0) this.parts = [];
        if (part !== this.parts.length) throw new Error("The upload was interrupted. Try again.");
        this.parts.push(atob(String(a.data)));
        if (part + 1 === parts) this.files.set(String(a.name), btoa(this.parts.join("")));
        return { done: part + 1 === parts, files: this.savedFiles() };
      }
      case "menu.file.remove":
        this.files.delete(String(a.name));
        return { files: this.savedFiles() };
      case "menu.visible":
        this.visible = a.visible !== false;
        return this.menuStatus();
      case "dump.run": return this.runDump(a);
      case "dump.status": return this.dump;
      case "dump.open": return { ok: true };
      default: return undefined;
    }
  }

  private gameInfo() {
    return {
      display: "Mock Game (all engines)", id: "mock", listed: true, universal: false, exe: "ExampleGame.exe", folder: "C:\\Games\\Mock",
      product: "Example Game", company: "Mock Studio", version: "1.4.2.0", build: "1.4.2.0 pe-6578A1F0",
      engine: this.engine, engineName: engineNames[this.engine], engineVersion: "2022.3.21f1", scripting: "Mono (C#)",
      graphics: "dx11", graphicsName: "DirectX 11", graphicsConfirmed: true, arch: "x64",
      history: {
        state: this.history, firstSeen: "2026-12-01T18:30:00Z", lastSeen: "2026-12-20T21:05:00Z", launches: this.history === "new" ? 1 : 6,
        changes: this.history !== "changed" ? [] : [
          { what: "version", label: "Version", from: "1.4.1.0", to: "1.4.2.0" },
          { what: "file", label: "Assembly-CSharp.dll", from: "", to: "" },
        ],
      },
    };
  }

  // ---- search ----
  private search(a: Args) {
    const q = String(a.query ?? "").trim().toLowerCase();
    if (q.length < 2) throw new Error("type at least 2 letters");
    const engine = String(a.engine ?? "unity");
    const e = this.h.engines[engine];
    const results: Args[] = [];
    if (!e) return { results, query: q };
    // Objects: walk the mock tree.
    const walk = (parent: string, path: string, depth: number) => {
      if (depth > 6 || results.length > 60) return;
      for (const n of e.tree(parent, "")) {
        const p = path ? `${path}/${n.name}` : n.name;
        if (n.name.toLowerCase().includes(q)) results.push({ group: "object", id: n.id, title: n.name, subtitle: p, kind: n.kind });
        if (n.children > 0) walk(n.id, p, depth + 1);
      }
    };
    walk("", "", 0);
    for (const c of e.classes("")) {
      if (c.name.toLowerCase().includes(q)) results.push({ group: "class", id: c.id, title: c.name, subtitle: [c.ns, c.assembly].filter(Boolean).join(" in "), kind: "class" });
      const info = e.classInfo(c.id) as { fields?: { name: string; type: string }[]; methods?: { name: string }[] } | null;
      for (const f of info?.fields ?? []) if (f.name.toLowerCase().includes(q)) results.push({ group: "member", id: c.id, member: f.name, title: `${c.name}.${f.name}`, subtitle: f.type, kind: "field" });
      for (const m of info?.methods ?? []) if (m.name.toLowerCase().includes(q)) results.push({ group: "member", id: c.id, member: m.name, title: `${c.name}.${m.name}`, subtitle: "method", kind: "method" });
    }
    return { results: results.slice(0, 200), query: q };
  }

  // A class member opens on its live object when there is one.
  private locate(a: Args) {
    const id = String(a.id ?? "");
    const e = this.h.engines[String(a.engine ?? "unity")];
    if (!e) return { id, name: String(a.member ?? ""), live: false };
    const cls = id.replace(/^t:/, "").split(",")[0].split(".").pop() ?? "";
    const objs = (e as unknown as { objs?: Map<string, { id: string; title: string; type: string }> }).objs;
    for (const o of objs?.values() ?? []) {
      if (o.type === cls || o.type.endsWith("." + cls)) return { id: o.id, name: `${o.title} (${cls})`, live: true };
    }
    return { id, name: cls, live: false, note: `There is no live ${cls} right now, so this shows the class.` };
  }

  // ---- discover ----
  private discover(a: Args) {
    const engine = String(a.engine ?? "unity");
    if (engine === "native") return { categories: [], scanned: 0, note: "This game has no class names to go on. Use Find a value instead." };
    const item = (category: string, owner: string, member: string, type: string, ref: Args, value: Json, score: number, action = false) => ({
      category, label: plain(member), owner, member, kind: action ? "method" : "field", type, action, score, ref: { engine: "unity", ...ref }, value, live: value != null,
      usable: true, reason: "", target: owner, params: [] as Json[],
    });
    const run = (owner: string, member: string, score: number, ...params: { name: string; type: string; kind: string; choices?: { name: string; value: Json }[] }[]) =>
      ({ ...item("cheats", owner, member, "action", { class: owner, method: member, params: params.length, instance: "first" }, null, score, true), params });
    const not = (owner: string, member: string, type: string, reason: string, score: number, action = false) =>
      ({ ...item("cheats", owner, member, type, { class: owner, [action ? "method" : "field"]: member }, null, score, action), usable: false, reason, live: false });
    const unusable = [
      not("Boss", "health", "Single", "No live object. Load into the world and press Look again.", 64),
      not("PlayerHealth", "deathCount", "Int32", "Read-only.", 48),
      not("PlayerMovement", "Teleport", "action", "Needs a value Seer cannot supply: Vector3.", 45, true),
      not("DebugMenu", "ToggleFly", "action", "Seer has not found how to call functions in this game.", 40, true),
    ];
    const items: Record<string, Args[]> = {
      health: [
        item("health", "PlayerHealth", "currentHealth", "Single", { class: "PlayerHealth", field: "currentHealth", instance: "first" }, sim.unityHealth, 92),
        item("health", "PlayerHealth", "maxHealth", "Single", { class: "PlayerHealth", field: "maxHealth", instance: "first" }, sim.unityMax, 85),
        item("health", "PlayerHealth", "regenRate", "Single", { class: "PlayerHealth", field: "regenRate", instance: "first" }, 1.5, 60),
        item("health", "EnemyAI", "health", "Single", { class: "EnemyAI", field: "health", instance: "first" }, 40, 31),
      ],
      speed: [
        item("speed", "PlayerMovement", "walkSpeed", "Single", { class: "PlayerMovement", field: "walkSpeed", instance: "first" }, 4.5, 88),
        item("speed", "PlayerMovement", "sprintMultiplier", "Single", { class: "PlayerMovement", field: "sprintMultiplier", instance: "first" }, 1.6, 74),
      ],
      jump: [item("jump", "PlayerMovement", "jumpHeight", "Single", { class: "PlayerMovement", field: "jumpHeight", instance: "first" }, 1.2, 86)],
      money: [
        item("money", "Wallet", "Gold", "Int32", { ns: "Game.Economy", class: "Wallet", property: "Gold", instance: "first" }, sim.gold, 95),
        item("money", "Wallet", "lifetimeEarned", "Int32", { ns: "Game.Economy", class: "Wallet", field: "lifetimeEarned", instance: "first" }, 12840, 52),
      ],
      damage: [item("damage", "EnemyAI", "damage", "Single", { class: "EnemyAI", field: "damage", instance: "first" }, 8, 40)],
      cheats: [
        item("cheats", "PlayerHealth", "isInvincible", "Boolean", { class: "PlayerHealth", field: "isInvincible", instance: "first" }, false, 90),
        { ...run("PlayerHealth", "SetInvincible", 70, { name: "on", type: "Boolean", kind: "bool" }), argType: "bool" },
        run("Wallet", "AddGold", 68, { name: "amount", type: "Int32", kind: "number" }),
        run("Inventory", "GiveItem", 66, { name: "itemName", type: "String", kind: "string" },
          { name: "rarity", type: "Rarity", kind: "enum", choices: [{ name: "Common", value: 0 }, { name: "Rare", value: 1 }, { name: "Epic", value: 2 }] }),
        run("PlayerHealth", "Kill", 55),
      ],
      time: [item("time", "GameManager", "timeScale", "Single", { class: "GameManager", field: "timeScale", instance: "first" }, 1, 70)],
      stamina: [],
    };
    return {
      engine,
      scanned: 214,
      categories: categories.map((c) => ({ ...c, items: this.mainMenu ? [] : (items[c.id] ?? []) })),
      // Nothing is live on a main menu, so every row waits for the world.
      unusable: this.mainMenu ? [...unusable, ...items.health.map((i) => ({ ...i, usable: false, live: false, value: null, reason: unusable[0].reason }))] : unusable,
    };
  }

  // ---- value scanner ----
  private status() {
    const s = this.scan;
    return { busy: s.busy, progress: s.progress, count: s.hits.length, round: s.round, type: s.type, message: s.message, tooMany: s.tooMany };
  }

  // The real value: the native mock player's health (float) or ammo (int32).
  private realAddr(type: string) {
    return type === "float" ? M.PLAYER + 0x10 : M.PLAYER + 0x18;
  }

  private run(work: () => void) {
    if (this.scan.busy) throw new Error("a scan is already running");
    this.scan.busy = true;
    this.scan.progress = 0;
    let p = 0;
    const tick = setInterval(() => {
      p += 20;
      this.scan.progress = Math.min(p, 100);
      this.h.emit("scan", { busy: true, progress: this.scan.progress });
      if (p >= 100) {
        clearInterval(tick);
        work();
        this.scan.busy = false;
        this.h.emit("scan", this.status());
      }
    }, 120);
    return this.status();
  }

  private first(a: Args) {
    const type = String(a.type ?? "int32");
    const want = Number(a.value);
    if (!a.unknown && Number.isNaN(want)) throw new Error("type the value you see in game");
    return this.run(() => {
      const real = this.realAddr(type);
      const cur = Number(M.readValue(real, type));
      const hits: { addr: number; last: number; real: boolean }[] = [];
      const n = a.unknown ? 2_000_000 : 4813;
      for (let i = 0; i < Math.min(n, 5000); i++) hits.push({ addr: M.HEAP_BASE + 0x40000 + i * 0x34, last: want, real: false });
      if (a.unknown || Math.abs(cur - want) < (type === "float" ? 0.5 : 0.0001)) hits.splice(1717, 0, { addr: real, last: cur, real: true });
      this.scan = { ...this.scan, type, round: 1, hits, tooMany: !!a.unknown, message: a.unknown ? "Stopped at 2000000 results. Change the value in game and scan again to narrow it down." : `Found ${hits.length} places.` };
    });
  }

  private next(a: Args) {
    if (this.scan.round === 0) throw new Error("start with a first scan");
    const mode = String(a.mode ?? "exact");
    const want = Number(a.value);
    return this.run(() => {
      const keepFake = Math.floor(this.scan.hits.filter((x) => !x.real).length / 11);
      const real = this.scan.hits.find((x) => x.real);
      const out: { addr: number; last: number; real: boolean }[] = this.scan.hits.filter((x) => !x.real).slice(0, keepFake);
      if (real) {
        const cur = Number(M.readValue(real.addr, this.scan.type));
        const ok = mode === "exact" ? Math.abs(cur - want) < (this.scan.type === "float" ? 0.5 : 0.0001)
          : mode === "changed" ? cur !== real.last : mode === "unchanged" ? cur === real.last : mode === "increased" ? cur > real.last : cur < real.last;
        if (ok) out.push({ addr: real.addr, last: cur, real: true });
      }
      const n = out.length;
      this.scan = { ...this.scan, hits: out, round: this.scan.round + 1, tooMany: false,
        message: n === 0 ? "Nothing left. The value may be stored in a different type, or it moved. Start a new scan." : n <= 10 ? `${n} left. Try changing each one to see which is the real one.` : `${n} left. Change the value in game and scan again.` };
    });
  }

  private results(a: Args) {
    const off = Number(a.offset ?? 0), lim = Math.min(Number(a.limit ?? 100), 500);
    const rows = this.scan.hits.slice(off, off + lim).map((h) => {
      const v = h.real ? Number(M.readValue(h.addr, this.scan.type)) : h.last;
      const inExe = h.addr >= M.EXE_BASE && h.addr < M.EXE_BASE + M.EXE_SIZE;
      return { address: M.hex(h.addr), value: v, previous: h.last, live: true, static: inExe, module: inExe ? `ExampleGame.exe+${M.hex(h.addr - M.EXE_BASE)}` : "" };
    });
    return { total: this.scan.hits.length, offset: off, rows, type: this.scan.type };
  }

  // ---- menu ----
  // A menu saved without a look gets the runtime's defaults, which are the Compact layout.
  private share = new ShareMock({
    layout: () => this.layout as unknown as Record<string, unknown>,
    setLayout: (l) => { this.layout = l as Args; },
    files: this.files,
    defs: () => this.h.defs(),
    add: (d) => this.h.add(d),
    remove: (ids) => this.h.remove(ids),
    dashboardKeys: () => { const s = this.h.settings(); return [s.keyDashboard, s.keyHint]; },
  });

  private filled() {
    return { ...this.layout, look: fillLook(this.layout.look) };
  }

  private savedFiles() {
    return [...this.files].map(([name, data]) => ({ name, size: atob(data).length, kind: /\.(ttf|otf)$/i.test(name) ? "font" : "image" }));
  }

  private resolved() {
    const feats = this.h.features(), defs = this.h.defs();
    const tabs = (this.layout.tabs as unknown as MenuTab[]).map((t) => ({ name: t.name, icon: t.icon ?? "", items: resolve(t.items, feats, defs) }));
    return {
      title: this.layout.title, hotkey: this.layout.hotkey, accent: this.layout.accent || "#FE0F24", width: this.layout.width,
      look: fillLook(this.layout.look), place: { x: -1, y: -1, scale: 1 }, tabs,
    };
  }

  private menuStatus() {
    const r = this.claimed ? "in-tab" : this.layout.renderer === "off" ? "none" : this.layout.renderer === "unity" ? "unity" : "imgui";
    return {
      renderer: r, rendererName: r === "imgui" ? "Seer's own look on DirectX 11" : r === "unity" ? "Unity IMGUI (simpler look)" : r === "in-tab" ? `Inside ${this.claimed}` : "None",
      available: r !== "none", reason: r === "none" ? "turned off in the Menu Builder" : "", graphics: "dx11", overlayBuilt: true,
      enabled: this.layout.enabled, visible: this.visible, hotkey: this.layout.hotkey, claimed: this.claimed,
      alternative: r === "none" ? "Use the pop-out menu window from the dashboard, and give features hotkeys so they work in game." : "",
    };
  }

  private hint() {
    const s = this.h.settings();
    return { visible: s.hint, key: s.keyDashboard, hideKey: s.keyHint, text: `${s.keyDashboard} opens the web dashboard - Ready`, tip: `${s.keyHint} hides this`, state: "ready", color: "#3FB950" };
  }

  // ---- dumper ----
  private runDump(a: Args) {
    if (this.dump.busy) throw new Error("a dump is already running");
    // The older request named whole parts.
    const parts = (a.parts as string[] | undefined) ?? ["engine", "metadata", "native"];
    const formats = (a.formats as string[] | undefined) ?? parts.flatMap((p) => (p === "engine" ? ["code", "ida", "sdk", "offsets", "usmap"] : [p]));
    const done = dumpResult(this.engine, formats, this.changes, this.failed);
    const steps = ["Game info", ...(formats.some((f) => f !== "native" && f !== "metadata") ? [`Dumping ${engineNames[this.engine]}`] : []),
      ...(formats.includes("native") ? ["Native dump", "Finding C++ classes (RTTI)", "Collecting strings", "Building an offsets scaffold"] : [])];
    this.dump = { ...this.dump, busy: true, step: steps[0] };
    let i = 0;
    const tick = setInterval(() => {
      i++;
      if (i < steps.length) {
        this.dump.step = steps[i];
        this.h.emit("dump", { busy: true, step: steps[i] });
        return;
      }
      clearInterval(tick);
      this.dump = { busy: false, step: "", folder: "C:\\Games\\Mock\\dump", ...done, changes: done.changes as unknown as Json, when: new Date().toISOString().slice(0, 19) };
      this.h.log("info", "Dump", `Dump finished: ${done.files.length} files in C:\\Games\\Mock\\dump`);
      this.h.emit("dump", this.dump);
    }, 350);
    return this.dump;
  }
}

const engineNames: Record<string, string> = {
  "unity-mono": "Unity (Mono)", "unity-il2cpp": "Unity (IL2CPP)", ue3: "Unreal Engine 3", ue4: "Unreal Engine 4", ue5: "Unreal Engine 5",
  godot: "Godot", dotnet: ".NET", native: "Native",
};

// What a finished dump reports, for one engine and the formats asked for.
export function dumpResult(engine: string, formats: string[], state: DumpChanges["state"], failed = false) {
  const ue = engine.startsWith("ue");
  const folder = ue ? "unreal" : engine === "unity-il2cpp" ? "il2cpp" : engine === "unity-mono" ? "mono" : engine;
  const managed = ["mono", "il2cpp", "dotnet"].includes(folder);
  const has = (f: string) => formats.includes(f);
  const typed = engine !== "native" && formats.some((f) => f !== "native" && f !== "metadata");
  const files = ["game.json"];
  const errors: string[] = [];
  const add = (...names: string[]) => files.push(...names.map((n) => `${folder}/${n}`));
  if (typed) {
    add("types.jsonl", "changes.txt");
    if (folder === "mono" || folder === "dotnet") add("assemblies.txt");
    if (ue) add("objects.txt", "enums.txt", "facts.json");
    if (folder === "godot") files.push("classes.txt");
    if (has("code") && managed) add("dump.cs");
    if (has("code") && folder === "il2cpp") add("methods.csv");
    if (has("ida") && folder === "il2cpp") add("il2cpp.h", "script.json", "stringliteral.json");
    if (has("ida") && ue) add("script.json", "names.idc", "names.py");
    if (has("sdk") && ue) add("sdk/Engine.hpp", "sdk/CoreUObject.hpp", "example.cpp");
    if (has("offsets") && ue) add("offsets.json", "offsets.hpp", "functions.csv");
    if (has("usmap") && ue) {
      if (failed) errors.push("Could not write unreal/mappings.usmap. The disk may be full.");
      else add("mappings.usmap");
    }
  }
  if (has("metadata") && folder === "il2cpp") add("global-metadata.dat", "metadata.txt");
  if (has("native")) files.push("native/modules.txt", "native/exports/ExampleGame.exe.txt", "native/rtti_classes.txt", "native/classes.hpp", "native/strings.txt", "native/offsets_scaffold.json");
  files.push("README.txt");
  if (failed && !errors.length && typed) errors.push(`Could not write ${folder}/types.jsonl. The disk may be full.`);
  const notes = [...(typed ? [`${engineNames[engine]}: 214 types.`] : []), ...(has("native") ? ["38 C++ classes with vtables", "5120 strings"] : [])];
  return { files, notes, errors, changes: typed ? [mockChanges(folder, engineNames[engine], state)] : [] };
}

export function mockChanges(folder: string, engine: string, state: DumpChanges["state"]): DumpChanges {
  const base = { folder, engine, state };
  if (state === "first") return { ...base, note: "This is the first version of this game Seer has a type list for, so there is nothing to compare yet." };
  if (state === "damaged") return { ...base, note: "The saved type list from the last version was damaged, so there is nothing to compare this time." };
  if (state === "unavailable") return { ...base, note: "The game reported no types, so nothing was compared." };
  if (state === "same") return { ...base, since: "1.4.1.0", note: "Nothing changed since version 1.4.1.0." };
  return {
    ...base, since: "1.4.1.0", total: 4, counts: { added: 1, removed: 1, moved: 1, changed: 1 },
    items: [
      { what: "moved", type: "PlayerHealth", member: "currentHealth", from: "0x30", to: "0x38", yours: "Infinite health" },
      { what: "changed", type: "Game.Economy.Wallet", member: "Gold", from: "int", to: "long", yours: "Gold" },
      { what: "added", type: "Game.Economy.Shop" },
      { what: "removed", type: "PlayerHealth", member: "armor" },
    ],
  };
}

// "m_maxHealth" -> "max health"
export function plain(name: string) {
  return name.replace(/^m_/, "").replace(/([a-z0-9])([A-Z])/g, "$1 $2").replace(/_/g, " ").toLowerCase().trim();
}
