// Message shapes shared by the DLL server, the mock backend and the UI.
// Requests: {id, op, args}. Replies: {id, ok, result | error}. Events: {event, data}.

export type Json = null | boolean | number | string | Json[] | { [k: string]: Json };

export interface Request { id: number; op: string; args?: unknown }
export interface Reply { id: number; ok: boolean; result?: unknown; error?: string }
export interface EventMsg { event: string; data: unknown }

export type Status = "ok" | "healed" | "pending" | "broken";
export type EngineId = "unity" | "unreal" | "godot" | "native";

export interface Settings {
  accent: string;
  theme: "dark" | "light";
  repairPolicy: "auto" | "ask";
  idleMinutes: number;
  keyDashboard: string;
  keyRepair: string;
  port: number;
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
}

export interface Inspection { title: string; type: string; address?: string; sections: { name: string; members: Member[] }[] }

export interface ClassRow { id: string; name: string; ns: string; assembly: string }

export interface LogLine { seq: number; time: string; level: "debug" | "info" | "warn" | "error"; tag: string; text: string }

export interface Watch { id: number; label: string; expr: string; type: string; engineRef: unknown; value: Json }

export interface HookRow { name: string; target: string; enabled: boolean; error: string }

export type FeatureKind = "freeze" | "set" | "patch" | "call" | "scale" | "clamp";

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
  value: number;
  min: number;
  max: number;
  step: number;
  hotkey: string;
  isAction: boolean;
}

// What "Save as feature" sends. target is a native ref or an engine ref.
export interface FeatureDef {
  id?: string;
  name: string;
  description?: string;
  group?: string;
  kind: FeatureKind;
  value_type?: string;
  value?: number;
  min?: number;
  max?: number;
  step?: number;
  hotkey?: string;
  bytes?: string;
  clamp_min?: number;
  clamp_max?: number;
  args?: Json[];
  target: Record<string, Json>;
}

export interface ChainStep { address: string; value: string | null }
