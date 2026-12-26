// Mock of search over the whole game, "Used by" and the saved game versions.
// Progress moves with each request, not with the clock, so every state can be held still.
// Page address: ?list=building|failed|ready  ?usedby=reading  ?versions=one|damaged
import type { DumpChange, FeatureDef, GameVersion, TypeRef, TypesStatus, UsedHow, UsedReply, UsedRow } from "../protocol";
import type { MockEngine } from "./engines";

type Args = Record<string, unknown>;
export interface Step6Options { list?: string; usedby?: string; versions?: string }

interface Cls { full: string; name: string; id?: string; fields: { name: string; type: string }[]; methods: { name: string }[] }

// In the game's files but not loaded right now: only the whole-game list knows these.
const unloaded: Cls[] = [
  { full: "Game.Shop.Merchant", name: "Merchant", fields: [{ name: "gold", type: "Int32" }, { name: "prices", type: "Int32[]" }], methods: [{ name: "BuyItem" }] },
  { full: "Game.UI.InventoryScreen", name: "InventoryScreen", fields: Array.from({ length: 320 }, (_, i) => ({ name: `slotIcon${i}`, type: "Sprite" })), methods: [{ name: "RefreshSlots" }] },
];

export const fullName = (ref: TypeRef) => ref.full ?? [ref.ns, ref.name].filter(Boolean).join(".");
const typeRef = (c: Cls): TypeRef => {
  const dot = c.full.lastIndexOf(".");
  return { module: "Assembly-CSharp", ...(dot > 0 ? { ns: c.full.slice(0, dot) } : {}), name: c.name, full: c.full };
};

export class Step6 {
  private built = 0;            // polls since the list was asked for; 3 makes it ready
  private building = false;
  private reading: Record<string, number> = {};
  private compared = new Map<string, DumpChange[]>();

  constructor(private engines: Record<string, MockEngine>, private defs: () => FeatureDef[], private opt: Step6Options) {
    if (opt.list === "ready") this.built = 3;
  }

  handle(op: string, a: Args): unknown | undefined {
    switch (op) {
      case "types.status": return this.status(true);
      case "types.build":
        if (a.refresh) this.built = 0;
        if (this.built < 3 || this.opt.list === "failed") this.building = true;
        return this.status(false);
      case "explorer.search": return this.search(a);
      case "explorer.usedby": return this.usedby(a);
      case "versions.list": return { versions: this.versions() };
      case "versions.compare": return this.compare(a);
      case "versions.changes": return this.changes(a);
      default: return undefined;
    }
  }

  // "type" in place of "id": the same lookup the runtime does before it opens anything.
  classId(engine: string, ref: TypeRef): string {
    const full = fullName(ref);
    const c = this.classes(engine).find((x) => x.id && (x.full === full || x.name === full));
    if (!c?.id) throw new Error(`The game has not loaded ${full} right now.`);
    return c.id;
  }

  private status(poll: boolean): TypesStatus {
    if (this.opt.list === "failed") return { state: "failed", count: 0, note: "The game's files could not be read." };
    if (this.opt.list === "building") return { state: this.building ? "building" : "none", count: 41250 };
    if (poll && this.building && ++this.built >= 3) this.building = false;
    if (this.building) return { state: "building", count: this.built * 15000 };
    return this.built >= 3 ? { state: "ready", count: 45127 } : { state: "none", count: 0 };
  }

  private classes(engine: string): Cls[] {
    const e = this.engines[engine];
    if (!e) return [];
    return e.classes("").map((c) => {
      const info = e.classInfo(c.id) as { fields?: Cls["fields"]; methods?: Cls["methods"] };
      return { id: c.id, name: c.name, full: c.ns && !c.ns.startsWith("/") ? `${c.ns}.${c.name}` : c.name, fields: info.fields ?? [], methods: info.methods ?? [] };
    });
  }

  private search(a: Args) {
    let q = String(a.query ?? "").trim().toLowerCase();
    const byType = /^type:/.test(q) || a.by === "type";
    q = q.replace(/^type:\s*/, "");
    if (q.length < 2) throw new Error("type at least 2 letters");
    const engine = String(a.engine ?? "unity");
    const e = this.engines[engine];
    const kinds = a.kinds as string[] | undefined;
    const want = (k: string) => !kinds || kinds.includes(k);
    const list = this.status(false);
    const ready = list.state === "ready";
    const limit = Math.min(Number(a.limit ?? 200), 200);
    const results: Args[] = [];
    const more = { class: 0, member: 0 };
    const add = (group: "class" | "member" | "object", row: Args) => {
      if (results.length < limit) results.push({ group, ...row });
      else if (group !== "object") more[group]++;
    };
    for (const c of e ? [...this.classes(engine), ...(ready ? unloaded : [])] : []) {
      const at = () => (ready ? { type: typeRef(c) } : { id: c.id });
      if (want("type") && !byType && c.name.toLowerCase().includes(q)) add("class", { ...at(), title: c.name, subtitle: c.full, kind: "class" });
      if (want("value"))
        for (const f of c.fields)
          if ((byType ? f.type : f.name).toLowerCase().includes(q)) add("member", { ...at(), member: f.name, title: `${c.name}.${f.name}`, subtitle: f.type, kind: "field" });
      if (want("function") && !byType)
        for (const m of c.methods)
          if (m.name.toLowerCase().includes(q)) add("member", { ...at(), member: m.name, title: `${c.name}.${m.name}`, subtitle: "function", kind: "method" });
    }
    if (e && want("object") && !byType) {
      const walk = (parent: string, path: string, depth: number) => {
        for (const n of depth > 6 ? [] : e.tree(parent, "")) {
          const p = path ? `${path}/${n.name}` : n.name;
          if (n.name.toLowerCase().includes(q)) add("object", { id: n.id, title: n.name, subtitle: p, kind: n.kind });
          if (n.children > 0) walk(n.id, p, depth + 1);
        }
      };
      walk("", "", 0);
    }
    return { results, query: q, more, partial: more.class + more.member > 0, list };
  }

  private usedby(a: Args): UsedReply {
    const engine = String(a.engine ?? "unity");
    if (engine === "godot") throw new Error("Seer cannot tell what uses this in this kind of game.");
    const member = String(a.member ?? "");
    const from = a.dir === "from";
    const reads = (this.reading[engine] = (this.reading[engine] ?? 0) + 1);
    if (this.opt.usedby === "reading" || reads < 3) return { ready: false, done: Math.min(reads, 3) * 900, total: 4100 };

    const reply = (rows: UsedRow[], note: string, extra: { code?: boolean; more?: number; yours?: string[] } = {}): UsedReply =>
      ({ ready: true, rows, note, code: true, more: 0, yours: [], ...extra });

    if (engine === "native") {
      const at = (how: UsedHow, hex: string): UsedRow => ({ how, id: hex, title: `ExampleGame.exe+${hex}` });
      return reply(from ? [at("calls", "0x1480"), at("uses", "0xC030")] : [at("calls", "0x1A20"), at("uses", "0x2000")],
        "Seer read the game's machine code. Calls through a table of functions cannot be followed.");
    }

    const cls = a.type ? fullName(a.type as TypeRef) : String(a.id ?? "").replace(/^(t:|uclass:)/, "").split(",")[0];
    const short = cls.split(".").pop() ?? cls;
    const code = (how: UsedHow, owner: string, name: string, via?: string): UsedRow =>
      ({ how, id: `t:${owner}, Assembly-CSharp`, member: name, title: `${owner.split(".").pop()}.${name}`, type: owner, ...(via ? { via } : {}) });

    if (!member) {
      return reply([
        code("creates", "GameManager", "SaveGame"),
        { how: "child", type: { full: "Game.Shop.Merchant", name: "Merchant" }, title: "Merchant" },
        { how: "typeof", type: { full: "GameManager", name: "GameManager" }, member: "difficulty", title: "GameManager.difficulty", via: "Difficulty" },
      ], `Seer looked for classes built on ${short}, values of this type and code that creates one.`);
    }
    if (member === "timeScale") throw new Error("Seer could not read the game's code. Try again in a moment.");
    if (engine === "unreal" && member === "Stamina")
      return reply([], "Seer cannot read the C++ code that uses this value. It looked through Blueprints, child classes and your features.", { code: false });

    const yours = this.defs().filter((f) => [f.target.field, f.target.property, f.target.method].includes(member) && String(f.target.class) === short).map((f) => f.name);
    if (from) {
      return reply([
        { how: "writes", id: "t:PlayerHealth, Assembly-CSharp", member: "currentHealth", title: "PlayerHealth.currentHealth", type: "PlayerHealth" },
        { how: "reads", id: "t:PlayerHealth, Assembly-CSharp", member: "maxHealth", title: "PlayerHealth.maxHealth", type: "PlayerHealth" },
        code("calls", "PlayerHealth", "Kill"),
      ], "Calls that are decided while the game runs may be missing.");
    }
    if (member === "maxHealth") return reply([], "Seer read the code of 4,100 classes. Nothing changes or reads this value by name.", { yours });
    if (member === "Gold") {
      return reply([
        code("writes", "Game.Economy.Wallet", "AddGold"),
        ...Array.from({ length: 340 }, (_, i) => code("reads", `Game.UI.ShopPanel${i}`, "Refresh")),
      ], "Seer cannot see code that reaches this value by its name as text.", { more: 60, yours });
    }
    if (engine === "unreal")
      return reply([{ how: "uses", id: "uclass:BP_ExampleCharacter_C", member, title: `BP_ExampleCharacter_C.ReceiveDamage` }, { how: "calls", title: "C++ code at ExampleGame.exe+0x1480" }],
        "Seer looked through Blueprint code. C++ code that changes a value cannot be seen.", { yours });
    const isFunction = this.classes(engine).some((c) => c.name === short && c.methods.some((m) => m.name === member));
    if (isFunction)
      return reply([code("calls", "EnemyAI", "Stun", "Character.OnHit"), code("calls", "GameManager", "SaveGame")],
        "Calls made through events or by name as text may be missing.", { yours });
    return reply([
      code("reads", "PlayerHealth", "Kill"),
      code("maybe", "PlayerHealth", "Kill"),
      code("writes", "PlayerHealth", "TakeDamage", "IDamageable.Damage"),
      code("writes", "PlayerHealth", "Heal"),
      code("reads", "EnemyAI", "Stun"),
    ], "Seer cannot see code that reaches this value by its name as text.", { yours });
  }

  private versions(): GameVersion[] {
    const v = (id: string, label: string, when: string, current = false): GameVersion => ({ id, label, build: `pe-${id}`, when, types: 45134, current });
    const all = [v("c3", "1.4.2.0", "2026-12-20T18:02:00", true), v("b2", "1.4.1.0", "2026-12-01T09:15:00"), v("a1", "1.3.0.0", "2026-10-11T21:40:00")];
    if (this.opt.versions === "one") return all.slice(0, 1);
    if (this.opt.versions === "damaged") return [all[0], { ...all[1], damaged: true }, all[2]];
    return all;
  }

  private compare(a: Args) {
    const list = this.versions();
    const [from, to] = [a.from, a.to].map((id) => {
      const v = list.find((x) => x.id === id);
      if (!v) throw new Error("That version is no longer saved.");
      if (v.damaged) throw new Error(`The saved copy of version ${v.label} is damaged.`);
      return v;
    });
    const items: DumpChange[] = [
      { what: "moved", type: "PlayerHealth", member: "currentHealth", from: "+0x18", to: "+0x20", yours: "Infinite health" },
      { what: "removed", type: "Game.Economy.Wallet", member: "Gold", yours: "Gold" },
      ...Array.from({ length: 260 }, (_, i): DumpChange =>
        i % 4 === 0 ? { what: "added", type: "Game.Shop.Merchant", member: `offer${i}` }
          : i % 4 === 1 ? { what: "removed", type: "Game.UI.InventoryScreen", member: `slotIcon${i}` }
          : i % 4 === 2 ? { what: "moved", type: "PlayerMovement", member: `speed${i}`, from: "+0x30", to: "+0x34" }
          : { what: "changed", type: "EnemyAI", member: `damage${i}`, from: "float", to: "double" }),
    ];
    const key = `${from.id}-${to.id}`;
    this.compared.set(key, items);
    const count = (w: DumpChange["what"]) => items.filter((x) => x.what === w).length;
    return { key, since: from.label, until: to.label, counts: { added: count("added"), removed: count("removed"), moved: count("moved"), changed: count("changed") }, total: items.length };
  }

  private changes(a: Args) {
    const all = this.compared.get(String(a.key));
    if (!all) throw new Error("Compare the versions again.");
    const what = a.what as string | undefined;
    const q = String(a.query ?? "").toLowerCase();
    const found = all.filter((c) => (!what || (what === "yours" ? !!c.yours : c.what === what)) && (!q || `${c.type}.${c.member} ${c.yours ?? ""}`.toLowerCase().includes(q)));
    const offset = Math.max(0, Number(a.offset ?? 0));
    return { items: found.slice(offset, offset + Math.min(200, Number(a.limit ?? 100))), total: found.length };
  }
}
