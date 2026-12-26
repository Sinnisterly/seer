// Message shapes shared by the DLL server, the mock backend and the UI.
// Requests: {id, op, args}. Replies: {id, ok, result | error}. Events: {event, data}.

// bigint only travels outward: see lib/num.ts.
export type Json = null | boolean | number | bigint | string | Json[] | { [k: string]: Json };

export interface Request { id: number; op: string; args?: unknown }
export interface Reply { id: number; ok: boolean; result?: unknown; error?: string }
export interface EventMsg { event: string; data: unknown }

export type Status = "ok" | "healed" | "pending" | "broken";
export type EngineId = "unity" | "dotnet" | "unreal" | "godot" | "native";

export interface Settings {
  accent: string;
  theme: "dark" | "light";
  repairPolicy: "auto" | "ask";
  idleMinutes: number;
  keyDashboard: string;
  keyRepair: string;
  port: number;
  hint: boolean;      // status text in the game's top left
  keyHint: string;    // hotkey that shows or hides it
}

export interface EngineInfo { id: EngineId; label: string; ready: boolean; info: Record<string, unknown> }

export interface Hello {
  sdk: string;
  mod: string;
  game: { id: string; display: string; engine: string } | null;
  exe: string;
  build: string;
  arch: string;
  pid: number;
  hooks: string;
  engines: EngineInfo[];
  settings: Settings;
  unsaved: boolean;
  mock: boolean;
  dataDir: string;
}

export interface Candidate { rva: string; address: string; votes: number; sources: string[]; verified: boolean; strong: boolean; note: string; named?: boolean }

export interface Target {
  name: string;
  section: string;
  module: string;
  status: Status;
  via: string;
  reason: string;
  address?: string;
  rva?: string;
  seen?: string;
  candidates: Candidate[];
  extra?: Record<string, unknown> | null;
}

export interface TargetList { targets: Target[]; unsaved: boolean; policy: "auto" | "ask"; revision: number }

export interface TreeNode { id: string; name: string; kind: string; children: number; note?: string; active?: boolean }

export interface Member {
  name: string;
  type: string;
  value: Json;
  kind: "field" | "method" | "link" | string;
  editable: boolean;
  offset?: string;
  address?: string;
  link?: string;
  params?: string[] | number;
  static?: boolean;
  property?: boolean;
  choices?: Choice[];           // an enum value's names, when they make a dropdown
  key?: string;                 // what to send as the member when it is not the shown name
  ref?: Record<string, Json>;   // a ready feature target, when the engine makes one
}

export interface Inspection { instance?: string | null; title: string; type: string; address?: string; sections: { name: string; members: Member[] }[] }

export interface ClassRow { id: string; name: string; ns: string; assembly: string }

export interface LogLine { seq: number; time: string; level: "debug" | "info" | "warn" | "error"; tag: string; text: string }

export interface Watch { id: number; label: string; expr: string; type: string; engineRef: unknown; value: Json }

export interface HookRow { name: string; target: string; enabled: boolean; error: string }

export type FeatureKind = "toggle" | "freeze" | "set" | "patch" | "call" | "scale" | "clamp";

export interface FeatureView {
  id: string;
  name: string;
  description: string;
  group: string;
  kind: FeatureKind;
  valueType: string;
  enabled: boolean;
  available: boolean;
  reason: string;
  hasValue: boolean;
  value: number | string;  // a string is a 64-bit value too large for a double
  min: number;
  max: number;
  step: number;
  hotkey: string;
  isAction: boolean;
}

// A named value in a dropdown. A string is a 64-bit value too large for a double.
export interface Choice { name: string; value: number | bigint | string }
export interface FeatureParam { name: string; kind: DiscoverParam["kind"]; choices?: Choice[]; ask: boolean }

// What "Save as feature" sends. target is a native ref or an engine ref.
export interface FeatureDef {
  id?: string;
  name: string;
  description?: string;
  group?: string;
  kind: FeatureKind;
  value_type?: string;
  value?: number | bigint | string;
  min?: number;
  max?: number;
  step?: number;
  hotkey?: string;
  bytes?: string;
  clamp_min?: number;
  clamp_max?: number;
  args?: Json[];
  on_value?: number;
  off_value?: number;
  hold?: boolean;
  on_args?: Json[];
  off_args?: Json[];
  choices?: Choice[];
  params?: FeatureParam[];   // matched to args by position
  ask?: boolean;             // ask before running
  repeat?: number;           // seconds
  off_after?: number;        // seconds
  every?: boolean;           // every live object of the class
  skip_player?: boolean;     // with every: leave the player out (default true)
  defaults?: { value?: Json; args?: Json[] };   // set by the runtime, never sent
  target: Record<string, Json>;
}

export interface ChainStep { address: string; value: string | null }

// ---- self-finding ----

export interface GameInfo {
  display: string; id: string; listed: boolean; universal: boolean; exe: string; folder: string;
  product: string; company: string; version: string; versionFrom?: string; build: string;
  engine: string; engineName: string; engineVersion: string; scripting: string;
  graphics: string; graphicsName: string; graphicsConfirmed: boolean; arch: string;
  history?: GameHistory;
  trace_crash?: string[];   // functions that were being traced when the game last closed
  anticheat: string[];      // anti-cheats shipped with the game, by name
}
export interface GameHistory {
  state: "waiting" | "new" | "same" | "changed";
  firstSeen: string; lastSeen: string; launches: number;
  changes: { what: "version" | "steamBuild" | "engine" | "file" | "folder"; label: string; from: string; to: string }[];
}

// A type from the whole-game list has no live id: it travels as "type" instead.
export interface TypeRef { module?: string; ns?: string; name?: string; full?: string; path?: string }
export interface SearchResult { group: "object" | "class" | "member"; id?: string; type?: TypeRef; title: string; subtitle: string; kind: string; member?: string }
export interface SearchReply { results: SearchResult[]; query?: string; more?: { class: number; member: number }; partial?: boolean; note?: string; list?: TypesStatus }

// explorer.shape: classes found by what is inside them.
export interface ShapeRow { type: TypeRef; title: string; subtitle: string; kind: string; base: string; fields: number; methods: number; sample: string[]; live?: number }
export interface ShapeReply { results: ShapeRow[]; total?: number; partial?: boolean; live_note?: string; note?: string; list?: TypesStatus }

// The whole-game list that search and "Used by" read.
export interface TypesStatus { state: "none" | "building" | "ready" | "failed"; count: number; label?: string; note?: string }

export type UsedHow = "writes" | "maybe" | "reads" | "uses" | "calls" | "creates" | "child" | "typeof";
/** A row has an id or a type. Plain C++ code in some engines has neither, only a title. */
export interface UsedRow { how: UsedHow; id?: string; type?: TypeRef | string; member?: string; title: string; via?: string }
export type UsedReply =
  | { ready: false; done: number; total: number }
  | { ready: true; rows: UsedRow[]; more: number; note?: string; code: boolean; yours?: string[] };

export interface GameVersion { id: string; label: string; build: string; when: string; types: number; current?: boolean; damaged?: boolean }
export interface VersionCompare { key: string; since: string; until: string; counts: { added: number; removed: number; moved: number; changed: number }; total: number }
export interface VersionChanges { items: DumpChange[]; total: number }

export interface DiscoverItem {
  category: string; label: string; owner: string; member: string; kind: string; type: string; action: boolean; score: number;
  ref?: Record<string, Json>; value?: Json; live: boolean; classId?: string; offset?: string; argType?: string;
  usable?: boolean; reason?: string; target?: string; params?: DiscoverParam[];
}
export interface DiscoverParam { name: string; type: string; kind: "number" | "bool" | "string" | "enum"; choices?: { name: string; value: Json }[] }
export interface DiscoverCategory { id: string; label: string; hint: string; items: DiscoverItem[] }
export interface DiscoverReply { categories: DiscoverCategory[]; unusable?: DiscoverItem[]; scanned: number; engine?: string; partial?: boolean; note?: string }

export type ScanType = "int8" | "int16" | "int32" | "int64" | "float" | "double";
export type ScanMode = "exact" | "changed" | "unchanged" | "increased" | "decreased";
// "Find a value" in the game's objects (fields.*).
export type FieldKind = "whole" | "decimal" | "bool" | "any";
export interface FieldStatus { can: boolean; note?: string; running: boolean; progress?: number; objects?: number; fields?: number; count?: number; first_done?: boolean; message?: string }
export interface FieldRow { row: number; object: string; id: string; class: string; field: string; type: string; value: number | boolean; previous: number | boolean; same: number; ref: Record<string, Json>; picked?: boolean }
export interface FieldResults { total: number; offset: number; count: number; rows: FieldRow[] }
export interface ScanStatus { busy: boolean; progress: number; count: number; round: number; type: ScanType; message: string; tooMany: boolean }
export interface ScanRow { address: string; value: number | string; previous: number | string; live: boolean; static: boolean; module: string }
export interface ScanResults { total: number; offset: number; rows: ScanRow[]; type: ScanType }

export type MenuItemType = "feature" | "text" | "header" | "separator" | "all-features" | "section" | "subtab" | "reset" | "grid" | "spots" | "esp" | "radar" | "aim" | "script";
export interface MenuItem {
  type: MenuItemType; id?: string; text?: string; style?: string; help?: string; folded?: boolean;
  // Menu pieces (items, teleport, ESP, radar, aim assist).
  title?: string; feature?: string; input?: number; source?: ListSource; columns?: number;
  groups?: EspGroup[]; show?: EspShow; range?: number; esp?: string; corner?: "tl" | "tr" | "bl" | "br"; size?: number;
  key?: string; mode?: "hold" | "toggle"; radius?: number; smooth?: number; height?: number; look?: LookRefs;
}
export interface ListRow { name: string; value: Json; icon?: string; index?: number }
export type ListSource =
  | { kind: "typed"; rows: ListRow[] }
  | { kind: "enum" | "objects"; engine: string; ref: Record<string, Json> }
  | { kind: "game"; engine: string; ref: Record<string, Json>; name?: string; value?: string; icon?: string };
export interface RowsReply { rows: ListRow[]; total: number; note?: string }
export interface EspGroup { engine: string; ref: Record<string, Json>; label: string; color: string; health?: string; health_max?: string; range?: number }
export interface EspShow { box: boolean; name: boolean; distance: boolean; health: boolean; line: boolean }
export interface LookRefs { yaw: Record<string, Json>; pitch: Record<string, Json> }
export interface WorldStatus {
  supported: boolean; camera: boolean; player: boolean; note?: string;
  look?: { needed: boolean; suggestions?: ({ label: string } & LookRefs)[] };
}
export interface WorldFrame {
  camera?: { ok: boolean }; has_player?: boolean; player?: number[]; units_per_meter?: number; note?: string;
  things: { key: number | string; group: number; pos: number[]; health?: number; health_max?: number; name: string }[];
}
export interface ScriptCheck { ok: boolean; line?: number; error?: string }
export interface ScriptLog { lines: { seq: number; id?: string; level?: "info" | "error"; text: string; line?: number }[]; running?: string[]; next?: number }
export interface TraceRow {
  title: string; id?: string; type?: TypeRef | string; member?: string; count: number; per_second: number; first?: number; last?: number;
  args?: Json; result?: Json; caller?: string; only_second?: boolean; note?: string;
}
export interface TraceStatus { running: boolean; seconds_left: number; rows: TraceRow[]; refused: { title: string; why: string }[] }
export interface CodeLink { start: number; end: number; to: { id?: string; type?: TypeRef; member?: string } }
export type CodeReply =
  | { ready: false; note?: string }
  | { ready: true; language: string; title: string; text: string; links?: CodeLink[]; views?: string[]; note?: string; truncated?: boolean };
export type MenuControl = "none" | "slider" | "stepper" | "number" | "dropdown";
export interface MenuInput { name: string; kind: DiscoverParam["kind"]; value: Json; choices?: Choice[] }
/** How the menu looks. The runtime fills in and checks every key (clean_look in look.cpp). */
export interface MenuLook {
  preset: string; theme: string;
  layout: { pages: "left" | "right" | "top" | "bottom"; columns: 1 | 2; details: boolean; split: boolean; height: number; spacing: number };
  colors: { text: string; dim: string; row: string; field: string; line: string };
  corners: number; border: number; row_opacity: number;
  background: {
    kind: "color" | "gradient" | "image"; color: string; color2: string; angle: number; opacity: number;
    texture: "none" | "stripes" | "dots" | "grid"; strength: number; image: string; fit: "stretch" | "fill" | "tile";
  };
  font: { kind: "system" | "file" | "game"; name: string; size: number };
  logo: string;
}
export interface MenuFile { name: string; size: number; kind: "image" | "font" }
export interface MenuFiles { files: MenuFile[]; gameFonts: string[] }
export interface MenuTab { name: string; icon?: string; items: MenuItem[] }
export interface MenuLayout { version: number; title: string; hotkey: string; accent: string; width: number; renderer: "auto" | "desktop" | "imgui" | "unity" | "off"; enabled: boolean; look?: MenuLook; tabs: MenuTab[]; by?: string; note?: string; from?: { title: string; by: string }[] }
export interface MenuStatus {
  renderer: "desktop" | "godot" | "unity" | "imgui" | "in-tab" | "none"; rendererName: string; available: boolean; reason: string; graphics: string;
  overlayBuilt: boolean; enabled: boolean; visible: boolean; hotkey: string; claimed: string; alternative: string;
}
export interface Hint { visible: boolean; key: string; hideKey: string; text: string; tip: string; state: "ready" | "not-ready" | "error" | "off"; color: string }
export interface ResolvedItem {
  type: MenuItemType; id?: string; text?: string; style?: string; tip?: string; enabled?: boolean; available?: boolean; reason?: string;
  hasValue?: boolean; value?: number | string; min?: number; max?: number; step?: number; hotkey?: string; isAction?: boolean; group?: string;
  key?: string; folded?: boolean; help?: string; button?: boolean; control?: MenuControl; choices?: Choice[]; inputs?: MenuInput[];
  // Menu pieces and the player's own choices.
  title?: string; columns?: number; rows?: ListRow[]; total?: number; note?: string;
  spots?: { index: number; name: string; map?: string }[]; back?: boolean;
  on?: boolean; range?: number; size?: number; corner?: string; groups?: EspGroup[]; show?: EspShow;
  favorite?: boolean; pinned?: boolean; ask?: boolean; source?: ListSource; input?: number;
}
export interface Notice { text: string; kind: "info" | "good" | "bad" }
export interface ResolvedMenu { title: string; hotkey: string; accent: string; width: number; look?: MenuLook; place?: { x: number; y: number; scale: number }; notices?: Notice[]; notifications?: boolean; profiles?: string[]; tabs: { name: string; icon?: string; items: ResolvedItem[] }[] }

export interface DumpStatus { busy: boolean; step?: string; folder: string; files?: string[]; notes?: string[]; errors?: string[]; changes?: DumpChanges[]; when?: string }

// What changed since the last game version, one per engine. Changes to what the user's
// features and bindings use come first and carry their name in "yours".
export interface DumpChange { what: "added" | "removed" | "moved" | "changed"; type: string; member?: string; from?: string; to?: string; yours?: string }
export interface DumpChanges {
  folder: string; engine: string; state: "first" | "same" | "changed" | "damaged" | "unavailable";
  since?: string; note?: string; total?: number;
  counts?: { added: number; removed: number; moved: number; changed: number };
  items?: DumpChange[];
}

// ---- sharing menus ----
/** A menu file, or the pack at the end of an exported DLL. Someone else wrote it: check before use. */
export interface MenuPack {
  format: number; kind?: string; seer?: string; made?: string;
  game?: Record<string, unknown>; menu: Record<string, unknown>; features?: unknown[]; offsets?: Record<string, unknown>;
  files?: Record<string, string>;   // name -> base64
}
export interface OpenFeature { name: string; group: string; kind: string; valueType: string; hotkey: string; hotkeyTaken: boolean; have: boolean; code: boolean; problem: string }
export interface OpenCheck {
  title: string; by: string; note: string; from: { title: string; by: string }[]; made: string; seer: string;
  game: { display: string; build: string }; sameGame: boolean; sameBuild: boolean; thisGame: string; thisBuild: string;
  features: OpenFeature[]; pages: string[]; scripts?: { title: string; text: string }[]; room: boolean; hasLook: boolean; problems: string[];
}
export type OpenMode = "add" | "replace" | "look";
export interface OpenResult {
  layout: MenuLayout; ids: string[]; reused: number; skipped: { name: string; why: string }[];
  clearedHotkeys: { name: string; hotkey: string }[]; renamedOffsets: number;
}
export interface UndoInfo { title: string; edited: boolean }
