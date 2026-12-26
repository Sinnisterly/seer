// Mock answers for the menu pieces (world, lists, the player's own choices) and the code view.
import type { CodeLink, CodeReply, EspGroup, Json, ListRow, ListSource, ResolvedItem, ScriptCheck, ScriptLog, TraceStatus, TypeRef, WorldStatus } from "../protocol";
import type { MockEngine } from "./engines";

type Args = Record<string, unknown>;

// Small solid squares, standing in for item pictures.
const PNGS = [
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==",
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNg+M/wHwAEAQH/ZmMmLgAAAABJRU5ErkJggg==",
];
const ITEMS = ["Potion", "Elixir", "Iron Sword", "Wooden Shield", "Gold Ring", "Torch", "Rope", "Health Flask", "Arrow Bundle", "Old Map"];

export class MockPieces {
  private favorites = new Set<string>();
  private pinned = new Set<string>();
  private on = new Map<string, boolean>();
  private range = new Map<string, number>();
  private spots: { name: string; map: string }[] = [];
  private back = false;
  private notices: { text: string; kind: "info" | "good" | "bad" }[] = [];
  private read = new Set<string>();
  private lines: ScriptLog["lines"] = [];
  private running = new Set<string>();
  private seq = 0;
  private trace: null | { mode: "watch" | "find"; names: { title: string; type?: string; member: string }[]; polls: number; phase: number; running: boolean } = null;

  constructor(private engines: Record<string, MockEngine>, private unsupported = false) {}

  private notify(text: string, kind: "info" | "good" | "bad" = "info") {
    this.notices = [...this.notices, { text, kind }].slice(-4);
  }

  handle(op: string, a: Args): unknown | undefined {
    switch (op) {
      case "world.status": return this.status();
      case "world.preview": return this.preview((a.groups ?? []) as EspGroup[]);
      case "list.rows": return this.rows(a);
      case "list.icon": return { png: PNGS[String(a.value).length % PNGS.length] };
      case "explorer.code": return this.code(a);
      case "trace.start": return this.traceStart(a);
      case "trace.phase": if (this.trace) this.trace.phase = Number(a.phase); return {};
      case "trace.status": return this.traceStatus();
      case "trace.stop": if (this.trace) this.trace.running = false; return {};
      case "script.check": return this.check(String(a.text ?? ""));
      case "script.run": return this.run(String(a.id ?? "script"), String(a.text ?? ""));
      case "script.stop": {
        if (this.running.delete(String(a.id))) this.say(String(a.id), "Stopped.");
        return {};
      }
      case "script.log": return { lines: this.lines.filter((l) => l.seq > Number(a.since ?? 0)), running: [...this.running], next: this.seq };
      default: return undefined;
    }
  }

  /** The menu actions that only change the player's own choices. True when it was one. */
  act(a: Args, featureName: (id: string) => string | undefined): boolean {
    const id = String(a.id ?? ""), name = featureName(id);
    const flip = (set: Set<string>) => (a.on ? set.add(id) : set.delete(id));
    switch (a.op) {
      case "favorite": flip(this.favorites); return true;
      case "pin": flip(this.pinned); return true;
      case "spot.add": {
        if (this.spots.length >= 200) throw new Error("200 places are saved already. Remove one first.");
        const spot = String(a.name ?? "") || `Spot ${this.spots.length + 1}`;
        this.spots.push({ name: spot, map: "Main" });
        this.notify(`Saved ${spot}`, "good");
        return true;
      }
      case "spot.go": this.back = true; this.notify(`Went to ${this.spots[Number(a.index)]?.name ?? "a saved place"}`); return true;
      case "spot.back": this.back = false; this.notify("Went back"); return true;
      case "spot.remove": this.spots.splice(Number(a.index), 1); return true;
      case "grid.run": this.notify("Item given", "good"); return true;
      case "notifications": return true;
      case "enabled":
        this.notify(`${name ?? "Menu piece"} ${a.on ? "on" : "off"}`, a.on ? "good" : "info");
        if (name !== undefined) return false;
        this.on.set(id, a.on === true);
        return true;
      case "value":
        if (name !== undefined) return false;
        this.range.set(id, Number(a.value));
        return true;
      default: return false;
    }
  }

  decorate(items: ResolvedItem[]): ResolvedItem[] {
    return items.map((it) => {
      if (it.type === "feature") return { ...it, favorite: this.favorites.has(it.id!), pinned: this.pinned.has(it.id!) };
      if (it.type === "spots") return { ...it, available: !this.unsupported, spots: this.spots.map((s, index) => ({ index, ...s })), back: this.back };
      if (it.type === "esp" || it.type === "radar" || it.type === "aim") return { ...it, available: !this.unsupported, on: this.on.get(it.id!) ?? false, range: this.range.get(it.id!) ?? it.range };
      return it;
    });
  }
  get messages() { return this.notices; }

  private status(): WorldStatus {
    if (this.unsupported) return { supported: false, camera: false, player: false, note: "This engine does not give Seer positions or the camera yet." };
    const view = (cls: string, yaw: string, pitch: string) => ({ label: `${cls}.${yaw} and ${pitch}`, yaw: { engine: "unity", class: cls, field: yaw }, pitch: { engine: "unity", class: cls, field: pitch } });
    return { supported: true, camera: true, player: true, look: { needed: true, suggestions: [view("PlayerMovement", "yaw", "pitch"), view("CameraRig", "rotationX", "rotationY")] } };
  }

  private preview(groups: EspGroup[]) {
    const things = groups.slice(0, 8).flatMap((g, group) =>
      Array.from({ length: /enemy/i.test(String(g.ref.class ?? "")) ? 4 : 2 }, (_, i) => ({
        key: group * 100 + i, group, pos: [6 + i * 7, 0, group * 3], height: 1.8, health: 40, health_max: 40,
        name: `${String(g.ref.class ?? g.label)}_${String(i).padStart(3, "0")}`,
      })));
    return { id: 1, camera: { ok: !this.unsupported }, has_player: true, player: [0, 0, 0], units_per_meter: 1, flat: false, things: this.unsupported ? [] : things, note: "" };
  }

  private rows(a: Args) {
    const s = a.source as ListSource | undefined;
    if (!s) throw new Error("no list was chosen");
    let all: ListRow[];
    if (s.kind === "typed") all = s.rows ?? [];
    else if (s.kind === "enum") all = ["Common", "Uncommon", "Rare", "Legendary"].map((name, value) => ({ name, value }));
    else if (s.kind === "objects") all = Array.from({ length: 24 }, (_, i) => ({ name: `${String(s.ref.class ?? "Object")}_${String(i).padStart(3, "0")}`, value: { object: `o:${i}` } as Json }));
    else all = ITEMS.map((name, i) => ({ name, value: i + 1, icon: "Icon" }));
    all = all.map((r, index) => ({ ...r, index }));
    const q = String(a.search ?? "").toLowerCase(), skip = Math.max(0, Number(a.skip ?? 0)), limit = Math.min(200, Math.max(1, Number(a.limit ?? 200)));
    const found = q ? all.filter((r) => r.name.toLowerCase().includes(q)) : all;
    return { rows: found.slice(skip, skip + limit), total: found.length, note: "" };
  }

  private traceStart(a: Args) {
    if (this.trace?.running) this.trace.running = false;
    const mode = a.mode === "find" ? "find" as const : "watch" as const;
    let names: { title: string; type?: string; member: string }[];
    if (mode === "watch") {
      names = ((a.functions ?? []) as { id?: string; type?: TypeRef; member?: string }[]).slice(0, 20).map((f) => {
        const type = f.type?.full ?? f.type?.name ?? "Game";
        return { title: `${type.split(".").pop()}.${f.member}`, type, member: String(f.member) };
      });
    } else {
      const type = (a.class as { type?: TypeRef } | undefined)?.type?.full ?? "Player";
      const short = type.split(".").pop();
      names = ["Update", "Jump", "PlayJumpSound"].map((member) => ({ title: `${short}.${member}`, type, member }));
    }
    if (!names.length) throw new Error("Nothing there can be watched.");
    this.trace = { mode, names, polls: 0, phase: 1, running: true };
    return {};
  }

  private traceStatus(): TraceStatus {
    const x = this.trace;
    if (!x) return { running: false, seconds_left: 0, rows: [], refused: [] };
    if (x.running && ++x.polls >= 60) x.running = false;
    return {
      running: x.running, seconds_left: x.running ? 60 - x.polls : 0,
      rows: x.names.map((n, i) => {
        const often = i === 0, did = x.mode === "watch" || x.phase === 2;
        const count = often ? x.polls * 60 : did ? i : 0;
        return { ...n, count, per_second: often ? 60 : count / Math.max(1, x.polls), only_second: x.mode === "find" && !often && x.phase === 2, ...(often ? {} : { args: ["1.5", "true"], caller: "InputHandler.Update" }) };
      }),
      refused: x.mode === "find" ? [{ title: "Player.get_Id", why: "it is too short to hook safely" }] : [],
    };
  }

  private say(id: string, text: string) {
    this.lines = [...this.lines, { seq: ++this.seq, id, level: "info" as const, text }].slice(-200);
  }

  // Not Lua: it only notices unmatched brackets, enough to try the error line.
  private check(text: string): ScriptCheck {
    const bare = text.replace(/--.*|"(?:\\.|[^"\\\n])*"/g, "");
    const open: number[] = [];
    let line = 1;
    for (const c of bare) {
      if (c === "\n") line++;
      else if (c === "(") open.push(line);
      else if (c === ")" && open.pop() === undefined) return { ok: false, line, error: "there is a ) with no ( before it" };
    }
    return open.length ? { ok: false, line: open[0], error: "this ( is never closed" } : { ok: true };
  }

  private run(id: string, text: string) {
    const c = this.check(text);
    if (!c.ok) throw new Error(`Line ${c.line}: ${c.error}`);
    this.running.add(id);
    this.say(id, "Started.");
    for (const m of text.matchAll(/(?:log|notify)\("([^"\n]*)"/g)) this.say(id, m[1]);
    return { id };
  }

  // Made-up C# for whatever was asked, long enough to scroll when the name says Update.
  private code(a: Args): CodeReply {
    const engine = String(a.engine ?? "unity");
    const type = (a.type as TypeRef | undefined)?.full ?? (a.type as TypeRef | undefined)?.name;
    let cls = type ?? "Game";
    if (!type && a.id) {
      try { cls = this.engines[engine]?.inspect(String(a.id)).title ?? cls; }
      catch { cls = String(a.id).split(/[.:]/).pop()!; }
    }
    const member = String(a.member ?? "");
    const view = String(a.view ?? "csharp");
    const key = `${engine}/${cls}/${member}/${view}`;
    // The first answer says it is still reading, like the real one.
    if (!this.read.has(key)) { this.read.add(key); return { ready: false, note: "Reading the game's code..." }; }

    const name = member || "Awake";
    const long = /update/i.test(name) ? Array.from({ length: 3000 }, (_, i) => `    frame += ${i}; // step ${i}`) : [];
    const lines = view === "il"
      ? [`.method public hidebysig instance void ${name}() cil managed`, "{", "    IL_0000: ldarg.0", "    IL_0001: call instance void Wallet::AddGold(int32)", "    IL_0006: ret", "}"]
      : [
        `// ${cls}`,
        `public void ${name}()`,
        "{",
        "    var wallet = GetComponent<Wallet>();",
        "    if (health <= 0) return;",
        "    wallet.AddGold(25);",
        '    Debug.Log("paid <b>25</b> gold");',
        ...long,
        "}",
      ];
    const text = lines.join("\n");
    const links: CodeLink[] = [];
    const link = (word: string, to: CodeLink["to"]) => {
      for (let at = text.indexOf(word); at >= 0; at = text.indexOf(word, at + word.length)) links.push({ start: at, end: at + word.length, to });
    };
    if (view !== "il") link("Wallet", { type: { name: "Wallet", full: "Wallet" } });
    link("AddGold", { type: { name: "Wallet", full: "Wallet" }, member: "AddGold" });
    return { ready: true, language: view === "il" ? "asm" : "csharp", title: member ? `${cls}.${member}` : cls, text, links: links.sort((x, y) => x.start - y.start), views: ["csharp", "il"], note: "", truncated: false };
  }
}
