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

// ---- step 1: Discover, game history, call arguments and menu layout ----
import { createElement } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { inspectorParams, parseArgs } from "../src/tabs/CallDialog";
import { Unusable } from "../src/tabs/Discover";
import { HistoryNote } from "../src/tabs/Home";
import { newTabName, resolve } from "../src/tabs/MenuBuilder";
import type { DiscoverItem, DiscoverReply, FeatureView, GameHistory, GameInfo } from "../src/protocol";

const reasons = [
  "No live object. Load into the world and press Look again.",
  "Read-only.",
  "Needs a value Seer cannot supply: Vector3.",
  "Seer has not found how to call functions in this game.",
];

function mock(options?: { history?: GameHistory["state"]; mainMenu?: boolean }) {
  const backend = new MockBackend(() => {}, options);
  const call = <T>(op: string, args: object = {}) => {
    const reply = backend.handle({ id: 1, op, args });
    assert.ok(reply.ok, `${op}: ${reply.error}`);
    return reply.result as T;
  };
  return { call, stop: () => backend.stop() };
}

test("call boxes turn text into the values the function needs", () => {
  const params = [
    { name: "amount", type: "Int32", kind: "number" as const },
    { name: "scale", type: "Single", kind: "number" as const },
    { name: "silent", type: "Boolean", kind: "bool" as const },
    { name: "who", type: "String", kind: "string" as const },
    { name: "rarity", type: "Rarity", kind: "enum" as const, choices: [{ name: "Common", value: 0 }, { name: "Epic", value: 4 }] },
  ];
  assert.deepEqual(parseArgs(params, ["5", "2.5", "true", "42", "1"]), [5, 2.5, true, "42", 4]);
  assert.deepEqual(parseArgs(params, ["5", "2", "", "", ""]), [5, 2, false, "", 0]);
  assert.throws(() => parseArgs(params, ["abc", "1", "", "", ""]), /amount needs a whole number, like 5\. "abc"/);
  assert.throws(() => parseArgs(params, ["1", "", "", "", ""]), /scale needs a number, like 5 or 2\.5\. .*empty/);
  assert.throws(() => parseArgs(params, ["1.5", "1", "", "", ""]), /amount needs a whole number/);
});

test("the Explorer's parameter strings become call boxes", () => {
  assert.deepEqual(inspectorParams(["Int32 amount", "Boolean silent", "Vector3 at", "FloatProperty rate"]), [
    { name: "amount", type: "Int32", kind: "number" },
    { name: "silent", type: "Boolean", kind: "bool" },
    { name: "at", type: "Vector3", kind: "string" },
    { name: "rate", type: "FloatProperty", kind: "number" },
  ]);
  assert.deepEqual(inspectorParams(1), [{ name: "value 1", type: "", kind: "string" }]);
});

test("a new menu tab gets a name no other tab has", () => {
  assert.equal(newTabName(["Tab 1"]), "Tab 2");
  assert.equal(newTabName(["Main", "Tab 3"]), "Tab 4");
});

test("the menu preview lists ungrouped features first and each group once", () => {
  const f = (id: string, group: string) => ({ id, name: id, group }) as FeatureView;
  const items = resolve([{ type: "all-features" }], [f("a", "Player"), f("b", ""), f("c", "World"), f("d", "Player")]);
  assert.deepEqual(items.map((i) => i.text), ["b", "Player", "a", "d", "World", "c"]);
});

test("unusable rows sit in a closed group that names each reason", () => {
  const items = reasons.map((reason, i) => ({ label: `row ${i}`, owner: "Boss", member: `m${i}`, reason, target: "Boss", usable: false }) as DiscoverItem);
  const html = renderToStaticMarkup(createElement(Unusable, { items }));
  assert.match(html, /<details(?![^>]* open)[^>]*><summary>Not usable right now \(4\)<\/summary>/);
  for (const r of reasons) assert.ok(html.includes(r), r);
  assert.equal(renderToStaticMarkup(createElement(Unusable, { items: [] })), "");
});

test("Start here says what Seer remembers about the game", () => {
  const history: GameHistory = { state: "new", firstSeen: "2026-12-24T12:00:00Z", lastSeen: "2026-12-24T12:00:00Z", launches: 6, changes: [] };
  const note = (over: Partial<GameHistory>) => renderToStaticMarkup(createElement(HistoryNote, {
    history: { ...history, ...over }, game: "Valheim", engine: "Unity (Mono)", offsets: { total: 14, moved: 2, broken: 1 }, onOffsets() {}, onForget() {},
  })).replace(/<[^>]+>/g, "");
  assert.match(note({ state: "waiting" }), /Checking whether Seer has seen this game before\.\.\./);
  assert.match(note({}), /New game\. Seer will remember it from now on\./);
  const same = note({ state: "same" });
  assert.match(same, /Seer has seen this game before\. Valheim, Unity \(Mono\), first seen December 24, 2026, 6 launches\./);
  assert.match(same, /Nothing changed since last time\./);
  const changed = note({ state: "changed", changes: [
    { what: "version", label: "Version", from: "0.220.5", to: "0.221.1" },
    { what: "file", label: "assembly_valheim.dll", from: "", to: "" },
  ] });
  assert.match(changed, /The game was updated since last time\./);
  assert.match(changed, /Version 0\.220\.5 to 0\.221\.1\./);
  assert.match(changed, /Game code changed: assembly_valheim\.dll\./);
  const many = note({ state: "changed", changes: Array.from({ length: 120 }, (_, i) => ({ what: "file" as const, label: `m${i}.dll`, from: "a", to: "b" })) });
  assert.match(many, /Game code changed: m0\.dll, m1\.dll, m2\.dll, m3\.dll, m4\.dll and 115 more\./);
  assert.match(changed, /2 of 14 saved offsets moved and were repaired\. 1 needs a look\./);
});

test("the mock game sends Discover rows and every history state", () => {
  const game = mock();
  const reply = game.call<DiscoverReply>("discover", { engine: "unity" });
  const usable = reply.categories.flatMap((c) => c.items);
  assert.ok(usable.every((i) => i.usable === true && i.reason === "" && i.target && Array.isArray(i.params)));
  assert.deepEqual([...new Set(usable.flatMap((i) => i.params!.map((p) => p.kind)))].sort(), ["bool", "enum", "number", "string"]);
  assert.deepEqual([...new Set(reply.unusable!.map((i) => i.reason))].sort(), [...reasons].sort());
  const give = usable.find((i) => i.member === "AddGold")!;
  assert.equal(typeof game.call<{ result: unknown }>("ref.call", { ref: { engine: "unity", ...give.ref }, args: [5] }).result, "number");
  game.stop();

  const menu = mock({ mainMenu: true });
  const empty = menu.call<DiscoverReply>("discover", { engine: "unity" });
  assert.equal(empty.categories.flatMap((c) => c.items).length, 0);
  assert.ok(empty.unusable!.length > 0);
  menu.stop();

  for (const state of ["waiting", "new", "same", "changed"] as const) {
    const g = mock({ history: state });
    const h = g.call<GameInfo>("game.info").history!;
    assert.equal(h.state, state);
    assert.equal(h.changes.length > 0, state === "changed");
    assert.deepEqual(g.call("game.forget"), { ok: true });
    assert.equal(g.call<GameInfo>("game.info").history!.state, "new");
    g.stop();
  }
});

test("a mock clamp slider moves the lower limit and stops at the upper one", () => {
  const game = mock();
  const def = game.call<{ id: string }>("features.add", { feature: { kind: "clamp", name: "Keep health", value: 80, clamp_min: 10, clamp_max: 90, target: {} } });
  const view = () => game.call<{ features: FeatureView[]; defs: { id: string; clamp_min?: number }[] }>("features.list");
  assert.equal(view().features.find((f) => f.id === def.id)!.value, 10);
  game.call("features.value", { id: def.id, value: 200 });
  assert.equal(view().features.find((f) => f.id === def.id)!.value, 90);
  assert.equal(view().defs.find((f) => f.id === def.id)!.clamp_min, 90);
  game.stop();
});
