// Fake engine worlds for the mock: a Unity scene (about 2000 objects), a UE5
// object tree, a Godot 4 scene and the native view. Values in `sim` change over
// time so watches and the inspector look alive.
import type { ClassRow, Inspection, Json, Member, TreeNode } from "../protocol";

export const sim = {
  t: 0,
  unityHealth: 100,
  unityMax: 100,
  gold: 250,
  ueHealth: 87.5,
  ueStamina: 64,
  godotHp: 42,
  frozen: new Map<string, number>(), // "unity:currentHealth" -> held value
  skipped: new Set<string>(),
};

interface Field {
  name: string;
  type: string;
  get: () => Json;
  set?: (v: Json) => void;
  offset?: string;
  property?: boolean;
  link?: string;
}
interface Method { name: string; type: string; params: string[]; run?: (args: Json[]) => Json }
interface Obj { id: string; title: string; type: string; address?: string; sections: { name: string; fields?: Field[]; methods?: Method[]; links?: { name: string; type: string; id: string }[] }[] }

export interface MockEngine {
  id: string;
  label: string;
  tree(parent: string, filter: string): TreeNode[];
  inspect(id: string): Inspection;
  set(id: string, member: string, value: Json): Json;
  invoke(id: string, member: string, args: Json[]): Json;
  classes(filter: string): ClassRow[];
  classInfo(id: string): unknown;
  read(ref: Record<string, Json>): Json;
  write(ref: Record<string, Json>, v: Json): boolean;
}

interface TNode { id: string; name: string; kind: string; children: TNode[]; active?: boolean; note?: string }

function num(v: Json): number {
  const n = typeof v === "boolean" ? (v ? 1 : 0) : Number(v);
  if (Number.isNaN(n)) throw new Error("expected a number");
  return n;
}
const val = (o: { v: Json }) => ({ get: () => o.v, set: (x: Json) => (o.v = x) });
const fv = (name: string, type: string, v: Json, extra: Partial<Field> = {}): Field => ({ name, type, ...val({ v }), ...extra });
const ro = (name: string, type: string, v: Json, extra: Partial<Field> = {}): Field => ({ name, type, get: () => v, ...extra });

class Base implements MockEngine {
  nodes = new Map<string, TNode>();
  objs = new Map<string, Obj>();
  roots: TNode[] = [];
  classList: (ClassRow & { fields: { name: string; type: string; static?: boolean; offset?: string }[]; methods: { name: string; returns: string; params: string[] }[]; base: string[] })[] = [];
  constructor(public id: string, public label: string) {}

  add(parent: TNode | null, id: string, name: string, kind: string, extra: Partial<TNode> = {}) {
    const n: TNode = { id, name, kind, children: [], active: true, ...extra };
    this.nodes.set(id, n);
    if (parent) parent.children.push(n);
    else this.roots.push(n);
    return n;
  }

  tree(parent: string, filter: string): TreeNode[] {
    const list = parent ? this.nodes.get(parent)?.children ?? [] : this.roots;
    const f = filter.toLowerCase();
    return list
      .filter((n) => !f || n.name.toLowerCase().includes(f))
      .map((n) => ({ id: n.id, name: n.name, kind: n.kind, children: n.children.length, note: n.note ?? "", active: n.active !== false }));
  }

  obj(id: string): Obj {
    const o = this.objs.get(id);
    if (!o) throw new Error("that object is gone, refresh the tree");
    return o;
  }

  inspect(id: string): Inspection {
    const o = this.obj(id);
    return {
      title: o.title,
      type: o.type,
      address: o.address ?? id,
      sections: o.sections.map((s) => ({
        name: s.name,
        members: [
          ...(s.fields ?? []).map<Member>((f) => ({
            name: f.name, type: f.type, value: f.get(), kind: f.link ? "link" : "field", editable: !!f.set,
            offset: f.offset, property: f.property, link: f.link,
          })),
          ...(s.links ?? []).map<Member>((l) => ({ name: l.name, type: l.type, value: l.name, kind: "link", editable: false, link: l.id })),
          ...(s.methods ?? []).map<Member>((m) => ({ name: m.name, type: m.type, value: null, kind: "method", editable: !!m.run, params: m.params })),
        ],
      })),
    };
  }

  findField(id: string, member: string) {
    for (const s of this.obj(id).sections) for (const f of s.fields ?? []) if (f.name === member) return f;
    throw new Error("no editable member named " + member);
  }

  set(id: string, member: string, value: Json): Json {
    const f = this.findField(id, member);
    if (!f.set) throw new Error(member + " is read only");
    const cur = f.get();
    f.set(typeof cur === "number" ? num(value) : typeof cur === "boolean" ? value === true || value === "true" || value === 1 : value);
    return { value: f.get() };
  }

  invoke(id: string, member: string, args: Json[]): Json {
    for (const s of this.obj(id).sections)
      for (const m of s.methods ?? [])
        if (m.name === member) {
          if (!m.run) throw new Error("this method can not be called from here");
          if (args.length !== m.params.length) throw new Error(`${member} takes ${m.params.length} arguments`);
          return { result: m.run(args) };
        }
    throw new Error("no method " + member);
  }

  classes(filter: string): ClassRow[] {
    const f = filter.toLowerCase();
    return this.classList.filter((c) => !f || c.name.toLowerCase().includes(f)).slice(0, 500).map(({ id, name, ns, assembly }) => ({ id, name, ns, assembly }));
  }

  classInfo(id: string) {
    const c = this.classList.find((x) => x.id === id);
    if (!c) throw new Error("pick a class");
    return { name: c.ns ? `${c.ns}.${c.name}` : c.name, base: c.base, fields: c.fields, methods: c.methods };
  }

  // Any class member ref: the first object of that class, like the runtime's "first".
  private byClass(ref: Record<string, Json>) {
    const m = String(ref.field ?? ref.property ?? "");
    const cls = String(ref.class ?? "");
    if (!m || !cls) return null;
    for (const o of this.objs.values())
      if (o.type === cls || o.type.endsWith("." + cls))
        for (const s of o.sections) for (const f of s.fields ?? []) if (f.name === m) return f;
    return null;
  }
  read(ref: Record<string, Json>): Json {
    return this.byClass(ref)?.get() ?? null;
  }
  write(ref: Record<string, Json>, v: Json): boolean {
    const f = this.byClass(ref);
    if (!f?.set) return false;
    const cur = f.get();
    f.set(typeof cur === "number" ? num(v) : typeof cur === "boolean" ? v === true || v === 1 : v);
    return true;
  }
}

// ---------------------------------------------------------------- Unity

export function makeUnity(): MockEngine {
  const e = new Base("unity", "Unity (Mono)");
  let idn = 1000;
  const next = () => `u:${idn++}`;

  const transform = (pos: string) => [
    fv("position", "Vector3", pos),
    fv("localPosition", "Vector3", pos),
    fv("localEulerAngles", "Vector3", "0, 0, 0"),
    fv("localScale", "Vector3", "1, 1, 1"),
  ];

  const gameObject = (parent: TNode | null, name: string, comps: Obj[] = [], pos = "0, 0, 0", active = true) => {
    const id = next();
    const n = e.add(parent, id, name, "GameObject", { active });
    const activeBox = { v: active as Json };
    e.objs.set(id, {
      id, title: name, type: "GameObject",
      sections: [
        { name: "GameObject", fields: [fv("name", "string", name), { name: "active", type: "bool", get: () => activeBox.v, set: (v) => { activeBox.v = v; n.active = !!v; } }, fv("layer", "int32", 0), ro("tag", "string", "Untagged")] },
        { name: "Transform", fields: transform(pos) },
        { name: "Components", links: [{ name: "Transform", type: "component", id: id + ":t" }, ...comps.map((c) => ({ name: c.type.split(".").pop()!, type: "component", id: c.id }))] },
      ],
    });
    e.objs.set(id + ":t", { id: id + ":t", title: name + " (Transform)", type: "UnityEngine.Transform", sections: [{ name: "Fields", fields: transform(pos) }, { name: "Methods", methods: [{ name: "Translate", type: "Void", params: ["Single x", "Single y", "Single z"], run: () => null }] }] });
    for (const c of comps) e.objs.set(c.id, { ...c, title: `${name} (${c.type.split(".").pop()})` });
    return n;
  };

  const comp = (type: string, fields: Field[], methods: Method[] = []): Obj => ({ id: next(), title: type, type, sections: [{ name: "Fields", fields }, { name: "Methods", methods }] });

  const health = comp("PlayerHealth", [
    { name: "currentHealth", type: "Single", get: () => Math.round(sim.unityHealth * 100) / 100, set: (v) => (sim.unityHealth = num(v)) },
    { name: "maxHealth", type: "Single", get: () => sim.unityMax, set: (v) => (sim.unityMax = num(v)) },
    fv("regenRate", "Single", 2.5),
    fv("isInvincible", "Boolean", false),
    ro("lastHitBy", "EnemyAI", "Enemy_017 (EnemyAI)", { link: "u:enemy17ai" }),
  ], [
    { name: "TakeDamage", type: "Void", params: ["Single amount"], run: (a) => { if (!sim.skipped.has("PlayerHealth.TakeDamage")) sim.unityHealth = Math.max(0, sim.unityHealth - num(a[0])); return null; } },
    { name: "Heal", type: "Void", params: ["Single amount"], run: (a) => { sim.unityHealth = Math.min(sim.unityMax, sim.unityHealth + num(a[0])); return null; } },
    { name: "Kill", type: "Void", params: [], run: () => { sim.unityHealth = 0; return null; } },
    { name: "IsAlive", type: "Boolean", params: [], run: () => sim.unityHealth > 0 },
  ]);
  const movement = comp("PlayerMovement", [fv("walkSpeed", "Single", 4.5), fv("sprintMultiplier", "Single", 1.6), fv("jumpHeight", "Single", 1.2), ro("isGrounded", "Boolean", true, { property: true })], [{ name: "Teleport", type: "Void", params: ["Vector3 to"], run: () => null }]);
  const wallet = comp("Game.Economy.Wallet", [{ name: "Gold", type: "Int32", property: true, get: () => sim.gold, set: (v) => (sim.gold = Math.trunc(num(v))) }, fv("lifetimeEarned", "Int32", 12840)], [{ name: "AddGold", type: "Void", params: ["Int32 amount"], run: (a) => { sim.gold += Math.trunc(num(a[0])); return null; } }]);
  const inventory = comp("Inventory", [ro("items", "List<Item>", "List<Item> (14)"), fv("capacity", "Int32", 24), fv("weightLimit", "Single", 80)], [{ name: "SortByValue", type: "Void", params: [], run: () => null }]);

  const main = e.add(null, "scene:0", "Main", "Scene");
  const player = gameObject(main, "Player", [health, movement, inventory], "12.4, 0, -3.1");
  const model = gameObject(player, "Model");
  const armature = gameObject(model, "Armature");
  let bone = armature;
  for (const b of ["Hips", "Spine", "Chest", "Neck", "Head"]) bone = gameObject(bone, b);
  gameObject(player, "Main Camera", [comp("UnityEngine.Camera", [fv("fieldOfView", "Single", 70), fv("nearClipPlane", "Single", 0.1), fv("farClipPlane", "Single", 1000)])], "0, 1.7, 0");
  gameObject(player, "WeaponSocket");

  const enemies = gameObject(main, "Enemies");
  for (let i = 0; i < 240; i++) {
    const name = `Enemy_${String(i).padStart(3, "0")}`;
    const ai = comp("EnemyAI", [fv("state", "AIState", i % 5 === 0 ? "Chase" : "Patrol"), fv("aggroRange", "Single", 12), fv("damage", "Single", 8 + (i % 4)), fv("health", "Single", 40)], [{ name: "Stun", type: "Void", params: ["Single seconds"], run: () => null }]);
    if (i === 17) { e.objs.delete(ai.id); ai.id = "u:enemy17ai"; }
    const en = gameObject(enemies, name, [ai], `${(i % 20) * 3}, 0, ${Math.floor(i / 20) * 3}`, i % 9 !== 0);
    gameObject(en, "Model");
    gameObject(en, "HealthBar");
  }
  const env = gameObject(main, "Environment");
  const kinds = ["Rock", "Tree", "Crate", "Barrel", "Fence", "Lamp"];
  for (let g = 0; g < 12; g++) {
    const block = gameObject(env, `Block_${String.fromCharCode(65 + g)}`);
    for (let p = 0; p < 70; p++) gameObject(block, `${kinds[(p + g) % kinds.length]}_${p}`, [], `${g * 10 + (p % 10)}, 0, ${Math.floor(p / 10)}`);
  }
  const ui = gameObject(main, "UI Canvas");
  for (const n of ["HUD", "HealthBar", "Minimap", "Crosshair", "PauseMenu", "Tooltip"]) gameObject(ui, n, [], "0, 0, 0", n !== "PauseMenu");
  gameObject(main, "Directional Light", [comp("UnityEngine.Light", [fv("intensity", "Single", 1.1), fv("shadows", "LightShadows", "Soft")])]);
  gameObject(main, "EventSystem");

  const arena = e.add(null, "scene:1", "Arena_Additive", "Scene");
  for (let i = 0; i < 20; i++) gameObject(arena, `SpawnPoint_${i}`);

  const ddol = e.add(null, "scene:ddol", "DontDestroyOnLoad", "Scene");
  gameObject(ddol, "GameManager", [wallet, comp("GameManager", [fv("difficulty", "Difficulty", "Normal"), fv("timeScale", "Single", 1), ro("version", "String", "1.4.2")], [{ name: "SaveGame", type: "Void", params: [], run: () => null }])]);
  gameObject(ddol, "AudioManager", [comp("AudioManager", [fv("masterVolume", "Single", 0.8), fv("musicVolume", "Single", 0.6)])]);

  const cls = (name: string, ns: string, fields: [string, string][], methods: [string, string, string[]][], base = ["UnityEngine.MonoBehaviour", "UnityEngine.Behaviour", "UnityEngine.Component", "UnityEngine.Object"]) => ({
    id: `t:${ns ? ns + "." : ""}${name}, Assembly-CSharp`, name, ns, assembly: "Assembly-CSharp", base,
    fields: fields.map(([n, t]) => ({ name: n, type: t, static: false })), methods: methods.map(([n, r, p]) => ({ name: n, returns: r, params: p })),
  });
  e.classList.push(
    cls("PlayerHealth", "", [["currentHealth", "Single"], ["maxHealth", "Single"], ["regenRate", "Single"], ["isInvincible", "Boolean"]], [["TakeDamage", "Void", ["Single amount"]], ["Heal", "Void", ["Single amount"]], ["Kill", "Void", []]]),
    cls("PlayerMovement", "", [["walkSpeed", "Single"], ["sprintMultiplier", "Single"], ["jumpHeight", "Single"]], [["Teleport", "Void", ["Vector3 to"]]]),
    cls("Wallet", "Game.Economy", [["Gold", "Int32"], ["lifetimeEarned", "Int32"]], [["AddGold", "Void", ["Int32 amount"]]]),
    cls("Inventory", "", [["items", "List<Item>"], ["capacity", "Int32"]], [["SortByValue", "Void", []]]),
    cls("EnemyAI", "", [["state", "AIState"], ["aggroRange", "Single"], ["damage", "Single"]], [["Stun", "Void", ["Single seconds"]]]),
    cls("GameManager", "", [["difficulty", "Difficulty"], ["timeScale", "Single"]], [["SaveGame", "Void", []]]),
    cls("AudioManager", "", [["masterVolume", "Single"]], []),
  );
  for (const n of ["Camera", "Light", "Rigidbody", "Animator", "Transform", "GameObject", "Time", "Application", "Physics"])
    e.classList.push({ id: `t:UnityEngine.${n}, UnityEngine.CoreModule`, name: n, ns: "UnityEngine", assembly: "UnityEngine.CoreModule", base: ["UnityEngine.Object"], fields: [], methods: [] });
  for (const c of e.classList) {
    if (e.objs.has(c.id)) continue;
    e.objs.set(c.id, { id: c.id, title: c.ns ? `${c.ns}.${c.name}` : c.name, type: "class", sections: [{ name: "Static fields", fields: c.name === "Time" ? [fv("timeScale", "Single", 1)] : [] }, { name: "Live instances", links: c.name === "PlayerHealth" ? [{ name: "Player", type: "instance", id: health.id }] : [] }] });
  }

  e.read = (ref) => {
    const m = ref.field ?? ref.property;
    if (ref.class === "PlayerHealth" && m === "currentHealth") return sim.unityHealth;
    if (ref.class === "Wallet" && m === "Gold") return sim.gold;
    return Base.prototype.read.call(e, ref);
  };
  e.write = (ref, v) => {
    const m = ref.field ?? ref.property;
    if (ref.class === "PlayerHealth" && m === "currentHealth") return (sim.unityHealth = num(v)), true;
    if (ref.class === "Wallet" && m === "Gold") return (sim.gold = Math.trunc(num(v))), true;
    return Base.prototype.write.call(e, ref, v);
  };
  return e;
}

// ---------------------------------------------------------------- Unreal (UE5)

export function makeUnreal(): MockEngine {
  const e = new Base("unreal", "Unreal (ue5)");
  let addr = 0x2a4_0000_0000;
  const uobj = (parent: TNode | null, name: string, cls: string, props: Field[] = [], funcs: Method[] = []) => {
    const a = (addr += 0x3a0);
    const id = "uobj:0x" + a.toString(16).toUpperCase();
    const n = e.add(parent, id, name, cls, { note: "0x" + a.toString(16).toUpperCase() });
    const path = (parent ? parent.name + "." : "") + name;
    e.objs.set(id, {
      id, title: name, type: cls, address: "0x" + a.toString(16).toUpperCase(),
      sections: [
        { name: "Object", fields: [ro("path", "string", path), ro("class", "string", cls), ro("outer", "object", parent ? parent.id : null, parent ? { link: parent.id } : {}), ro("index", "int32", e.nodes.size)] },
        { name: "Properties", fields: props },
        { name: "Functions", methods: funcs },
      ],
    });
    return n;
  };
  const p = (name: string, type: string, off: number, f: Partial<Field> & { get: () => Json }) => ({ name, type, offset: "0x" + off.toString(16).toUpperCase(), ...f });

  const script = uobj(null, "/Script/Engine", "Package");
  for (const c of ["Actor", "Pawn", "Character", "PlayerController", "World", "Level", "GameInstance", "CharacterMovementComponent", "StaticMeshComponent"]) uobj(script, c, "Class");
  const game = uobj(null, "/Script/ExampleUnreal", "Package");
  uobj(game, "ExampleCharacter", "Class");
  uobj(game, "ExampleGameMode", "Class");
  const map = uobj(null, "/Game/Maps/Arena", "Package");
  const world = uobj(map, "Arena", "World");
  const level = uobj(world, "PersistentLevel", "Level");
  const hero = uobj(level, "BP_ExampleCharacter_C_0", "BP_ExampleCharacter_C", [
    p("Health", "FloatProperty", 0x5a0, { get: () => Math.round(sim.ueHealth * 10) / 10, set: (v) => (sim.ueHealth = num(v)) }),
    p("MaxHealth", "FloatProperty", 0x5a4, val({ v: 100 })),
    p("Stamina", "FloatProperty", 0x5a8, { get: () => Math.round(sim.ueStamina * 10) / 10, set: (v) => (sim.ueStamina = num(v)) }),
    p("bGodMode", "BoolProperty", 0x5ac, val({ v: false })),
    p("WalkSpeed", "FloatProperty", 0x5b0, val({ v: 600 })),
    p("Ammo", "IntProperty", 0x5b4, val({ v: 30 })),
    p("Controller", "ObjectProperty", 0x2d8, { get: () => "uobj:0x2A400001D40", link: "uobj:0x2A400001D40" }),
  ], [
    { name: "ReceiveDamage", type: "function", params: [], run: () => "called" },
    { name: "Respawn", type: "function", params: [], run: () => "called" },
  ]);
  void hero;
  for (let i = 0; i < 60; i++) uobj(level, `BP_Enemy_C_${i}`, "BP_Enemy_C", [p("Health", "FloatProperty", 0x5a0, val({ v: 50 })), p("Damage", "FloatProperty", 0x5a4, val({ v: 12 }))]);
  for (let i = 0; i < 120; i++) uobj(level, `StaticMeshActor_${i}`, "StaticMeshActor");
  uobj(world, "GameState", "ExampleGameState", [p("ElapsedTime", "IntProperty", 0x2f0, { get: () => Math.floor(sim.t) })]);
  for (const c of ["ExampleCharacter", "BP_ExampleCharacter_C", "BP_Enemy_C", "Actor", "Pawn", "Character", "World", "Level"])
    e.classList.push({ id: `uclass:${c}`, name: c, ns: c.startsWith("BP_") ? "/Game/Blueprints" : "/Script/Engine", assembly: "", base: ["Character", "Pawn", "Actor", "Object"], fields: c.includes("Character") ? [{ name: "Health", type: "FloatProperty", offset: "0x5A0" }, { name: "Stamina", type: "FloatProperty", offset: "0x5A8" }] : [], methods: [] });
  for (const c of e.classList) e.objs.set(c.id, { id: c.id, title: c.name, type: "Class", sections: [{ name: "Properties", fields: c.fields.map((f) => ro(f.name, f.type, null, { offset: f.offset })) }] });
  e.read = (ref) => (ref.property === "Health" ? sim.ueHealth : ref.property === "Stamina" ? sim.ueStamina : null);
  e.write = (ref, v) => {
    if (ref.property === "Health") return (sim.ueHealth = num(v)), true;
    if (ref.property === "Stamina") return (sim.ueStamina = num(v)), true;
    return false;
  };
  return e;
}

// ---------------------------------------------------------------- Godot 4

export function makeGodot(): MockEngine {
  const e = new Base("godot", "Godot 4");
  let addr = 0x1d5_0000_0000;
  const gnode = (parent: TNode | null, name: string, cls: string, raw: Field[] = []) => {
    const a = (addr += 0x480);
    const id = "gnode:0x" + a.toString(16).toUpperCase();
    const n = e.add(parent, id, name, cls, { note: "0x" + a.toString(16).toUpperCase() });
    let path = "/" + name;
    for (let p = parent; p; p = [...e.nodes.values()].find((x) => x.children.includes(p!)) ?? null) path = "/" + p.name + path;
    const rows: Field[] = [];
    for (let off = 0; off < 0x60; off += 8) {
      const hit = raw.find((r) => r.offset === "0x" + off.toString(16).toUpperCase());
      rows.push(hit ?? ro("0x" + off.toString(16).toUpperCase(), "raw", "0x" + (0x7ff6_0000_0000 + off * 0x31 + a).toString(16).toUpperCase().slice(-12), { offset: "0x" + off.toString(16).toUpperCase() }));
    }
    for (const r of raw) if (!rows.includes(r)) rows.push(r);
    e.objs.set(id, {
      id, title: name, type: cls, address: "0x" + a.toString(16).toUpperCase(),
      sections: [
        { name: "Node", fields: [ro("path", "string", path), ro("class", "string", cls), ro("children", "int32", 0)] },
        { name: "Memory", fields: rows },
      ],
    });
    return n;
  };
  const root = gnode(null, "root", "Window");
  const main = gnode(root, "Main", "Node3D");
  gnode(main, "Player", "CharacterBody3D", [
    { name: "hp (float @ 0x2A0)", type: "float", offset: "0x2A0", get: () => Math.round(sim.godotHp * 10) / 10, set: (v) => (sim.godotHp = num(v)) },
    { name: "speed (float @ 0x2A4)", type: "float", offset: "0x2A4", ...val({ v: 7.5 }) },
  ]);
  const level = gnode(main, "Level", "Node3D");
  for (let i = 0; i < 40; i++) gnode(level, `Tile_${i}`, "MeshInstance3D");
  const mobs = gnode(main, "Mobs", "Node3D");
  for (let i = 0; i < 25; i++) gnode(mobs, `Slime${i}`, "CharacterBody3D");
  const hud = gnode(main, "HUD", "CanvasLayer");
  for (const n of ["HealthLabel", "ScoreLabel", "PauseMenu"]) gnode(hud, n, "Label");
  for (const n of e.nodes.values()) {
    const o = e.objs.get(n.id)!;
    const c = o.sections[0].fields!.find((f) => f.name === "children")!;
    c.get = () => n.children.length;
  }
  for (const c of ["Window", "Node3D", "CharacterBody3D", "MeshInstance3D", "CanvasLayer", "Label"])
    e.classList.push({ id: [...e.nodes.values()].find((n) => n.kind === c)!.id, name: c, ns: "", assembly: "", base: [], fields: [], methods: [] });
  e.read = (ref) => (ref.path === "/root/Main/Player" && ref.offset === "0x2A0" ? sim.godotHp : null);
  e.write = (ref, v) => (ref.path === "/root/Main/Player" && ref.offset === "0x2A0" ? ((sim.godotHp = num(v)), true) : false);
  return e;
}
