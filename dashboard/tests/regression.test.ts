import assert from "node:assert/strict";
import test from "node:test";
import { WsTransport } from "../src/transport/client";
import { MockBackend } from "../src/mock/backend";
import { csp } from "../scripts/csp.mjs";
import { pickMember } from "../src/lib/refs";

test("expired and closed requests cannot reach the socket", async () => {
  let expire!: () => void;
  const sent: string[] = [];
  class Socket {
    static OPEN = 1;
    readyState = 0;
    onopen!: () => void;
    constructor() { socket = this; }
    send(message: string) { sent.push(JSON.parse(message).op); }
    close() {}
  }
  let socket!: Socket;
  const previous = globalThis.WebSocket;
  Object.assign(globalThis, {
    WebSocket: Socket,
    window: { setTimeout(fn: () => void) { expire = fn; return 1; } },
  });
  try {
    const client = new WsTransport("ws://localhost");
    const expired = client.request("expired");
    expire();
    await assert.rejects(expired, /timed out/);
    const live = client.request("live");
    socket.readyState = 1;
    socket.onopen();
    assert.deepEqual(sent, ["live"]);
    client.close();
    await assert.rejects(live, /closed/);
    await assert.rejects(client.request("late"), /closed/);
    assert.deepEqual(sent, ["live"]);
  } finally {
    globalThis.WebSocket = previous;
    Reflect.deleteProperty(globalThis, "window");
  }
});

test("mock features survive edits and reject updates after deletion", () => {
  const backend = new MockBackend(() => {});
  let id = 0;
  const call = (op: string, args = {}, ok = true) => {
    const reply = backend.handle({ id: ++id, op, args });
    assert.equal(reply.ok, ok, op);
    return reply.result as any;
  };
  try {
    const original = call("features.list").defs;
    const feature = structuredClone(original[0]);
    delete feature.id;
    feature.name = "Test";
    const key = call("features.add", { feature }).id;
    assert.ok(key);
    call("features.update", { id: key, patch: { name: "Updated" } });
    assert.equal(call("features.list").defs.find((f: any) => f.id === key).name, "Updated");
    call("features.remove", { id: key });
    call("features.update", { id: key, patch: {} }, false);
    assert.equal(call("features.list").defs.length, original.length);
  } finally { backend.stop(); }
});

import { pickMember } from "../src/lib/refs";

test("Explorer preserves the selected list slot for features and pins", () => {
  const instance = "static:Game.World::Players[1]";
  const picked = pickMember("dotnet", { title: "Player", type: "Game.Player", instance, sections: [] },
    { name: "Health", type: "Int32", kind: "field", editable: true, value: 100 });
  assert.equal(picked?.ref.instance, instance);
  assert.equal(picked?.pin?.entry.instance, instance);
});

import { parseFor } from "../src/lib/num";

test("blank and non-finite input never becomes a number", () => {
  for (const type of ["Int32", "Single", "float"])
    for (const text of ["", "  ", "1,5", "abc", "Infinity", "NaN"])
      assert.throws(() => parseFor(type, text), /number/, `${type} ${JSON.stringify(text)}`);
  assert.equal(parseFor("Int32", " 25 "), 25);
  assert.equal(parseFor("Single", "-1.5"), -1.5);
  assert.equal(parseFor("String", ""), "");
});

test("the page policy lists each inline script by hash and allows no other", () => {
  const policy = csp('<script>a()</script><script type="module">b()\r\n</script>');
  // sha256 of "a()" and of "b()\n", as a browser computes them.
  assert.match(policy, /script-src 'sha256-[^']+' 'sha256-[^']+';/);
  assert.equal(policy, csp('<script>a()</script><script type="module">b()\n</script>'));
  assert.throws(() => csp("<script>\0</script>"), /NUL/);
  assert.doesNotMatch(policy.match(/default-src ([^;]*)/)![1], /unsafe-inline/);
});

import { decodeWire, encodeWire, showValue, stepValue, typedValue } from "../src/lib/num";
import { valueTypeOf } from "../src/lib/refs";

test("64-bit integers cross the wire digit for digit", () => {
  const reply = decodeWire('{"a":76561198000000001,"b":-9223372036854775808,"c":1.2345678901234567,"s":"id 76561198000000001","q":"\\"12345678901234567","n":42,"e":1e300}') as any;
  assert.deepEqual(reply, { a: "76561198000000001", b: "-9223372036854775808", c: 1.2345678901234567, s: "id 76561198000000001", q: "\"12345678901234567", n: 42, e: 1e300 });
  for (const type of ["Int64", "UInt64", "int64"]) {
    const sent = encodeWire({ value: parseFor(type, "18446744073709551615"), name: "x" });
    assert.equal(sent, '{"value":18446744073709551615,"name":"x"}');
  }
  assert.equal(parseFor("Int64", "25"), 25);
});

test("memory writes send text for the text types", () => {
  for (const type of ["string", "wstring", "bytes", "ptr"]) assert.equal(parseFor(type, "90 90"), "90 90");
  assert.equal(parseFor("uint8", "90"), 90);
});

test("only numeric type names are read as numbers", () => {
  for (const type of ["PaintMode", "PointKind", "NameProperty", "ObjectProperty", "Sprint"]) assert.equal(parseFor(type, "Red"), "Red", type);
  for (const type of ["int", "Int32", "uint", "UInt16", "long", "ulong", "short", "byte", "SByte", "float", "Single", "Double", "Decimal", "IntPtr", "IntProperty", "UInt32Property", "ByteProperty", "FloatProperty"])
    assert.equal(parseFor(type, "7"), 7, type);
});

test("the feature value box keeps large values exact and only saves edits", () => {
  const big = "81985529216486895";
  assert.equal(showValue(big), big);
  assert.equal(showValue(2.5), "2.5");
  for (const [text, current] of [[big, big], ["", big], ["abc", 5], ["0.333", 0.3333333], ["5.0", 5]] as const)
    assert.equal(typedValue(text, current), undefined, `${text} over ${current}`);
  assert.equal(typedValue("81985529216486897", big), 81985529216486897n);
  assert.equal(typedValue("7", big), 7);
  assert.equal(stepValue(big, -1), 81985529216486894n);
});

test("64-bit member types keep their type in a saved feature", () => {
  for (const [engine, type, want] of [["unity", "Int64", "int64"], ["unity", "long", "int64"], ["unity", "UInt64", "uint64"], ["unity", "ulong", "uint64"], ["dotnet", "UInt64", "uint64"], ["unreal", "UInt64Property", "uint64"], ["native", "uint64", "uint64"]] as const)
    assert.equal(valueTypeOf(engine, type), want, `${engine} ${type}`);
});

test("picked GDScript and Unreal members keep what the game needs to find them", () => {
  const page = { title: "Hero_0", type: "Pawn", sections: [] };
  const ref = { engine: "godot", node: "/root/Player", script: "res://player.gd", property: "stats:health" };
  assert.deepEqual(pickMember("godot", page, { name: "health", type: "int64", kind: "field", value: 5, ref })?.ref, ref);
  const mute = pickMember("unreal", page, { name: "SetMuted", type: "void", kind: "method", value: null, params: ["bool bMuted"] });
  assert.deepEqual([mute?.ref, mute?.boolArg], [{ engine: "unreal", class: "Pawn", function: "SetMuted" }, true]);
});

import { rangePatch, rangeText } from "../src/lib/range";

test("editing a clamp feature moves the bounds the game uses", () => {
  const def = { name: "c", kind: "clamp" as const, value: 80, min: 0, max: 100, step: 1, clamp_min: 10, clamp_max: 90, target: {} };
  const shown = rangeText(def);
  assert.deepEqual(shown, { min: "10", max: "90", step: "1" });
  assert.deepEqual(rangePatch(def, shown), {});
  assert.deepEqual(rangePatch(def, { ...shown, max: "500" }), { max: 500, clamp_max: 500 });
  assert.deepEqual(rangePatch(def, { ...shown, max: "50" }), { max: 50, clamp_max: 50, value: 50 });
  assert.throws(() => rangePatch(def, { ...shown, min: "95" }), /above/);
  assert.throws(() => rangePatch(def, { ...shown, min: "" }), /not a number/);
});

import { hotkeyFrom } from "../src/lib/hotkey";

test("captured hotkeys are ones the game can parse", () => {
  const press = (key: string, code: string, shiftKey = false) => hotkeyFrom({ key, code, shiftKey, ctrlKey: false, altKey: false });
  assert.equal(press("!", "Digit1", true), "Shift+1");
  assert.equal(press("a", "KeyQ"), "A");
  assert.equal(press("\u0444", "KeyA"), "A");
  assert.equal(press("7", "Numpad7"), "Num7");
  assert.equal(press("Home", "Numpad7"), "Home");
  assert.equal(press("ArrowUp", "ArrowUp"), "Up");
  assert.equal(press("F24", "F24"), "F24");
  assert.equal(press("Shift", "ShiftLeft", true), undefined);
  for (const [key, code] of [["-", "Minus"], ["`", "Backquote"], ["CapsLock", "CapsLock"], ["+", "NumpadAdd"], ["F25", "F25"]])
    assert.equal(press(key, code), null, key);
});

import { fetchExport } from "../src/tabs/ExportDialog";

test("export refuses a response that is not a DLL", async () => {
  const previous = globalThis.fetch;
  Object.assign(globalThis, { location: { href: "http://127.0.0.1/" } });
  try {
    globalThis.fetch = async () => new Response("<!doctype html>");
    await assert.rejects(fetchExport(), /not a DLL/);
    globalThis.fetch = async () => new Response("MZ rest");
    assert.equal((await fetchExport()).size, 7);
  } finally {
    globalThis.fetch = previous;
    Reflect.deleteProperty(globalThis, "location");
  }
});

test("requests after a dropped socket fail at once and are never sent later", async () => {
  const sent: string[] = [];
  let socket!: { readyState: number; onopen(): void; onclose(e: { code: number }): void };
  class Socket {
    static OPEN = 1;
    readyState = 0;
    onopen!: () => void;
    onclose!: (e: { code: number }) => void;
    constructor() { socket = this; }
    send(message: string) { sent.push(JSON.parse(message).op); }
    close() {}
  }
  const previous = { WebSocket: globalThis.WebSocket, fetch: globalThis.fetch };
  Object.assign(globalThis, { WebSocket: Socket, window: { setTimeout: () => 1 }, fetch: () => new Promise(() => {}) });
  try {
    const client = new WsTransport("ws://localhost");
    socket.onopen();
    socket.onclose({ code: 1006 });
    await assert.rejects(client.request("write"), /not connected/);
    socket.readyState = 1;
    socket.onopen();
    assert.deepEqual(sent, []);
    client.close();
  } finally {
    Object.assign(globalThis, previous);
    Reflect.deleteProperty(globalThis, "window");
  }
});
