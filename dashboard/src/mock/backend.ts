// The mock game. Answers every request the real DLL answers, with fake data,
// and pushes the same events (log, watch, targets, features). Runs in the page
// (MockTransport) and in Node (mock-server/server.ts).
import type { FeatureDef, FeatureView, HookRow, Inspection, Json, LogLine, Reply, Request, Settings, Status, Target, TreeNode } from "../protocol";
import { makeGodot, makeUnity, makeUnreal, sim, type MockEngine } from "./engines";
import * as M from "./memory";
import { fromUrl, SelfFind, type MockOptions } from "./selffind";
import { Step6 } from "./step6";
import { Shape } from "./shape";
import { MockPieces } from "./pieces";
import { MockFields } from "./fields";
import type { TypeRef } from "../protocol";

type Emit = (event: string, data: unknown) => void;
type Args = Record<string, Json>;

const now = () => new Date().toTimeString().slice(0, 8) + "." + String(new Date().getMilliseconds()).padStart(3, "0");

interface StructDef { name: string; size: number; fields: { name: string; offset: number; type: string }[] }
const structs: StructDef[] = [
  { name: "Player", size: 0x30, fields: [{ name: "vtable", offset: 0, type: "ptr" }, { name: "health", offset: 0x10, type: "float" }, { name: "speed", offset: 0x14, type: "float" }, { name: "ammo", offset: 0x18, type: "int32" }, { name: "godMode", offset: 0x1c, type: "bool" }, { name: "name", offset: 0x20, type: "ptr" }] },
  { name: "World", size: 0x20, fields: [{ name: "vtable", offset: 0, type: "ptr" }, { name: "player", offset: 0x8, type: "ptr" }, { name: "level", offset: 0x10, type: "int32" }] },
];

function initialTargets(): Target[] {
  const exe = "ExampleGame.exe";
  const t = (name: string, section: string, status: Status, rva: number | null, via: string, reason = "", extra: Partial<Target> = {}): Target => ({
    name, section, module: section === "unity" ? "Assembly-CSharp" : exe, status, via, reason,
    ...(rva != null ? { address: M.hex(M.EXE_BASE + rva), rva: M.hex(rva) } : {}), candidates: [], ...extra,
  });
  return [
    t("Player.TakeDamage", "targets", "healed", 0x1480, "string_xref#1", "moved from 0x1010 to 0x1480", {
      seen: "0x1010",
      candidates: [{ rva: "0x1480", address: M.hex(M.EXE_BASE + 0x1480), votes: 2, sources: ["string_xref#1", "aob#2"], verified: true, strong: true, note: "" }],
    }),
    t("World.Instance", "targets", "ok", 0xc030, "aob#0", "", { seen: "0xC030" }),
    t("Hud.Draw", "targets", "broken", null, "", "no anchor found a match (sig#0, string_xref#1)"),
    t("Inventory.AddItem", "targets", "pending", null, "", "2 candidates, none strong. Pick one.", {
      seen: "0x2210",
      candidates: [
        { rva: "0x2290", address: M.hex(M.EXE_BASE + 0x2290), votes: 1, sources: ["aob#0"], verified: false, strong: false, note: "" },
        { rva: "0x2AF0", address: M.hex(M.EXE_BASE + 0x2af0), votes: 1, sources: ["string_xref#1"], verified: true, strong: false, note: "" },
      ],
    }),
    t("Player.Health", "rvas", "ok", 0xc030, "rva", "", { extra: { module: exe, from: "World.Instance", rva: "0x0", chain: ["0x8", "0x10"], type: "float" } }),
    t("Player.Speed", "rvas", "ok", 0xc030, "rva", "", { extra: { module: exe, from: "World.Instance", rva: "0x0", chain: ["0x8", "0x14"], type: "float" } }),
    t("Player.Gold", "unity", "healed", null, "closest name", "renamed: Coins -> Gold", { candidates: [{ rva: "0x0", address: "0x0", votes: 1, sources: ["closest name"], verified: false, strong: true, note: "renamed: Coins -> Gold", named: true }], extra: { kind: "property", type: "Int32", class: "Game.Economy.Wallet", entry: { assembly: "Assembly-CSharp", ns: "Game.Economy", class: "Wallet", property: "Gold", type: "Int32" } } }),
    t("Player.UnityHealth", "unity", "ok", null, "reflection", "", { extra: { kind: "field", type: "Single", class: "PlayerHealth", entry: { assembly: "Assembly-CSharp", ns: "", class: "PlayerHealth", field: "currentHealth", type: "Single" } } }),
    t("GObjects", "unreal", "ok", 0x7e1c2a0, "aob#0"),
    t("GNames", "unreal", "ok", 0x7d9f480, "data scan"),
    t("SceneTree", "godot", "ok", 0x3a1b0c8, "string_xref#0"),
  ];
}

function initialDoc() {
  return {
    version: 2,
    game: "mock",
    game_build: "1.4.2.0 pe-6578A1F0",
    targets: [
      { name: "Player.TakeDamage", module: "ExampleGame.exe", site: { kind: "entry", verify: "53 48 83 EC ??" }, anchors: [{ kind: "sig", pattern: "53 48 83 EC 30 48 8B D9 E8" }, { kind: "string_xref", string: "PLAYER_TAKE_DAMAGE", hops: [{ callers: 0 }] }, { kind: "aob", pattern: "29 53 10 8B 43 10", yields: "owner" }], seen: { build: "1.4.1.0", site: "0x1010" } },
      { name: "World.Instance", module: "ExampleGame.exe", anchors: [{ kind: "aob", pattern: "48 8B 05 ? ? ? ? 48 85 C0 74 ? 48 8B 40 08 C3", resolve: [{ rip: 3 }] }], seen: { build: "1.4.1.0", site: "0xC030" } },
      { name: "Hud.Draw", module: "ExampleGame.exe", anchors: [{ kind: "sig", pattern: "40 55 56 57 48 81 EC ? ? ? ? 48 8B 05" }, { kind: "string_xref", string: "HUD_DRAW_PASS" }], seen: { build: "1.4.1.0", site: "0x3340" } },
      { name: "Inventory.AddItem", module: "ExampleGame.exe", anchors: [{ kind: "aob", pattern: "48 89 5C 24 08 57 48 83 EC 20 8B FA" }, { kind: "string_xref", string: "inventory full" }], seen: { build: "1.4.1.0", site: "0x2210" } },
    ],
    rvas: {
      "Player.Health": { module: "ExampleGame.exe", from: "World.Instance", rva: "0x0", chain: ["0x8", "0x10"], type: "float" },
      "Player.Speed": { module: "ExampleGame.exe", from: "World.Instance", rva: "0x0", chain: ["0x8", "0x14"], type: "float" },
    },
    unity: {
      "Player.UnityHealth": { assembly: "Assembly-CSharp", ns: "", class: "PlayerHealth", field: "currentHealth", type: "Single" },
      "Player.Gold": { assembly: "Assembly-CSharp", ns: "Game.Economy", class: "Wallet", property: "Coins", type: "Int32" },
    },
    unreal: { layout: "ue5", GObjects: { anchors: [{ kind: "aob", pattern: "48 8B 05 ? ? ? ? 48 8B 0C C8 48 8D 04 D1", resolve: [{ rip: 3 }] }], seen: { build: "1.4.1.0", site: "0x7E1C2A0" } }, GNames: { anchors: [{ kind: "string_xref", string: "ByteProperty" }], seen: { build: "1.4.1.0", site: "0x7D9F480" } } },
    godot: { version: 4, SceneTree: { anchors: [{ kind: "string_xref", string: "SceneTree" }] } },
    structs: Object.fromEntries(structs.map((s) => [s.name, { size: M.hex(s.size), fields: Object.fromEntries(s.fields.map((f) => [f.name, { offset: M.hex(f.offset), type: f.type }])) }])),
  };
}

interface FeatureState { def: FeatureDef & { id: string }; enabled: boolean; available: boolean; reason: string; base?: number }

const defaultsOf = (d: FeatureDef) => ({ value: (d.kind === "clamp" ? d.clamp_min : d.value) as Json | undefined, args: d.args && [...d.args] });

export class MockBackend {
  private settings: Settings = { accent: "#FE0F24", theme: "dark", repairPolicy: "auto", idleMinutes: 10, keyDashboard: "Ctrl+F8", keyRepair: "Ctrl+F9", port: 7777, hint: true, keyHint: "Ctrl+F7" };
  private targets = initialTargets();
  private doc: Record<string, unknown> = initialDoc();
  private unsaved = true;
  private targetRev = 1;
  private logs: LogLine[] = [];
  private seq = 0;
  private watches: { id: number; label: string; expr: string; type: string; engineRef: Args | null; value: Json }[] = [];
  private nextWatch = 1;
  private hooks: HookRow[] = [
    { name: "Player.TakeDamage (damage log)", target: M.hex(M.EXE_BASE + 0x1480), enabled: true, error: "" },
    { name: "World.Tick", target: M.hex(M.EXE_BASE + 0x1a20), enabled: true, error: "" },
    { name: "Hud.Draw (overlay)", target: "0x0", enabled: false, error: "target Hud.Draw is broken" },
  ];
  private features: FeatureState[] = [];
  private featureRev = 1;
  private engines: Record<string, MockEngine>;
  private timer: ReturnType<typeof setInterval>;
  private self: SelfFind;
  private step6: Step6;
  private shape: Shape;
  private fields = new MockFields();
  private newer: MockPieces;
  private tick = 0;

  constructor(private emit: Emit, options?: MockOptions) {
    this.engines = { unity: makeUnity(), unreal: makeUnreal(), godot: makeGodot(), native: this.makeNative() };
    this.step6 = new Step6(this.engines, () => this.features.map((f) => f.def), options ?? fromUrl());
    this.shape = new Shape(this.engines, this.step6);
    this.newer = new MockPieces(this.engines, (options ?? fromUrl()).world === "no");
    this.self = new SelfFind({
      options,
      pieces: this.newer,
      emit: (ev, d) => this.emit(ev, d),
      engines: this.engines,
      features: () => this.features.map((f) => this.view(f)),
      defs: () => this.features.map((f) => f.def),
      add: (def) => { const f = this.addFeature(def, false); this.featuresChanged(); return f.def.id!; },
      remove: (ids) => { this.features = this.features.filter((f) => !ids.includes(f.def.id!)); this.featuresChanged(); },
      act: (x) => {
        const id = String(x.id ?? "");
        const f = this.features.find((y) => y.def.id === id);
        if (!f) return;
        if (x.op === "trigger") {
          this.setEnabled(id, true);
          if (f.def.kind === "call") this.log("info", "Features", `${f.def.name} got ${JSON.stringify(f.def.args ?? [])}`);
        }
        else if (x.op === "enabled") this.setEnabled(id, x.on === true);
        else if (x.op === "value") this.setValue(f, x.value);
      },
      input: (x) => this.setInput(String(x.id), Number(x.index), x.value as Json),
      reset: () => this.reset(),
      settings: () => this.settings,
      log: (l, tag, text) => this.log(l, tag, text),
    });
    const boot: [LogLine["level"], string, string][] = [
      ["info", "Runtime", "Seer 0.5.0-beta.1 (x64)"],
      ["info", "Runtime", "Game: Mock Game (all engines), exe ExampleGame.exe, build 1.4.2.0 pe-6578A1F0"],
      ["info", "Engines", "Unity (Mono) ready: yes"],
      ["info", "Unity", "bridge is up"],
      ["info", "Unreal", "412337 objects, layout ue5"],
      ["info", "Godot", "SceneTree at 0x1D5000004A0, root 0x1D500000920"],
      ["warn", "Targets", "Player.TakeDamage healed: moved from 0x1010 to 0x1480 (via string_xref#1)"],
      ["warn", "Targets", "Player.Gold healed: renamed: Coins -> Gold (via closest name)"],
      ["warn", "Targets", "Inventory.AddItem needs you: 2 candidates, none strong. Pick one."],
      ["error", "Targets", "Hud.Draw is broken: no anchor found a match (sig#0, string_xref#1)"],
      ["info", "Targets", "7 ok, 2 healed, 1 need you, 1 broken"],
      ["info", "Targets", "Wrote mod_offsets(2026-12-19_14-03-22).json"],
      ["warn", "Targets", "Repairs are live for this session only. Press Save in the dashboard to keep them in mod_offsets.json."],
      ["error", "Hooks", "Hud.Draw (overlay) not installed: target Hud.Draw is broken"],
      ["info", "Dashboard", "Dashboard ready at http://127.0.0.1:7777/"],
    ];
    for (const [l, tag, text] of boot) this.log(l, tag, text, false);
    this.addFeature({ name: "Infinite health", kind: "freeze", group: "Player", value_type: "float", value: 100, hotkey: "F5", target: { engine: "unity", class: "PlayerHealth", field: "currentHealth", instance: "first" } }, true);
    this.addFeature({ name: "Gold", kind: "set", group: "Economy", value_type: "int32", value: 9999, min: 0, max: 99999, step: 100, target: { engine: "unity", ns: "Game.Economy", class: "Wallet", property: "Gold" } }, false);
    this.addFeature({ name: "Stamina boost", kind: "scale", group: "Player", value_type: "float", value: 2, min: 1, max: 5, step: 0.5, hotkey: "Ctrl+F6", target: { engine: "unreal", class: "BP_ExampleCharacter_C", property: "Stamina" } }, false);
    this.addFeature({ name: "No recoil", kind: "patch", group: "Combat", bytes: "90 90 90 90 90", target: { type: "module", module: "ExampleGame.exe", rva: "0x1E40" } }, false);
    this.addFeature({ name: "Hide HUD", kind: "patch", group: "Visuals", bytes: "C3", target: { type: "target", name: "Hud.Draw" } }, false);
    this.addFeature({ id: "god-mode", name: "God mode", kind: "toggle", group: "Player", value_type: "bool", target: { engine: "unity", class: "PlayerHealth", method: "SetInvincible" } }, false);
    this.addFeature({ id: "difficulty", name: "Difficulty", kind: "set", group: "World", value_type: "int32", value: 1, choices: [{ name: "Easy", value: 0 }, { name: "Normal", value: 1 }, { name: "Hard", value: 2 }], target: { type: "module", module: "ExampleGame.exe", rva: "0x2000" } }, false);
    this.addFeature({ id: "big-score", name: "Score", description: "A very large whole number", kind: "set", group: "Economy", value_type: "int64", value: "9007199254740993", max: 1e19, target: { type: "module", module: "ExampleGame.exe", rva: "0x2008" } }, false);
    this.addFeature({ id: "give-item", name: "Give item", kind: "call", group: "Items", args: [0, 5, false, "Sword", 1], params: [
      { name: "player", kind: "number", ask: false }, { name: "amount", kind: "number", ask: true }, { name: "quiet", kind: "bool", ask: true },
      { name: "item", kind: "string", ask: true }, { name: "rarity", kind: "enum", ask: true, choices: [{ name: "Common", value: 0 }, { name: "Rare", value: 1 }, { name: "Epic", value: 2 }] },
    ], target: { engine: "unity", class: "Inventory", method: "Give" } }, false);
    this.watches.push({ id: this.nextWatch++, label: "Player health (native)", expr: "[[ExampleGame.exe+0xC030]+0x8]+0x10", type: "float", engineRef: null, value: null });
    this.watches.push({ id: this.nextWatch++, label: "Unity currentHealth", expr: "", type: "float", engineRef: { engine: "unity", class: "PlayerHealth", field: "currentHealth" }, value: null });
    this.timer = setInterval(() => this.step(), 250);
  }

  stop() {
    clearInterval(this.timer);
  }

  private log(level: LogLine["level"], tag: string, text: string, emit = true) {
    const line: LogLine = { seq: ++this.seq, time: now(), level, tag, text };
    this.logs.push(line);
    if (this.logs.length > 2000) this.logs.shift();
    if (emit) this.emit("log", line);
  }

  // ---- live simulation ----
  private step() {
    this.tick++;
    sim.t += 0.25;
    const hpAddr = M.PLAYER + 0x10;
    const cur = Number(M.readValue(hpAddr, "float"));
    const next = Math.max(5, Math.min(100, 70 + 25 * Math.sin(sim.t / 3) + (Math.random() - 0.5) * 4));
    if (!Number.isNaN(cur)) M.writeValue(hpAddr, "float", next);
    sim.unityHealth = Math.max(0, Math.min(sim.unityMax, sim.unityHealth + (Math.sin(sim.t / 2) > 0.3 ? -1.8 : 1.2)));
    sim.ueHealth = 60 + 30 * Math.sin(sim.t / 5);
    sim.ueStamina = Math.max(0, Math.min(100, sim.ueStamina + (Math.sin(sim.t) > 0 ? -2 : 3)));
    sim.godotHp = 42 + 8 * Math.cos(sim.t / 4);
    for (const f of this.features) if (f.enabled) this.applyFeature(f);
    const values = this.watches.map((w) => {
      let v: Json = null;
      try {
        v = w.engineRef ? this.engines[String(w.engineRef.engine)]?.read(w.engineRef) ?? null : M.readValue(this.eval(w.expr), w.type);
      } catch {
        v = null;
      }
      w.value = v;
      return { id: w.id, value: v };
    });
    if (values.length) this.emit("watch", { t: Date.now(), values });
    if (this.tick % 24 === 0) {
      const msgs: [LogLine["level"], string, string][] = [
        ["debug", "Hooks", `Player.TakeDamage: ${(Math.random() * 12 + 3).toFixed(1)} damage from Enemy_${String(Math.floor(Math.random() * 240)).padStart(3, "0")}`],
        ["info", "Features", "Hotkey F5 pressed: Infinite health on"],
        ["debug", "Engines", "Unity scene changed: 2 loaded, 1712 objects"],
      ];
      const [l, t, x] = msgs[Math.floor(Math.random() * msgs.length)];
      this.log(l, t, x);
    }
  }

  private eval(expr: string) {
    return M.evaluate(expr, (name) => {
      const t = this.targets.find((x) => x.name === name);
      if (!t) return undefined;
      return t.address ? parseInt(t.address, 16) : null;
    });
  }

  // ---- native explorer ----
  private makeNative(): MockEngine {
    const self = this;
    const node = (id: string, name: string, kind: string, children: number, note = ""): TreeNode => ({ id, name, kind, children, note, active: true });
    return {
      id: "native",
      label: "Native",
      tree(parent) {
        if (!parent) return [node("group:modules", "Modules", "folder", M.modules.length), node("group:targets", "Targets", "folder", self.targets.length), node("group:structs", "Structs", "folder", structs.length)];
        if (parent === "group:modules") return M.modules.map((m) => node("mod:" + m.name, m.name, "module", 0, M.hex(m.base)));
        if (parent === "group:targets") return self.targets.map((t) => node("tgt:" + t.name, t.name, "target:" + t.status, 0, t.address ?? ""));
        if (parent === "group:structs") return structs.map((s) => node("struct:" + s.name, s.name, "struct", 0));
        return [];
      },
      inspect(id): Inspection {
        const row = (name: string, type: string, value: Json, extra: Record<string, Json> = {}) => ({ name, type, value, kind: "field", editable: false, ...extra });
        if (id.startsWith("mod:")) {
          const m = M.modules.find((x) => x.name === id.slice(4));
          if (!m) throw new Error("module is not loaded");
          return { title: m.name, type: "module", address: M.hex(m.base), sections: [{ name: "Module", members: [row("base", "ptr", M.hex(m.base)), row("size", "uint32", M.hex(m.size)), row("path", "string", `C:\\Games\\Mock\\${m.name}`)] }, { name: "Sections", members: [row(".text", "range", `${M.hex(m.base + 0x1000)} - ${M.hex(m.base + Math.floor(m.size * 0.6))}`), row(".rdata", "range", `${M.hex(m.base + Math.floor(m.size * 0.6))} - ${M.hex(m.base + Math.floor(m.size * 0.8))}`), row(".data", "range", `${M.hex(m.base + Math.floor(m.size * 0.8))} - ${M.hex(m.base + m.size)}`)] }] };
        }
        if (id.startsWith("tgt:")) {
          const t = self.targets.find((x) => x.name === id.slice(4));
          if (!t) throw new Error("no such target");
          return { title: t.name, type: "target", address: t.address, sections: [{ name: "Target", members: [row("status", "string", t.status), row("address", "ptr", t.address ?? "-"), row("rva", "uint32", t.rva ?? "-"), row("seen", "uint32", t.seen ?? "-"), row("via", "string", t.via), ...(t.reason ? [row("reason", "string", t.reason)] : [])] }] };
        }
        if (id.startsWith("struct:")) {
          const s = structs.find((x) => x.name === id.slice(7));
          if (!s) throw new Error("no such struct");
          return { title: s.name, type: "struct", sections: [{ name: "Fields", members: s.fields.map((f) => row(f.name, f.type, null, { offset: M.hex(f.offset) })) }] };
        }
        throw new Error("pick a module, target or struct");
      },
      set() {
        throw new Error("use the memory view to edit native values");
      },
      invoke() {
        throw new Error("use the function caller for native code");
      },
      classes(filter) {
        return structs.filter((s) => s.name.toLowerCase().includes(filter.toLowerCase())).map((s) => ({ id: "struct:" + s.name, name: s.name, ns: "", assembly: "structs" }));
      },
      classInfo(id) {
        return this.inspect(id);
      },
      read: () => null,
      write: () => false,
    };
  }

  // ---- features ----
  private view(f: FeatureState): FeatureView {
    const d = f.def;
    const hasValue = ["set", "freeze", "scale", "clamp"].includes(d.kind);
    return {
      id: d.id, name: d.name, description: d.description ?? "", group: d.group ?? "", kind: d.kind, valueType: d.value_type ?? "float",
      enabled: f.enabled, available: f.available, reason: f.reason, hasValue, value: ((d.kind === "clamp" ? d.clamp_min : undefined) ?? d.value ?? 0) as number | string, min: d.min ?? 0, max: d.max ?? (d.kind === "scale" ? 10 : 100),
      step: d.step ?? (d.kind === "scale" ? 0.1 : 1), hotkey: d.hotkey ?? "", isAction: d.kind === "call" || d.kind === "set",
    };
  }

  private check(f: FeatureState) {
    const t = f.def.target;
    f.available = true;
    f.reason = "";
    if (t.type === "target") {
      const tg = this.targets.find((x) => x.name === t.name);
      if (!tg) [f.available, f.reason] = [false, `target ${t.name} does not exist`];
      else if (!tg.address) [f.available, f.reason] = [false, `target ${t.name} is ${tg.status}`];
    }
  }

  private addFeature(def: FeatureDef, enabled: boolean) {
    const id = def.id || def.name.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "") + "-" + (this.features.length + 1);
    const f: FeatureState = { def: { ...def, id, defaults: defaultsOf(def) }, enabled: false, available: true, reason: "" };
    this.check(f);
    this.features.push(f);
    if (enabled) f.enabled = true;  // saved as on: it waits, like the runtime
    return f;
  }

  private applyFeature(f: FeatureState) {
    const d = f.def;
    const ref = d.target as Args;
    const eng = typeof ref.engine === "string" ? this.engines[ref.engine] : null;
    if (!eng) return;
    if (d.kind === "freeze") eng.write(ref, d.value ?? 0);
    if (d.kind === "toggle" && d.hold && !ref.method) eng.write(ref, d.on_value ?? 1);
    if (d.kind === "scale" && f.base != null) {
      const cur = Number(eng.read(ref));
      if (!Number.isNaN(cur) && cur < f.base * Number(d.value ?? 1)) eng.write(ref, Math.min(100, cur * 1.02));
    }
  }

  private setValue(f: FeatureState, value: unknown) {
    // Values too large for a double stay as their digits.
    const next = typeof value === "string" ? value : Number(value);
    // A clamp's slider is its lower limit, which stays at or below the upper one.
    if (f.def.kind === "clamp") f.def.clamp_min = Math.min(Number(next), f.def.clamp_max ?? Infinity);
    else f.def.value = next;
    this.featuresChanged();
  }

  // index counts only the inputs the player sees.
  private setInput(id: string, index: number, value: Json) {
    const f = this.features.find((x) => x.def.id === id);
    const asked = (f?.def.params ?? []).map((p, at) => ({ ...p, at })).filter((p) => p.ask)[index];
    if (!f || !asked) throw new Error("no input there");
    const fits = asked.kind === "bool" ? typeof value === "boolean"
      : asked.kind === "number" ? typeof value === "number" || (typeof value === "string" && /^-?\d+$/.test(value))
      : asked.kind === "string" ? typeof value === "string" && value.length <= 256
      : !!asked.choices?.some((c) => String(c.value) === String(value));
    if (!fits) throw new Error(`that does not fit ${asked.name}`);
    const args = [...(f.def.args ?? [])];
    args[asked.at] = value;
    f.def.args = args;
    this.featuresChanged();
  }

  // Values and inputs go back. Nothing is switched on or off.
  private reset() {
    for (const f of this.features) {
      const d = f.def.defaults;
      if (!d) continue;
      if (f.def.kind === "clamp") f.def.clamp_min = d.value as number | undefined;
      else f.def.value = d.value as number | string | undefined;
      f.def.args = d.args;
    }
    this.featuresChanged();
  }

  private featuresChanged() {
    this.featureRev++;
    this.emit("features", { revision: this.featureRev });
  }

  private setEnabled(id: string, on: boolean) {
    const f = this.features.find((x) => x.def.id === id);
    if (!f) throw new Error("no feature with that id");
    this.check(f);
    if (on && !f.available) {
      this.log("warn", "Features", `${f.def.name} is unavailable: ${f.reason}`);
      throw new Error(`${f.def.name} is unavailable: ${f.reason}`);
    }
    const ref = f.def.target as Args;
    const eng = typeof ref.engine === "string" ? this.engines[ref.engine] : null;
    if (on && eng) f.base = Number(eng.read(ref));
    f.enabled = on && !f.def.kind.match(/^(call|set)$/);
    if (on && f.def.kind === "set" && eng) eng.write(ref, f.def.value ?? 0);
    if (f.def.kind === "toggle" && eng && !ref.method) eng.write(ref, on ? (f.def.on_value ?? 1) : (f.def.off_value ?? 0));
    if (f.def.kind === "toggle" && ref.method) this.log("info", "Explorer", `Called ${ref.method}(${on})`);
    this.log("info", "Features", `${f.def.name} ${on ? (f.enabled ? "on" : "ran") : "off"}`);
    this.featuresChanged();
  }

  // ---- request handler ----
  handle(req: Request): Reply {
    try {
      return { id: req.id, ok: true, result: this.dispatch(req.op, (req.args ?? {}) as Args) };
    } catch (e) {
      return { id: req.id, ok: false, error: e instanceof Error ? e.message : String(e) };
    }
  }

  private engine(a: Args) {
    const e = this.engines[String(a.engine ?? "native")];
    if (!e) throw new Error(`engine ${a.engine} is not running in this game`);
    return e;
  }

  private str(a: Args, k: string) {
    const v = a[k];
    if (typeof v !== "string") throw new Error(`missing "${k}"`);
    return v;
  }

  private addr(a: Args) {
    return this.eval(this.str(a, a.address !== undefined ? "address" : "expr"));
  }

  private bumpTargets() {
    this.targetRev++;
    this.emit("targets", { revision: this.targetRev, unsaved: this.unsaved });
  }

  private dispatch(op: string, a: Args): unknown {
    // A type from the whole-game list becomes an id once, before anything opens it.
    if (a.type && typeof a.type === "object" && /^explorer\.(class|inspect|locate)$/.test(op))
      a = { ...a, id: this.step6.classId(String(a.engine ?? "unity"), a.type as TypeRef) };
    switch (op) {
      case "ping": return { pong: true };
      case "hello":
        return {
          sdk: "0.5.0-beta.1", mod: "loathe_mock", game: { id: "mock", display: "Mock Game (all engines)", engine: "auto" }, exe: "ExampleGame.exe",
          build: "1.4.2.0 pe-6578A1F0", arch: "x64", pid: 4242, hooks: "minhook",
          engines: Object.values(this.engines).map((e) => ({ id: e.id, label: e.label, ready: true, info: {} })),
          settings: this.settings, unsaved: this.unsaved, mock: true, dataDir: "C:\\Games\\Mock",
        };
      case "settings.get": return this.settings;
      case "settings.set": {
        if (typeof a.accent === "string") {
          if (!/^#[0-9A-Fa-f]{6}$/.test(a.accent)) throw new Error("accent must look like #FE0F24");
          this.settings.accent = a.accent;
        }
        if (a.theme === "dark" || a.theme === "light") this.settings.theme = a.theme;
        if (typeof a.hint === "boolean") this.settings.hint = a.hint;
        if (a.repairPolicy === "auto" || a.repairPolicy === "ask") {
          this.settings.repairPolicy = a.repairPolicy;
          this.log("info", "Targets", `Repair policy: ${a.repairPolicy === "ask" ? "always ask" : "apply one strong match"}`);
        }
        return this.settings;
      }
      case "logs.tail": {
        const after = Number(a.after ?? 0);
        return this.logs.filter((l) => l.seq > after).slice(-Number(a.max ?? 500));
      }
      case "modules": return M.modules.map((m) => ({ name: m.name, base: M.hex(m.base), size: M.hex(m.size) }));
      case "targets.list": return { targets: this.targets, unsaved: this.unsaved, policy: this.settings.repairPolicy, revision: this.targetRev };
      case "targets.rescan": {
        const name = String(a.name ?? "");
        this.log("info", "Targets", name ? `Rescanning ${name}` : "Rescanning every target");
        for (const t of this.targets) if (!name || t.name === name) if (t.status === "broken") this.log("error", "Targets", `${t.name} is broken: ${t.reason}`);
        this.bumpTargets();
        return { ok: true };
      }
      case "targets.approve": {
        const t = this.targets.find((x) => x.name === a.name);
        const idx = typeof a.index === "number" ? a.index : -1;
        const c = idx >= 0 ? t?.candidates[idx] : t?.candidates.find((x) => !x.named && x.rva.toLowerCase() === String(a.rva).toLowerCase());
        if (!t || !c) throw new Error("that candidate is not on the list");
        if (c.named) Object.assign(t, { status: "healed", via: "approved by you", reason: c.note });
        else Object.assign(t, { status: "healed", address: c.address, rva: c.rva, via: c.sources.join(", "), reason: `you picked ${c.rva}` });
        this.unsaved = true;
        this.log("info", "Targets", `${t.name} approved at ${c.rva}`);
        for (const f of this.features) this.check(f);
        this.bumpTargets();
        this.featuresChanged();
        return { ok: true };
      }
      case "targets.save":
        this.unsaved = false;
        this.log("info", "Targets", "Saved mod_offsets.json (old copy kept as mod_offsets.json.bak)");
        this.bumpTargets();
        return { path: "C:\\Games\\Mock\\mod_offsets.json" };
      case "targets.dump": {
        const stamp = new Date().toISOString().slice(0, 19).replace("T", "_").replace(/:/g, "-");
        const path = `C:\\Games\\Mock\\mod_offsets(${stamp}).json`;
        this.log("info", "Targets", `Wrote ${path.split("\\").pop()}`);
        return { path, doc: { ...this.doc, _dump: { reason: String(a.reason ?? "dashboard"), created: new Date().toISOString(), exe: "ExampleGame.exe", build: "1.4.2.0 pe-6578A1F0", targets: this.targets } } };
      }
      case "offsets.get": return structuredClone(this.doc);
      case "offsets.file": return { exists: true, path: "C:\\Games\\Mock\\mod_offsets.json", doc: initialDoc() };
      case "offsets.pin": {
        const section = this.str(a, "section");
        const name = this.str(a, "name");
        const entry = (a.entry ?? {}) as Args;
        if (!["targets", "rvas", "unity", "unreal.bindings"].includes(section)) throw new Error("could not pin that entry");
        if (section === "targets") {
          const list = (this.doc.targets as Args[]).filter((t) => t.name !== name);
          list.push({ ...entry, name });
          this.doc.targets = list;
        } else {
          // "unreal.bindings" goes into doc.unreal.bindings, like the DLL.
          let at = this.doc as Args;
          for (const part of section.split(".")) {
            if (!at[part] || typeof at[part] !== "object" || Array.isArray(at[part])) at[part] = {};
            at = at[part] as Args;
          }
          at[name] = entry as Json;
        }
        this.targets = this.targets.filter((t) => t.name !== name);
        const rva = typeof entry.rva === "string" ? M.parseNum(entry.rva) : null;
        this.targets.push({ name, section, module: String(entry.module ?? (section === "unity" ? "Assembly-CSharp" : "ExampleGame.exe")), status: "ok", via: "pinned", reason: "", candidates: [], ...(rva != null ? { rva: M.hex(rva), address: M.hex(M.EXE_BASE + rva) } : {}), extra: entry as Record<string, unknown> });
        this.unsaved = true;
        this.log("info", "Targets", `Pinned ${name} to ${section}. Press Save to keep it.`);
        this.bumpTargets();
        return { ok: true };
      }
      case "engines": return Object.values(this.engines).map((e) => ({ id: e.id, label: e.label, ready: true, info: {} }));
      case "explorer.tree": return { nodes: this.engine(a).tree(String(a.parent ?? ""), String(a.filter ?? "")) };
      case "explorer.inspect": return this.engine(a).inspect(this.str(a, "id"));
      case "explorer.set": {
        const r = this.engine(a).set(this.str(a, "id"), this.str(a, "member"), (a.value ?? null) as Json);
        this.log("info", "Explorer", `Set ${a.member} = ${JSON.stringify(a.value)}`);
        return r;
      }
      case "explorer.invoke": {
        const r = this.engine(a).invoke(this.str(a, "id"), this.str(a, "member"), (a.args as Json[]) ?? []);
        this.log("info", "Explorer", `Called ${a.member}`);
        return r;
      }
      case "explorer.classes": return { classes: this.engine(a).classes(String(a.filter ?? "")) };
      case "explorer.class": return this.engine(a).classInfo(this.str(a, "id"));
      case "mem.resolve": return { address: M.hex(this.addr(a)) };
      case "mem.read": {
        const at = this.addr(a);
        const n = Math.min(Number(a.size ?? 256), 4096);
        const bytes: string[] = [];
        const rows: boolean[] = [];
        for (let i = 0; i < n; i += 16) {
          const b = M.read(at + i, Math.min(16, n - i));
          rows.push(!!b);
          for (let j = 0; j < Math.min(16, n - i); j++) bytes.push(b ? b[j].toString(16).padStart(2, "0").toUpperCase() : "00");
        }
        const m = M.modules.find((x) => at >= x.base && at < x.base + x.size);
        return { address: M.hex(at), bytes: bytes.join(" "), rows, where: m ? { module: m.name, rva: M.hex(at - m.base) } : null };
      }
      case "mem.write": {
        const at = this.addr(a);
        if (!M.writeValue(at, String(a.type ?? "bytes"), a.value)) throw new Error("write failed (bad address or value)");
        this.log("info", "Explorer", `Wrote ${JSON.stringify(a.value)} at ${M.hex(at)}`);
        return { ok: true };
      }
      case "mem.value": {
        const at = this.addr(a);
        const out: Record<string, Json> = {};
        for (const t of ["int8", "uint8", "int16", "int32", "uint32", "int64", "float", "double", "bool", "ptr"]) out[t] = M.readValue(at, t);
        out.string = M.readValue(at, "string");
        out.wstring = null;
        return out;
      }
      case "chain.resolve": {
        let cur = this.eval(this.str(a, "base"));
        const offs = ((a.offsets as string[]) ?? []).map((o) => M.parseNum(o) ?? 0);
        const steps: { address: string; value: string | null }[] = [];
        for (let i = 0; i < offs.length; i++) {
          const p = M.readPtr(cur);
          steps.push({ address: M.hex(cur), value: p == null ? null : M.hex(p) });
          if (!p) return { steps, address: null, error: "a pointer in the chain is null or unreadable" };
          cur = p + offs[i];
        }
        steps.push({ address: M.hex(cur), value: null });
        return { steps, address: M.hex(cur), error: null };
      }
      case "func.call": {
        const at = this.addr(a);
        if (!M.modules.some((m) => at >= m.base && at < m.base + m.size)) throw new Error("the call crashed (ACCESS_VIOLATION). It was caught, the game is fine.");
        this.log("info", "Explorer", `Calling ${M.hex(at)} with ${((a.args as Json[]) ?? []).length} args`);
        return at === M.EXE_BASE + 0x1500 ? { result: M.hex(M.PLAYER), resultInt: M.PLAYER } : { result: "0x1", resultInt: 1 };
      }
      case "disasm": {
        const at = this.addr(a);
        const canned: Record<number, [number, string][]> = {
          [M.EXE_BASE + 0x1480]: [[1, "push rbx"], [4, "sub rsp, 0x20"], [3, "mov rbx, rcx"], [7, "lea rcx, [rip+0xAB71]"], [3, "sub [rbx+0x10], edx"], [3, "mov eax, [rbx+0x10]"], [4, "add rsp, 0x20"], [1, "pop rbx"], [1, "ret"]],
          [M.EXE_BASE + 0x1500]: [[7, "mov rax, [rip+0xAA29]"], [3, "test rax, rax"], [2, "je 0x140001511"], [4, "mov rax, [rax+0x8]"], [1, "ret"]],
        };
        const lines = canned[at] ?? Array.from({ length: 12 }, (_, i) => [i % 3 === 0 ? 5 : 3, ["mov rax, [rcx+0x18]", "add rsp, 0x28", "call 0x140004C10", "test eax, eax"][i % 4]] as [number, string]);
        let p = at;
        return lines.map(([len, text]) => {
          const r = { address: M.hex(p), text, len };
          p += len;
          return r;
        });
      }
      case "struct.list": return structs.map((s) => ({ name: s.name, size: s.size, fields: s.fields.map((f) => ({ name: f.name, offset: M.hex(f.offset), type: f.type })) }));
      case "struct.view": {
        const at = this.addr(a);
        const s = structs.find((x) => x.name === a.struct);
        if (!s) throw new Error("no struct with that name");
        return { address: M.hex(at), rows: s.fields.map((f) => ({ name: f.name, offset: M.hex(f.offset), type: f.type, address: M.hex(at + f.offset), value: M.readValue(at + f.offset, f.type) })) };
      }
      case "watches.list": return this.watches;
      case "watches.add": {
        const engineRef = a.engineRef && typeof a.engineRef === "object" ? (a.engineRef as Args) : null;
        const expr = String(a.expr ?? "");
        if (!engineRef) this.eval(expr);
        const w = { id: this.nextWatch++, label: String(a.label || expr), expr, type: String(a.type ?? "float"), engineRef, value: null };
        this.watches.push(w);
        return { id: w.id };
      }
      case "watches.remove":
        this.watches = this.watches.filter((w) => w.id !== Number(a.id));
        return { ok: true };
      case "hooks.list": return { backend: "minhook", hooks: this.hooks };
      case "hooks.toggle": {
        const h = this.hooks.find((x) => x.name === a.name);
        if (!h || h.error) throw new Error("could not switch that hook");
        h.enabled = a.on !== false;
        this.log("info", "Hooks", `${h.name} ${h.enabled ? "on" : "off"}`);
        return { ok: true };
      }
      case "features.list": return { features: this.features.map((f) => this.view(f)), defs: this.features.map((f) => f.def), revision: this.featureRev };
      case "features.add": {
        const def = (a.feature ?? {}) as unknown as FeatureDef;
        if (!def.name) throw new Error("a feature needs a name");
        if (!["toggle", "freeze", "set", "patch", "call", "scale", "clamp"].includes(def.kind)) throw new Error("unknown kind " + def.kind);
        const f = this.addFeature(def, false);
        this.log("info", "Features", `Saved new feature "${def.name}"`);
        this.featuresChanged();
        return f.def;
      }
      case "features.update": {
        const f = this.features.find((x) => x.def.id === a.id);
        if (!f) throw new Error("no feature with that id");
        Object.assign(f.def, a.patch ?? {});
        f.def.defaults = defaultsOf(f.def);
        this.check(f);
        this.featuresChanged();
        return f.def;
      }
      case "features.remove":
        this.features = this.features.filter((x) => x.def.id !== a.id);
        this.featuresChanged();
        return { ok: true };
      case "features.toggle":
        this.setEnabled(this.str(a, "id"), a.on !== false);
        return { ok: true };
      case "features.value": {
        const f = this.features.find((x) => x.def.id === a.id);
        if (!f) return { ok: false };
        this.setValue(f, a.value);
        return { ok: true };
      }
      case "features.hotkey": {
        const f = this.features.find((x) => x.def.id === a.id);
        const key = String(a.hotkey ?? "");
        if (!f || (key && !/^((Ctrl|Shift|Alt)\+)*([A-Z0-9]|F\d{1,2}|Num\d|Insert|Delete|Home|End|PageUp|PageDown|Space|Tab|Enter|Up|Down|Left|Right)$/i.test(key))) throw new Error("that key is not valid. Try F5 or Ctrl+Shift+G.");
        f.def.hotkey = key;
        this.featuresChanged();
        return { ok: true };
      }
      case "features.trigger": {
        const f = this.features.find((x) => x.def.id === a.id);
        if (!f) throw new Error("no feature with that id");
        this.setEnabled(f.def.id, true);
        return { ok: true };
      }
      default: {
        const r = this.fields.handle(op, a) ?? this.step6.handle(op, a) ?? this.shape.handle(op, a) ?? this.newer.handle(op, a) ?? this.self.handle(op, a);
        if (r !== undefined) return r;
        throw new Error("unknown request " + op);
      }
    }
  }
}
