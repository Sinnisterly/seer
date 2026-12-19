// A tiny fake address space for the native mock: an exe image, a heap with a
// World and a Player, and the pointer chain [ExampleGame.exe+0xC030]+0x8 -> Player.

export const EXE_BASE = 0x140000000;
export const EXE_SIZE = 0x20000;
export const HEAP_BASE = 0x1f0a0000;
export const WORLD = HEAP_BASE;
export const PLAYER = HEAP_BASE + 0x10000;
export const NAME_STR = HEAP_BASE + 0x20000;

export interface Module { name: string; base: number; size: number }

export const modules: Module[] = [
  { name: "ExampleGame.exe", base: EXE_BASE, size: EXE_SIZE },
  { name: "version.dll", base: 0x7ffb_1000_0000, size: 0x370000 },
  { name: "KERNEL32.DLL", base: 0x7ffb_3a00_0000, size: 0xc2000 },
  { name: "ntdll.dll", base: 0x7ffb_3c00_0000, size: 0x1f8000 },
  { name: "d3d11.dll", base: 0x7ffb_2200_0000, size: 0x260000 },
];

interface Region { base: number; bytes: Uint8Array }
const regions: Region[] = [];

function region(base: number, size: number) {
  const r = { base, bytes: new Uint8Array(size) };
  regions.push(r);
  return r;
}

// Deterministic filler so hex views look like real code and data.
let seed = 0x1234567;
function rnd() {
  seed = (seed * 1103515245 + 12345) & 0x7fffffff;
  return seed;
}

const exe = region(EXE_BASE, EXE_SIZE);
for (let i = 0; i < EXE_SIZE; i++) exe.bytes[i] = i < 0x400 ? 0 : rnd() & 0xff;
exe.bytes.set([0x4d, 0x5a, 0x90, 0x00], 0); // MZ
// Player.TakeDamage at +0x1480 (healed), GetPlayer at +0x1500, World.Instance load at +0x1600
exe.bytes.set([0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xcb, 0x48, 0x8d, 0x0d, 0x71, 0xab, 0x00, 0x00, 0x29, 0x53, 0x10, 0x8b, 0x43, 0x10, 0x48, 0x83, 0xc4, 0x20, 0x5b, 0xc3], 0x1480);
exe.bytes.set([0x48, 0x8b, 0x05, 0x29, 0xaa, 0x00, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x05, 0x48, 0x8b, 0x40, 0x08, 0xc3], 0x1500);
const heap = region(HEAP_BASE, 0x21000);

const dv = (r: Region) => new DataView(r.bytes.buffer);
function setPtr(addr: number, v: number) {
  const r = find(addr, 8)!;
  dv(r).setBigUint64(addr - r.base, BigInt(v), true);
}
setPtr(EXE_BASE + 0xc030, WORLD);
setPtr(WORLD + 0x8, PLAYER);
dv(heap).setUint32(WORLD - HEAP_BASE + 0x10, 3, true); // level
setPtr(PLAYER + 0x0, EXE_BASE + 0x9a40); // vtable
dv(heap).setFloat32(PLAYER - HEAP_BASE + 0x10, 100, true); // health
dv(heap).setFloat32(PLAYER - HEAP_BASE + 0x14, 5.5, true); // speed
dv(heap).setInt32(PLAYER - HEAP_BASE + 0x18, 30, true); // ammo
dv(heap).setUint8(PLAYER - HEAP_BASE + 0x1c, 0); // god mode
setPtr(PLAYER + 0x20, NAME_STR);
new TextEncoder().encodeInto("Hero of Mockland\0", heap.bytes.subarray(NAME_STR - HEAP_BASE));

function find(addr: number, n: number): Region | undefined {
  return regions.find((r) => addr >= r.base && addr + n <= r.base + r.bytes.length);
}

export function read(addr: number, n: number): Uint8Array | null {
  const r = find(addr, n);
  return r ? r.bytes.slice(addr - r.base, addr - r.base + n) : null;
}

export function write(addr: number, data: Uint8Array): boolean {
  const r = find(addr, data.length);
  if (!r) return false;
  r.bytes.set(data, addr - r.base);
  return true;
}

export function readPtr(addr: number): number | null {
  const b = read(addr, 8);
  return b ? Number(new DataView(b.buffer).getBigUint64(0, true)) : null;
}

export type ValueType = "int8" | "uint8" | "int16" | "int32" | "uint32" | "int64" | "float" | "double" | "bool" | "ptr" | "string" | "bytes";

export function readValue(addr: number, type: string): number | boolean | string | null {
  const size: Record<string, number> = { int8: 1, uint8: 1, bool: 1, int16: 2, int32: 4, uint32: 4, float: 4, int64: 8, double: 8, ptr: 8 };
  if (type === "string") {
    const b = read(addr, 64);
    if (!b) return null;
    const end = b.indexOf(0);
    return new TextDecoder().decode(b.subarray(0, end < 0 ? 64 : end));
  }
  const n = size[type] ?? 4;
  const b = read(addr, n);
  if (!b) return null;
  const v = new DataView(b.buffer);
  switch (type) {
    case "int8": return v.getInt8(0);
    case "uint8": return v.getUint8(0);
    case "bool": return v.getUint8(0) !== 0;
    case "int16": return v.getInt16(0, true);
    case "int32": return v.getInt32(0, true);
    case "uint32": return v.getUint32(0, true);
    case "int64": return Number(v.getBigInt64(0, true));
    case "double": return v.getFloat64(0, true);
    case "ptr": return "0x" + v.getBigUint64(0, true).toString(16).toUpperCase();
    default: return Math.round(v.getFloat32(0, true) * 1000) / 1000;
  }
}

export function writeValue(addr: number, type: string, value: unknown): boolean {
  if (type === "bytes") {
    const bytes = String(value).trim().split(/\s+/).map((h) => parseInt(h, 16));
    if (bytes.some((b) => Number.isNaN(b) || b < 0 || b > 255)) return false;
    return write(addr, new Uint8Array(bytes));
  }
  const num = typeof value === "boolean" ? (value ? 1 : 0) : Number(value);
  if (Number.isNaN(num)) return false;
  const size: Record<string, number> = { int8: 1, uint8: 1, bool: 1, int16: 2, int32: 4, uint32: 4, float: 4, int64: 8, double: 8 };
  const buf = new Uint8Array(size[type] ?? 4);
  const v = new DataView(buf.buffer);
  switch (type) {
    case "int8": v.setInt8(0, num); break;
    case "uint8": case "bool": v.setUint8(0, num ? (type === "bool" ? 1 : num) : 0); break;
    case "int16": v.setInt16(0, num, true); break;
    case "int32": v.setInt32(0, num, true); break;
    case "uint32": v.setUint32(0, num >>> 0, true); break;
    case "int64": v.setBigInt64(0, BigInt(Math.trunc(num)), true); break;
    case "double": v.setFloat64(0, num, true); break;
    default: v.setFloat32(0, num, true);
  }
  return write(addr, buf);
}

export const hex = (v: number) => "0x" + v.toString(16).toUpperCase();

export function parseNum(s: string): number | null {
  const t = s.trim();
  if (/^#-?\d+$/.test(t)) return parseInt(t.slice(1), 10);
  if (/^(0x)?[0-9a-f]+$/i.test(t)) return parseInt(t.replace(/^0x/i, ""), 16);
  return null;
}

// Same address language as the DLL: hex, Module+off, [ptr], target names.
export function evaluate(text: string, targetAddr: (name: string) => number | null | undefined): number {
  let i = 0;
  const s = text;
  const ws = () => { while (i < s.length && /\s/.test(s[i])) i++; };
  const term = (): number => {
    ws();
    if (s[i] === "[") {
      i++;
      const inner = expr();
      ws();
      if (s[i] !== "]") throw new Error("missing ]");
      i++;
      const p = readPtr(inner);
      if (p == null) throw new Error(`could not read a pointer at ${hex(inner)}`);
      return p;
    }
    const start = i;
    while (i < s.length && !"+-] \t".includes(s[i])) i++;
    let tok = s.slice(start, i);
    if (!tok) throw new Error("empty address");
    if (tok.startsWith("target:")) tok = tok.slice(7);
    const t = targetAddr(tok);
    if (t !== undefined) {
      if (t === null) throw new Error(`target ${tok} is broken`);
      return t;
    }
    if (/\.(exe|dll)$/i.test(tok)) {
      const m = modules.find((x) => x.name.toLowerCase() === tok.toLowerCase());
      if (!m) throw new Error(`module ${tok} is not loaded`);
      return m.base;
    }
    const v = parseNum(tok);
    if (v == null) throw new Error(`"${tok}" is not an address, module or target`);
    return v;
  };
  const expr = (): number => {
    let v = term();
    for (;;) {
      ws();
      if (s[i] === "+" || s[i] === "-") {
        const op = s[i++];
        const r = term();
        v = op === "+" ? v + r : v - r;
      } else return v;
    }
  };
  const v = expr();
  ws();
  if (i !== s.length) throw new Error("could not read the end of the address");
  return v;
}
