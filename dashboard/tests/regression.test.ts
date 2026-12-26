import assert from "node:assert/strict";
import test from "node:test";
import { WsTransport } from "../src/transport/client";
import { MockBackend } from "../src/mock/backend";
import { csp } from "../scripts/csp.mjs";
import { pickMember } from "../src/lib/refs";
import { readFileSync } from "node:fs";
import type { FeatureDef, FeatureView, MenuItem, ResolvedItem } from "../src/protocol";
import { dragItem, indented, moveItem, parseChoices, resolve, stylesFor } from "../src/lib/menu";
import { stepped } from "../src/lib/num";
import { MenuPreview } from "../src/tabs/MenuPreview";
import { PieceRow } from "../src/tabs/MenuPieces";
import type { DiscoverParam } from "../src/protocol";
import { MENU_ICONS, svgPath } from "../src/lib/menuIcons";
import { plainName, sendFile, usedFiles } from "../src/lib/menuFiles";
import { applyLayout, applyTheme, contrast, DEFAULT_LOOK, fillLook, LAYOUTS, readability, THEMES } from "../src/lib/menuLooks";
import { ParamFields } from "../src/tabs/CallDialog";
import { ChoicesEditor, choiceRows, featureParams } from "../src/tabs/dialogs";
import type { Member } from "../src/protocol";
import { fromBase64, kindWords, MAX_PACK, menuFileName, openedIds, packFileNames, plainBuild, planFiles, readPack, readyText, reviewState } from "../src/lib/menuShare";
import { EXAMPLES, indentAt, packScripts } from "../src/lib/scripts";
import type { ScriptCheck, ScriptLog } from "../src/protocol";
import { argsText, sortTrace, traceRef } from "../src/lib/trace";
import type { TraceStatus } from "../src/protocol";
import { newPiece, pieceProblem, typedRows, worldBlock } from "../src/lib/pieces";
import { codeLines } from "../src/lib/code";
import { CodeLine } from "../src/tabs/CodeDialog";
import { featureExtras } from "../src/tabs/dialogs";
import type { CodeReply, ResolvedMenu, RowsReply, WorldFrame, WorldStatus } from "../src/protocol";
import type { MenuLayout, MenuPack, OpenCheck, OpenResult } from "../src/protocol";
import { emptyShape, shapeArgs } from "../src/lib/shape";
import type { ShapeReply } from "../src/protocol";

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

import { fetchExport } from "../src/tabs/ShareDialog";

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
import { Changes } from "../src/tabs/Dumper";
import { choicesFor, fileHint, groupFiles } from "../src/lib/dump";
import { dumpResult, mockChanges, type MockOptions } from "../src/mock/selffind";
import type { DumpChanges, DumpStatus, GameInfo } from "../src/protocol";
import { AddMenu, BuilderRow, newTabName } from "../src/tabs/MenuBuilder";
import type { DiscoverItem, DiscoverReply, FeatureView, GameHistory, GameInfo } from "../src/protocol";

const reasons = [
  "No live object. Load into the world and press Look again.",
  "Read-only.",
  "Needs a value Seer cannot supply: Vector3.",
  "Seer has not found how to call functions in this game.",
];

function mock(options?: MockOptions) {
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
    history: { ...history, ...over }, game: "Valheim", engine: "Unity (Mono)", offsets: { total: 14, moved: 2, broken: 1 }, onOffsets() {}, onForget() {}, onDump() {},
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

// ---- menu basics ----

const feat = (id: string, over: Partial<FeatureView> = {}): FeatureView => ({
  id, name: id, description: "", group: "", kind: "freeze", valueType: "float", enabled: false, available: true, reason: "",
  hasValue: true, value: 1, min: 0, max: 10, step: 1, hotkey: "", isAction: false, ...over,
});

test("the dashboard resolves menu rows as the runtime does", () => {
  const feats = [feat("a", { group: "Player" }), feat("b"), feat("c", { group: "Player", available: false, reason: "load into the world first" }),
    feat("call", { kind: "call", hasValue: false, isAction: true })];
  const defs: FeatureDef[] = [
    { id: "a", name: "a", kind: "freeze", target: {}, choices: [{ name: "One", value: 1 }] },
    { id: "call", name: "call", kind: "call", target: {}, args: [1, 2, "x"], params: [
      { name: "fixed", kind: "number", ask: false }, { name: "asked", kind: "number", ask: true }, { name: "note", kind: "string", ask: true },
    ] },
  ];
  const all = resolve([{ type: "all-features" }], feats, defs);
  assert.deepEqual(all.map((r) => r.type), ["feature", "feature", "section", "feature", "feature"]);
  assert.equal(all[2].text, "Player");
  assert.equal(all[2].folded, false);
  assert.ok(all[2].key);
  assert.equal(all[4].reason, "Not available: load into the world first.");

  const rows = resolve([
    { type: "feature", id: "a" },
    { type: "feature", id: "a", style: "dropdown", help: "h" },
    { type: "feature", id: "b", style: "dropdown" },
    { type: "feature", id: "b", style: "stepper" },
    { type: "feature", id: "b", style: "number" },
    { type: "feature", id: "b", style: "toggle-only" },
    { type: "feature", id: "b", style: "button" },
    { type: "feature", id: "call" },
    { type: "feature", id: "nope" },
    { type: "section", text: "S", folded: true },
    { type: "subtab", text: "P" },
    { type: "reset", text: "R" },
  ], feats, defs);
  assert.deepEqual(rows.slice(0, 8).map((r) => r.control), ["dropdown", "dropdown", "number", "stepper", "number", "none", "slider", "none"]);
  assert.deepEqual(rows.slice(0, 8).map((r) => r.button), [false, false, false, false, false, false, true, true]);
  assert.equal(rows[1].help, "h");
  assert.deepEqual(rows[1].choices, [{ name: "One", value: 1 }]);
  assert.deepEqual(rows[7].inputs, [{ name: "asked", kind: "number", value: 2 }, { name: "note", kind: "string", value: "x" }]);
  assert.equal(rows[8].reason, "Not available: this feature was deleted.");
  assert.equal(rows[9].folded, true);
  assert.ok(rows[9].key && rows[10].key && rows[9].key !== rows[10].key);
  assert.equal(rows[11].type, "reset");
});

test("the preview draws every row type and control with labels", () => {
  const menu = JSON.parse(readFileSync(new URL("./dashboard_menu_rows.json", import.meta.url), "utf8"));
  const html = renderToStaticMarkup(createElement(MenuPreview, { ...menu, onAct: () => {} }));
  for (const text of ["A heading", "A line of text", "Higher is faster", "Page one", "Page two", "Open section", "Folded section",
    "Not available: load into the world first.", "Reset to defaults", "Easy", "Common", "9007199254740993"]) assert.ok(html.includes(text), text);
  assert.ok(!html.includes("Hidden until opened"), "folded rows are hidden");
  assert.ok(!html.includes("Only on page two"), "other pages are hidden");
  for (const label of ["Speed value", "Lower Stamina", "Raise Stamina", "Coins value", "Difficulty value"]) assert.ok(html.includes(`aria-label="${label}"`), label);
  for (const input of ["amount", "quiet", "item", "rarity"]) assert.match(html, new RegExp(`<label[^>]*>(<input[^>]*>)?<span>${input}</span>`));
  assert.match(html, /<button[^>]*aria-label="Button style"[^>]*>Run<\/button>/);
  assert.match(html, /aria-expanded="false"[^>]*>.{0,80}Folded section/);
  // The value is not one of the choices, so its number shows.
  assert.match(html, /<option value="7" disabled="" selected="">7<\/option>/);
});

test("sections and subtabs take their rows when moved", () => {
  const rows = (s: string) => s.split(" ").map((x) => ({ type: x[0] === "S" ? "section" : x[0] === "P" ? "subtab" : "text", text: x }) as MenuItem);
  const after = (s: string, at: number, dir: 1 | -1) => moveItem(rows(s), at, dir)?.items.map((x) => x.text).join(" ");
  assert.equal(after("a S1 b S2 c", 3, -1), "a S2 c S1 b", "swaps whole sections");
  assert.equal(after("a S1 b S2 c", 1, 1), "a S2 c S1 b");
  assert.equal(after("a S1 b", 1, -1), "S1 b a", "steps over a loose row");
  assert.equal(after("S1 b P1 c S2 d", 0, 1), "P1 c S1 b S2 d", "a new page's loose rows are not swallowed");
  assert.equal(after("a P1 b S1 c P2 d", 5, -1), "a P2 d P1 b S1 c");
  assert.equal(after("a P1 b P2 d", 1, 1), "a P2 d P1 b");
  assert.equal(after("a P1 b", 1, -1), undefined, "the first page has no page to swap with");
  assert.equal(after("P1 b", 0, 1), undefined);
  assert.equal(after("a b", 1, -1), "b a");
  assert.equal(after("S1 a", 0, 1), undefined);
  assert.deepEqual(indented(rows("a S1 b c P1 d S2 e")), [false, false, true, true, false, false, false, true]);
});

test("only the styles that work for a feature are offered", () => {
  const styles = (f: FeatureView) => stylesFor(f).map((s) => s.value);
  assert.deepEqual(styles(feat("v")), ["", "stepper", "number", "dropdown", "toggle-only", "button"]);
  assert.deepEqual(styles(feat("s", { kind: "set", isAction: true })), ["", "stepper", "number", "dropdown", "toggle-only"]);
  assert.deepEqual(styles(feat("t", { kind: "toggle", hasValue: false })), ["", "button"]);
  assert.deepEqual(styles(feat("c", { kind: "call", hasValue: false, isAction: true })), [""]);
});

test("choices keep 64-bit numbers exact and refuse half-filled rows", () => {
  assert.deepEqual(parseChoices([{ name: " Big ", value: "9007199254740993" }, { name: "", value: "" }]), [{ name: "Big", value: 9007199254740993n }]);
  assert.throws(() => parseChoices([{ name: "x", value: "" }]), /number/);
  assert.throws(() => parseChoices([{ name: "", value: "1" }]), /name/);
  assert.throws(() => parseChoices(Array.from({ length: 65 }, (_, i) => ({ name: "n", value: String(i) }))), /64/);
  assert.equal(stepped("9007199254740993", 1, 1, 0, 1e19), 9007199254740994n);
  assert.equal(stepped(0.2, 1, 0.1, 0, 1), 0.3);
  assert.equal(stepped(1, 1, 1, 0, 1), 1);
});

test("the mock takes inputs, reset and typing", () => {
  const backend = new MockBackend(() => {});
  let id = 0;
  const call = (op: string, args = {}, ok = true) => {
    const reply = backend.handle({ id: ++id, op, args });
    assert.equal(reply.ok, ok, `${op} ${reply.error ?? ""}`);
    return reply.result as any;
  };
  try {
    const rows = () => call("menu.resolved").menu.tabs.flatMap((t: any) => t.items) as ResolvedItem[];
    const seen = rows();
    for (const type of ["section", "subtab", "reset", "header", "text", "separator", "feature"]) assert.ok(seen.some((r) => r.type === type), type);
    for (const control of ["none", "slider", "stepper", "number", "dropdown"]) assert.ok(seen.some((r) => r.control === control), control);
    for (const kind of ["number", "bool", "string", "enum"]) assert.ok(seen.some((r) => r.inputs?.some((i) => i.kind === kind)), kind);
    assert.ok(seen.some((r) => r.available === false && r.reason?.startsWith("Not available: ")));
    assert.ok(seen.some((r) => r.help));

    const give = () => rows().find((r) => r.inputs?.length)!;
    const before = give().inputs!;
    call("menu.act", { op: "input", id: give().id, index: 0, value: 42 });
    assert.equal(give().inputs![0].value, 42);
    call("menu.act", { op: "input", id: give().id, index: before.length, value: 1 }, false);
    call("menu.act", { op: "input", id: give().id, index: 0, value: "lots" }, false);
    const slider = () => rows().find((r) => r.control === "slider" && r.available)!;
    const was = slider().value;
    call("menu.act", { op: "value", id: slider().id, value: 3 });
    const on = slider().enabled;
    call("menu.act", { op: "enabled", id: slider().id, on: !on });
    call("menu.act", { op: "reset" });
    assert.equal(slider().value, was);
    assert.equal(slider().enabled, !on, "reset does not switch features");
    assert.deepEqual(give().inputs, before);
    call("menu.act", { op: "typing", on: true });
  } finally {
    backend.stop();
  }
});

test("the feature dialogs edit dropdown choices and which inputs players change", () => {
  const params: DiscoverParam[] = [{ name: "amount", type: "int", kind: "number" }, { name: "kind", type: "K", kind: "enum", choices: [{ name: "Big", value: "9007199254740993" }] }];
  assert.deepEqual(featureParams(params, [true]), [
    { name: "amount", kind: "number", ask: true },
    { name: "kind", kind: "enum", ask: false, choices: [{ name: "Big", value: 9007199254740993n }] },
  ]);
  const fields = renderToStaticMarkup(createElement(ParamFields, { params, text: [], onChange: () => {}, ask: [true, false], onAsk: () => {} }));
  assert.equal(fields.match(/Let the player change this/g)!.length >= 2, true);
  assert.ok(!renderToStaticMarkup(createElement(ParamFields, { params, text: [], onChange: () => {} })).includes("Let the player"));
  const editor = renderToStaticMarkup(createElement(ChoicesEditor, { rows: [{ name: "Easy", value: "0" }], onChange: () => {} }));
  for (const part of ['aria-label="Choice 1 name"', 'aria-label="Choice 1 number"', 'aria-label="Remove choice 1"', "Add a choice", 'value="Easy"']) assert.ok(editor.includes(part), part);
});

test("menu test rows use only fields the runtime sends", () => {
  type Row = Record<string, unknown> & { type: string };
  const rows = (path: string): Row[] => {
    const m = JSON.parse(readFileSync(new URL(path, import.meta.url), "utf8"));
    return (m.menu ?? m).tabs.flatMap((t: { items: Row[] }) => t.items);
  };
  const real = new Map(rows("../../tests/host/menu_rows.json").map((r) => [r.type, Object.keys(r).sort()]));
  for (const file of ["./dashboard_menu_rows.json", "../../tests/managed/menu_rows_fixture.json"])
    for (const r of rows(file)) assert.deepEqual(Object.keys(r).filter((k) => !real.get(r.type)?.includes(k)), [], `${file}: ${r.type} ${r.id ?? ""}`);
  const all = rows("../../tests/host/menu_rows.json") as never;
  const html = renderToStaticMarkup(createElement(MenuPreview, { title: "T", hotkey: "F1", accent: "", width: 380, tabs: [{ name: "Main", items: all }], onAct: () => {} }));
  assert.match(html, /gm-section/);
});

test("A value with named choices is saved with them, on its current one", () => {
  const choices = [{ name: "Calm", value: 0 }, { name: "Angry", value: 7 }];
  const member = (more: Partial<Member>) => ({ name: "mood", type: "Mood", kind: "field", editable: true, value: "Angry", choices, ...more }) as Member;
  const insp = { title: "Hero", type: "Game.Hero", instance: "obj:1", sections: [] };
  const picked = pickMember("unity", insp, member({}))!;
  assert.deepEqual(picked.choices, choices);
  assert.equal(picked.value, 7);
  assert.equal(picked.valueType, "int32");
  assert.equal(pickMember("unity", insp, member({ choices: [{ name: "Huge", value: 2 ** 40 }] }))!.valueType, "int64");
  const unreal = pickMember("unreal", insp, member({ type: "ByteProperty", offset: "0x10", value: 0 }))!;
  assert.deepEqual([unreal.choices, unreal.value, unreal.valueType], [choices, 0, "uint8"]);
  // Discover hands over a setter's choices as they are, which may be too many for a dropdown.
  assert.equal(choiceRows(Array.from({ length: 65 }, (_, i) => ({ name: `V${i}`, value: i }))).length, 0);
  assert.equal(choiceRows(choices).length, 2);
});

test("the Dumper offers what each engine can do, C++ first for Unreal", () => {
  const titles = (engine: string) => choicesFor(engine).map((c) => c.id);
  assert.deepEqual(titles("ue5"), ["cpp", "code", "ida", "usmap", "native"]);
  assert.deepEqual(titles("ue3"), ["cpp", "code", "ida", "usmap", "native"]);
  assert.deepEqual(titles("unity-il2cpp"), ["code", "ida", "native"]);
  for (const engine of ["unity-mono", "godot", "dotnet"]) assert.deepEqual(titles(engine), ["code", "native"]);
  assert.deepEqual(titles("native"), ["native"]);
  assert.ok(choicesFor("native")[0].on);
  assert.deepEqual(choicesFor("ue5").filter((c) => c.on).flatMap((c) => c.formats), ["sdk", "offsets", "code", "ida"]);
});

test("every dumped file says what to open it with, and an SDK is one line", () => {
  for (const engine of ["ue5", "ue4", "unity-il2cpp", "unity-mono", "godot", "dotnet", "native"]) {
    const { files } = dumpResult(engine, ["code", "ida", "sdk", "offsets", "usmap", "metadata", "native"], "changed");
    for (const f of files) assert.ok(fileHint(f), `${engine}: ${f}`);
  }
  const unreal = groupFiles(["unreal/sdk/a.hpp", "unreal/sdk/b.hpp", "unreal/offsets.json"]);
  assert.deepEqual(unreal.map(([dir, list]) => [dir, list.map((f) => f.name)]), [["unreal", ["offsets.json", "sdk/ (2 files)"]]]);
});

test("the Dumper shows the user's changes first and a sentence when there is nothing to compare", () => {
  const show = (state: DumpChanges["state"]) => renderToStaticMarkup(createElement(Changes, { results: [mockChanges("mono", "Unity (Mono)", state)] })).replace(/<[^>]+>/g, "");
  const changed = show("changed");
  assert.match(changed, /What changed since version 1\.4\.1\.0/);
  assert.match(changed, /Infinite health: PlayerHealth\.currentHealth moved from 0x30 to 0x38/);
  assert.ok(changed.indexOf("Your features and bindings") < changed.indexOf("Game.Economy.Shop added"));
  assert.match(show("same"), /Nothing changed since version 1\.4\.1\.0\./);
  assert.match(show("first"), /nothing to compare yet/);
  assert.match(show("damaged"), /was damaged/);
  assert.match(show("unavailable"), /no types/);
});

test("the mock dump writes only what was asked, keeps the old request and reports a failed format", () => {
  const { call, stop } = mock({ engine: "ue5", failed: true });
  assert.equal(call<GameInfo>("game.info").engine, "ue5");
  assert.ok(call<DumpStatus>("dump.run", { formats: ["sdk"] }).busy);
  stop();
  const some = dumpResult("ue5", ["sdk"], "first");
  assert.ok(some.files.includes("unreal/sdk/Engine.hpp") && !some.files.includes("unreal/offsets.json") && !some.files.includes("native/strings.txt"));
  assert.equal(dumpResult("ue5", ["usmap"], "first", true).errors.length, 1);
  const old = mock();
  assert.ok(old.call<DumpStatus>("dump.run", { parts: ["native"] }).busy);
  old.stop();
});

test("the game menu and the dashboard draw the same icons", () => {
  const hpp = readFileSync(new URL("../../runtime/overlay/icons.hpp", import.meta.url), "utf8");
  const game = Object.fromEntries([...hpp.matchAll(/\{ "(\w+)", "([^"]*)" \},/g)].map((m) => [m[1], m[2]]));
  assert.deepEqual(game, MENU_ICONS);
  assert.equal(Object.keys(game).length, 30);
  for (const path of Object.values(game))
    assert.match(path, /^(?:(?:[ML] [\d.]+ [\d.]+|Z|O [\d.]+ [\d.]+ [\d.]+)(?: |$))+$/);
});

test("themes are readable and a layout and a theme leave each other alone", () => {
  const menu = { version: 1, title: "T", hotkey: "F1", accent: "#123456", width: 500, renderer: "auto" as const, enabled: false, tabs: [] };
  for (const t of THEMES) {
    const look = applyTheme(menu, t.id).look!;
    for (const text of [look.colors.text, look.colors.dim]) assert.ok(readability(look, text) >= 4.5, `${t.id} ${text}`);
    assert.ok(contrast(t.accent, look.background.color) >= 4.5, `${t.id} accent`);
    assert.deepEqual(fillLook(look), look, t.id);
  }
  assert.ok(THEMES.filter((t) => t.skin.background.kind === "gradient" || t.skin.background.texture !== "none").length >= 2);
  for (const l of LAYOUTS) {
    const themed = applyTheme(menu, "paper"), placed = applyLayout(themed, l.id);
    assert.deepEqual([placed.accent, placed.look!.colors, placed.look!.background, placed.look!.font, placed.look!.layout.spacing],
      [themed.accent, themed.look!.colors, themed.look!.background, themed.look!.font, themed.look!.layout.spacing]);
    const again = applyTheme(placed, "ember");
    assert.equal(again.width, l.width);
    assert.deepEqual({ ...again.look!.layout, spacing: 0 }, { ...placed.look!.layout, spacing: 0 });
  }
  assert.deepEqual(fillLook(undefined), DEFAULT_LOOK);
  assert.equal(fillLook({ corners: 999, layout: { columns: 7, height: 10 }, colors: { text: "red" } }).corners, 24);
});

test("the preview follows the look: pages, details, panels, columns, icons, logo and background", () => {
  const menu = { version: 1, title: "T", hotkey: "F1", accent: "#123456", width: 380, renderer: "auto" as const, enabled: false, tabs: [] };
  const look = applyLayout(applyTheme(menu, "midnight"), "panels").look!;
  look.logo = "logo-a.png";
  Object.assign(look.background, { kind: "gradient", color: "#0B1026", color2: "#251650", angle: 135, texture: "dots" });
  const items = [{ type: "feature", id: "a", text: "Speed", help: "How fast you run.", enabled: false }] as ResolvedItem[];
  const tabs = [{ name: "Main", icon: "sword", items }, { name: "More", icon: "file:icon-b.png", items: [] }];
  const draw = (l: typeof look, t = tabs) => renderToStaticMarkup(createElement(MenuPreview, {
    title: "T", hotkey: "F1", accent: "", width: 860, look: l, tabs: t, files: { "logo-a.png": "data:image/png;base64,AA", "icon-b.png": "data:image/png;base64,BB" }, onAct: () => {},
  }));
  const html = draw(look);
  for (const part of ["gm-pages-left split", "gm-side gm-panel", "gm-details gm-panel", "gm-title gm-panel", 'class="gm-logo"', 'role="switch"', "data:image/png;base64,BB", "radial-gradient", "linear-gradient(135deg, #0B1026, #251650)", ">Close<"]) assert.ok(html.includes(part), part);
  assert.ok(html.includes(svgPath(MENU_ICONS.sword)));
  assert.ok(!html.includes("How fast you run."), "help moves to the details panel");
  const plain = draw(fillLook({ layout: { columns: 2 } }), [tabs[0]]);
  assert.ok(plain.includes("gm-rows two") && plain.includes("How fast you run.") && !plain.includes('aria-label="Menu tabs"') && !plain.includes("gm-details"));
  assert.deepEqual(usedFiles(look, tabs), ["icon-b.png", "logo-a.png"]);
  assert.equal(svgPath("O 12 12 4"), "M 8 12 a 4 4 0 1 0 8 0 a 4 4 0 1 0 -8 0");
});

test("odd file names are made plain and big files are sent in parts the mock puts together", async () => {
  assert.equal(plainName("Caf\u00e9 (final)..v2 \ud83d\ude80.PNG", "png", "bg-"), "bg-Cafe _final_.v2.png");
  assert.equal(plainName("../..", "ttf"), "file.ttf");
  const backend = new MockBackend(() => {});
  let requests = 0;
  const request = async <T,>(op: string, args: object = {}) => {
    const reply = backend.handle({ id: ++requests, op, args: args as never });
    if (!reply.ok) throw new Error(reply.error);
    return reply.result as T;
  };
  try {
    const bytes = new Uint8Array(700 * 1024).map((_, i) => i % 251);
    await sendFile(request, "big.ttf", bytes);
    assert.equal(requests, 2);
    const got = await request<{ data: string }>("menu.file.get", { name: "big.ttf" });
    assert.deepEqual(new Uint8Array(Buffer.from(got.data, "base64")), bytes);
    assert.equal((await request<{ files: { kind: string }[] }>("menu.files")).files[0].kind, "font");
    await assert.rejects(sendFile(request, "../x.png", bytes), /plain name/);
    const old = await request<{ layout: { width: number; accent: string; look: typeof DEFAULT_LOOK } }>("menu.get");
    assert.deepEqual([old.layout.width, old.layout.accent, old.layout.look], [380, "", DEFAULT_LOOK]);
    const set = await request<{ layout: { look: typeof DEFAULT_LOOK } }>("menu.set", { layout: { look: { corners: 99 } }, send: false });
    assert.equal(set.layout.look.corners, 24);
    const resolved = await request<{ menu: { look: object; place: object; tabs: { icon: string }[] } }>("menu.resolved");
    assert.ok(resolved.menu.look && resolved.menu.place && resolved.menu.tabs.every((t) => t.icon === ""));
  } finally {
    backend.stop();
  }
});

const packOf = (extra: object = {}) => ({ format: 1, kind: "menu", game: { id: "mock" }, menu: { title: "Theirs", tabs: [] }, features: [], ...extra });
const dllOf = (json: string, length = BigInt(Buffer.byteLength(json))) => {
  const size = Buffer.alloc(8);
  size.writeBigUInt64LE(length);
  return new Blob(["MZ", new Uint8Array(64), json, size, "SEERPAK1"]);
};

test("a menu is read from a menu file or the end of an exported DLL, and bad files are refused", async () => {
  const json = JSON.stringify(packOf({ files: { "logo.png": "aGk=" } }));
  for (const file of [new Blob([json]), new Blob(["\ufeff", json]), dllOf(json)]) {
    const r = await readPack(file);
    assert.deepEqual([r.pack.menu.title, r.files, "files" in r.pack], ["Theirs", { "logo.png": "aGk=" }, false]);
  }
  const refuse = (file: Blob, why: RegExp) => assert.rejects(readPack(file), why);
  await refuse(new Blob(["hello"]), /not a menu file/);
  await refuse(new Blob([""]), /not a menu file/);
  await refuse(new Blob(['{"name":"x"}']), /not a menu file/);
  await refuse(new Blob([JSON.stringify(packOf({ kind: "dump" }))]), /not a menu file/);
  await refuse(new Blob([json.slice(0, -5)]), /damaged/);
  await refuse(new Blob(["MZ", new Uint8Array(64)]), /no Seer menu inside/);
  await refuse(new Blob(["MZ"]), /no Seer menu inside/);
  await refuse(dllOf(json, 0n), /damaged/);
  await refuse(dllOf(json, 100_000n), /damaged/);
  await refuse(dllOf(json, 2n ** 63n), /too large/);
  await refuse(dllOf("{nope"), /damaged/);
  await refuse({ size: MAX_PACK + 1, slice: () => new Blob(["{"]) } as unknown as Blob, /too large/);
  await refuse(new Blob([JSON.stringify(packOf({ format: 2 }))]), /newer Seer/);
  for (const bad of [{ menu: "no" }, { menu: null }, { features: {} }, { files: [] }, { files: { "a.png": 5 } }, { format: 0 }])
    await refuse(new Blob([JSON.stringify(packOf(bad))]), /damaged/);
  // 64-bit values are not rounded on the way through a file.
  const big = await readPack(new Blob(['{"format":1,"menu":{},"features":[{"value":18446744073709551615,"name":"12345678901234567"}]}']));
  assert.equal(encodeWire(big.pack.features), '[{"value":18446744073709551615,"name":"12345678901234567"}]');
  // Wrong types deeper down are dropped, not thrown.
  assert.deepEqual(packFileNames(packOf({ menu: { tabs: [null, { icon: 5 }, "x"], look: { logo: 7, background: "y" } } }), true, true), []);
});

test("pictures with the same name are reused when equal and renamed when not", async () => {
  const pack = packOf({ menu: { tabs: [{ icon: "file:icon.png" }, { icon: "star" }], look: { logo: "Logo.png", font: { kind: "file", name: "f.ttf" } } } });
  assert.deepEqual(packFileNames(pack, true, true), ["Logo.png", "f.ttf", "icon.png"]);
  assert.deepEqual(packFileNames(pack, false, true), ["icon.png"]);
  assert.deepEqual(packFileNames(pack, true, false), ["Logo.png", "f.ttf"]);
  const saved: Record<string, string> = { "logo.png": "bWluZQ==", "logo-2.png": "c2FtZQ==", "f.ttf": "Zm9udA==" };
  const { map, upload } = await planFiles(["Logo.png", "f.ttf", "../x.png", "a.exe", "missing.png", "__proto__"],
    { "Logo.png": "c2FtZQ==", "f.ttf": "Zm9udA==", "../x.png": "eA==", "a.exe": "eA==" }, Object.keys(saved), async (n) => saved[n]);
  assert.deepEqual(map, { "Logo.png": "logo-2.png", "f.ttf": "f.ttf", "../x.png": "x.png" });
  assert.deepEqual(upload, [{ name: "x.png", data: "eA==" }]);
  assert.deepEqual((await planFiles(["logo.png"], { "logo.png": "bmV3" }, ["logo.png"], async () => "b2xk")).upload, [{ name: "logo-2.png", data: "bmV3" }]);
  assert.throws(() => fromBase64("***"), /damaged/);
});

test("the review picks a safe choice and says it in plain words", () => {
  const check = { sameGame: true, room: true, hasLook: true, features: [{ code: true, problem: "" }] } as unknown as OpenCheck;
  const used = [{ items: [{ type: "header" as const }] }, { items: [] }];
  assert.deepEqual(reviewState(check, used), { mode: "add", onlyLook: false, canOpen: true, addBlocked: "", code: true });
  assert.equal(reviewState(check, [{ items: [{ type: "all-features" }] }]).mode, "replace");
  assert.equal(reviewState(check, [{ items: [] }, { items: [] }]).mode, "replace");
  const full = reviewState({ ...check, room: false }, used);
  assert.deepEqual([full.mode, /12 pages/.test(full.addBlocked)], ["replace", true]);
  const other = reviewState({ ...check, sameGame: false }, used);
  assert.deepEqual([other.mode, other.onlyLook, other.canOpen, other.code], ["look", true, true, false]);
  assert.equal(reviewState({ ...check, sameGame: false, hasLook: false }, used).canOpen, false);
  assert.deepEqual(["freeze", "set", "call", "patch", "constructor"].map(kindWords),
    ["holds a value", "changes a value", "runs a game function", "changes game code", "something this Seer does not know"]);
  assert.match(readyText(1, 3), /^1 of 3 is ready.*loaded into the game/);
  assert.equal(readyText(2, 2), "All 2 are ready right now.");
  assert.equal(menuFileName('  ..My: "best"/menu?  '), "My best menu.seermenu");
  assert.equal(menuFileName("..."), "menu.seermenu");
  assert.equal(plainBuild("1.4.2.0 pe-6578A1F0 code-A2E76667"), "1.4.2.0");
  assert.equal(plainBuild("pe-6578A1F0"), "");
});

test("the mock shares a menu, opens it on top of another, and undoes it", async () => {
  const backend = new MockBackend(() => {});
  let id = 0;
  const call = <T,>(op: string, args: object = {}) => {
    const reply = backend.handle({ id: ++id, op, args: args as never });
    if (!reply.ok) throw new Error(reply.error);
    return reply.result as T;
  };
  try {
    const { pack } = call<{ pack: MenuPack }>("share.get", { by: "Ann", note: "hi" });
    assert.ok(pack.features!.length && !("files" in pack));
    const check = call<OpenCheck>("menu.open.check", { pack });
    assert.ok(check.sameGame && check.by === "Ann" && check.features.every((f) => f.have));
    const before = call<{ layout: MenuLayout }>("menu.get").layout;
    const added = call<OpenResult>("menu.open", { pack, mode: "add", look: false, files: {}, added: [] });
    assert.deepEqual([added.ids, added.reused, added.layout.tabs.length], [[], pack.features!.length, before.tabs.length * 2]);
    assert.equal(added.layout.tabs[before.tabs.length].name, "Main 2");
    assert.equal(openedIds(added, "add", before.tabs.length).length, pack.features!.length);
    assert.equal(call<{ undo: { edited: boolean } }>("menu.get").undo.edited, false);
    call("menu.set", { layout: { ...added.layout, title: "Changed" }, send: false });
    assert.equal(call<{ undo: { edited: boolean } }>("menu.get").undo.edited, true);
    call("menu.open.undo");
    const after = call<{ layout: MenuLayout; undo: null }>("menu.get");
    assert.deepEqual([after.layout.title, after.layout.tabs.length, after.undo], [before.title, before.tabs.length, null]);

    const stranger = { ...pack, features: [{ id: "n", name: "New one", kind: "set", hotkey: "Insert", target: { type: "x" } }, { name: "Bad", kind: "zap" }] };
    const opened = call<OpenResult>("menu.open", { pack: stranger, mode: "replace", look: false, files: {}, added: [] });
    assert.deepEqual([opened.ids.length, opened.skipped.map((s) => s.name), opened.clearedHotkeys], [1, ["Bad"], [{ name: "New one", hotkey: "Insert" }]]);
    call("menu.open.undo");
    assert.ok(!call<{ defs: { name: string }[] }>("features.list").defs.some((d) => d.name === "New one"));
    assert.throws(() => call("menu.open", { pack: { ...pack, game: { id: "other" } }, mode: "add" }), /another game/);
  } finally {
    backend.stop();
  }
});

import { classRef, follow, followList, groupUsed, isFunctionRow, kindOf } from "../src/lib/usedby";
import { UsedResults } from "../src/tabs/UsedByDialog";
import { changesArgs, defaultPick, NothingToCompare, VersionPickers } from "../src/tabs/Versions";
import type { GameVersion, SearchReply, TypesStatus, UsedReply, UsedRow, VersionChanges, VersionCompare } from "../src/protocol";

const wait = (ms = 20) => new Promise((r) => setTimeout(r, ms));
const used = (rows: UsedRow[], extra = {}) => ({ ready: true as const, rows, more: 0, code: true, ...extra });
const nothing = () => {};

test("Used by groups rows under plain headings in a fixed order, 12 at first", () => {
  const rows: UsedRow[] = [
    { how: "typeof", type: { full: "A.B" }, title: "B", via: "List<Item>" },
    ...Array.from({ length: 20 }, (_, i): UsedRow => ({ how: "reads", id: "t:X", member: `r${i}`, title: `X.r${i}` })),
    { how: "writes", id: "t:X", member: "w", title: "X.w", via: "Character.OnDeath" },
    { how: "calls", title: "C++ code" },
  ];
  assert.deepEqual(groupUsed(rows, "to").map((g) => g.title), ["Changes it", "Reads it", "Called by", "Used as a type in"]);
  assert.deepEqual(groupUsed(rows, "from").map((g) => g.title), ["Changes", "Reads", "Calls", "Used as a type in"]);
  const html = renderToStaticMarkup(createElement(UsedResults, { reply: used(rows, { yours: ["God mode"], note: "What it cannot see.", more: 3 }), dir: "to", onOpen: nothing, onFollow: nothing, onFeature: nothing }));
  assert.match(html, /What it cannot see\..*Changes it.*through Character\.OnDeath.*Reads it.*\(20\).*Show all 20.*Called by.*Your features.*God mode.*3 more are not listed/);
  assert.ok(html.includes("X.r11") && !html.includes("X.r12"));
  assert.ok(html.includes("as List&lt;Item&gt;") && !html.includes("through List"));
  // A row with no id or type (plain C++ code) cannot be opened or followed.
  assert.ok(!html.includes("Used by: C++ code"));
  assert.equal(classRef({ type: "A.B" }), null);
  assert.ok(isFunctionRow(rows[1], "to") && !isFunctionRow(rows[1], "from") && !isFunctionRow(rows[0], "to"));
  const empty = renderToStaticMarkup(createElement(UsedResults, { reply: used([], { note: "Looked at 4 classes." }), dir: "to", onOpen: nothing, onFollow: nothing }));
  assert.match(empty, /Nothing found.*Looked at 4 classes\./);
});

test("waiting stops when the answer is ready, and a reply for an old target is dropped", async () => {
  let asked = 0;
  const got: number[] = [];
  follow(async () => ++asked, (n) => n >= 3, (n) => got.push(n), nothing, 1);
  while (got.length < 3) await wait();
  await wait(60);
  assert.deepEqual([asked, got], [3, [1, 2, 3]]);

  let answer!: (n: number) => void;
  let calls = 0;
  const late: number[] = [];
  const stop = follow(() => { calls++; return new Promise<number>((r) => { answer = r; }); }, () => false, (n) => late.push(n), nothing, 1);
  stop();
  answer(1);
  await wait();
  assert.deepEqual([calls, late], [1, []]);

  const errors: string[] = [];
  follow(async () => { throw new Error("no"); }, () => true, nothing, (e) => errors.push(e), 1);
  await wait();
  assert.deepEqual(errors, ["no"]);
});

test("search asks for the list once, and only when it is not ready", async () => {
  const run = async (first: TypesStatus["state"], refresh = false) => {
    const ops: string[] = [];
    let polls = 0;
    const t = { request: async <T,>(op: string) => { ops.push(op); return { state: op === "types.status" && !polls++ ? first : polls > 1 ? "ready" : "building", count: 1 } as T; } };
    const stop = followList(t, "unity", refresh, nothing, nothing, 1);
    await wait();
    stop();
    return ops;
  };
  assert.deepEqual(await run("ready"), ["types.status"]);
  assert.deepEqual((await run("none")).filter((o) => o === "types.build"), ["types.build"]);
  assert.equal((await run("ready", true))[0], "types.build");
});

test("the mock searches the whole game once the list is made, by kind and by type", () => {
  const { call, stop } = pieceMock();
  try {
    const before = call<SearchReply>("explorer.search", { engine: "unity", query: "gold" });
    assert.ok(before.list!.state === "none" && before.results.some((r) => r.id) && !before.results.some((r) => r.type));
    assert.equal(call<TypesStatus>("types.build", { engine: "unity" }).state, "building");
    while (call<TypesStatus>("types.status", { engine: "unity" }).state === "building");
    const after = call<SearchReply>("explorer.search", { engine: "unity", query: "gold" });
    const merchant = after.results.find((r) => r.title === "Merchant.gold")!;
    assert.ok(merchant.type && !merchant.id && merchant.type.full === "Game.Shop.Merchant");
    assert.throws(() => call("explorer.locate", { engine: "unity", type: merchant.type, member: "gold" }), /has not loaded Game\.Shop\.Merchant/);
    assert.ok(call<{ id: string }>("explorer.locate", { engine: "unity", type: { full: "Game.Economy.Wallet" }, member: "Gold" }).id);
    const functions = call<SearchReply>("explorer.search", { engine: "unity", query: "gold", kinds: ["function"] });
    assert.ok(functions.results.length && functions.results.every((r) => kindOf(r) === "function"));
    assert.ok(call<SearchReply>("explorer.search", { engine: "unity", query: "type: single" }).results.every((r) => r.subtitle === "Single"));
    const many = call<SearchReply>("explorer.search", { engine: "unity", query: "slot", limit: 200 });
    assert.ok(many.results.length === 200 && many.more!.member > 100);
    assert.throws(() => call("explorer.search", { engine: "unity", query: "g" }), /2 letters/);
  } finally {
    stop();
  }
});

test("the mock answers Used by with progress, long lists, empty notes and errors", () => {
  const { call, stop } = pieceMock();
  const ask = (member: string, engine = "unity") => {
    let r: UsedReply;
    do r = call<UsedReply>("explorer.usedby", { engine, id: "t:Game.Economy.Wallet, Assembly-CSharp", member });
    while (!r.ready);
    return r;
  };
  try {
    assert.deepEqual(call<UsedReply>("explorer.usedby", { engine: "unity", id: "t:PlayerHealth", member: "maxHealth" }), { ready: false, done: 900, total: 4100 });
    const gold = ask("Gold");
    assert.ok(gold.rows.length > 300 && gold.more > 0 && gold.yours!.includes("Gold"));
    const none = ask("maxHealth");
    assert.ok(none.rows.length === 0 && none.note);
    const cpp = ask("Stamina", "unreal");
    assert.ok(!cpp.code && cpp.note);
    assert.throws(() => ask("timeScale"), /could not read/);
    assert.throws(() => ask("x", "godot"), /cannot tell/);
  } finally {
    stop();
  }
});

test("versions: previous to current by default, filters, pages, one version and damage", () => {
  const { call, stop } = pieceMock();
  try {
    const { versions } = call<{ versions: GameVersion[] }>("versions.list");
    assert.deepEqual(defaultPick(versions), { from: "b2", to: "c3" });
    const found = call<VersionCompare>("versions.compare", { from: "b2", to: "c3" });
    const page = (what: Parameters<typeof changesArgs>[1], query = "", offset = 0) => call<VersionChanges>("versions.changes", changesArgs(found.key, what, query, offset));
    assert.deepEqual([page("all").items.length, page("all", "", 200).items.length, page("all").total], [100, 62, found.total]);
    assert.ok(page("all").items.slice(0, 2).every((c) => c.yours));
    assert.equal(page("yours").total, 2);
    assert.equal(page("moved").total, found.counts.moved);
    assert.equal(page("all", " infinite ").total, 1);
    assert.throws(() => call("versions.changes", { key: "old" }), /again/);
  } finally {
    stop();
  }
  const one = mock({ versions: "one" });
  const damaged = mock({ versions: "damaged" });
  try {
    const only = one.call<{ versions: GameVersion[] }>("versions.list").versions;
    assert.equal(defaultPick(only), null);
    assert.match(renderToStaticMarkup(createElement(NothingToCompare, { versions: only })), /once now, and again after the game updates/);
    const list = damaged.call<{ versions: GameVersion[] }>("versions.list").versions;
    assert.deepEqual(defaultPick(list), { from: "a1", to: "c3" });
    assert.match(renderToStaticMarkup(createElement(VersionPickers, { versions: list, from: "a1", to: "c3", busy: false, onPick: nothing, onCompare: nothing })), /disabled="".*\(damaged\).*One saved version is damaged/);
    assert.throws(() => damaged.call("versions.compare", { from: "b2", to: "c3" }), /damaged/);
  } finally {
    one.stop();
    damaged.stop();
  }
});

// ---- menu pieces and the code view ----
const pieceMock = () => {
  const backend = new MockBackend(() => {});
  const call = <T,>(op: string, args: object = {}) => {
    const reply = backend.handle({ id: 1, op, args });
    assert.ok(reply.ok, `${op}: ${reply.error}`);
    return reply.result as T;
  };
  return { call, stop: () => backend.stop() };
};

test("a new piece says what is still missing, in plain words", () => {
  const grid = newPiece("grid");
  assert.match(pieceProblem(grid), /feature/);
  assert.match(pieceProblem({ ...grid, feature: "f" }), /item/);
  assert.equal(pieceProblem({ ...grid, feature: "f", source: { kind: "typed", rows: typedRows("Potion = 5\n\nElixir\n= 3") } }), "");
  assert.deepEqual(typedRows("Potion = 5\nElixir"), [{ name: "Potion", value: 5 }, { name: "Elixir", value: "Elixir" }]);
  assert.match(pieceProblem(newPiece("radar")), /ESP/);
  const aim = newPiece("aim");
  assert.equal(aim.key, "MouseRight");
  const player = { engine: "unity", ref: { class: "PlayerHealth" }, label: "Me", color: "#ffffff" };
  assert.match(pieceProblem({ ...aim, groups: [player] }), /players/);
  const enemy = { ...player, ref: { class: "EnemyAI" } };
  assert.match(pieceProblem({ ...aim, groups: [enemy] }, true), /view/);
  assert.equal(pieceProblem({ ...aim, groups: [enemy] }), "");
  const no = { supported: false, camera: false, player: false, note: "No camera here." };
  assert.equal(worldBlock("esp", no), "No camera here.");
  assert.equal(worldBlock("grid", no), "", "a list needs no positions");
});

test("more options sends only what was turned on, within limits", () => {
  const off = { ask: false, repeat: "", offAfter: "", every: false, skipPlayer: true };
  assert.deepEqual(featureExtras(off, true), {});
  assert.deepEqual(featureExtras({ ...off, ask: true, repeat: "0.5", offAfter: "30", every: true }, true), { ask: true, repeat: 0.5, off_after: 30, every: true, skip_player: true });
  assert.deepEqual(featureExtras({ ...off, every: true }, false), {});
  assert.throws(() => featureExtras({ ...off, repeat: "0" }, true), /Repeat/);
  assert.throws(() => featureExtras({ ...off, offAfter: "soon" }, true), /Turn off/);
});

test("code is split into lines with links and colors, and stays text", () => {
  const text = 'var w = Wallet.Gold; // "<b>"\n/* two\nlines */ return 5;';
  const at = text.indexOf("Wallet");
  const lines = codeLines(text, [{ start: at, end: at + 6, to: { member: "Gold" } }, { start: 2, end: 9999, to: {} }, { start: at + 1, end: at + 3, to: {} }], "csharp");
  assert.equal(lines.map((l) => l.map((p) => p.text).join("")).join("\n"), text);
  assert.deepEqual(lines.flat().filter((p) => p.to).map((p) => p.text), ["Wallet"], "bad offsets are dropped");
  assert.equal(lines[1][0].cls, "c");
  assert.equal(lines[2][0].cls, "c", "a block comment goes on over lines");
  const html = renderToStaticMarkup(createElement(CodeLine, { n: 1, pieces: lines[0], onLink: () => {} }));
  assert.ok(html.includes("&lt;b&gt;") && !html.includes("<b>"));
});

test("the mock answers the world, lists, player choices and code", () => {
  const { call, stop } = pieceMock();
  try {
    assert.equal(call<WorldStatus>("world.status").look?.needed, true);
    const groups = [{ engine: "unity", ref: { class: "EnemyAI" }, label: "Enemies", color: "#ff0000" }];
    assert.equal(call<WorldFrame>("world.preview", { groups }).things.length, 4);
    assert.equal(call<RowsReply>("list.rows", { source: { kind: "game", engine: "unity", ref: {} }, search: "potion" }).total, 1);
    const esp = { ...newPiece("esp"), groups };
    const layout = { tabs: [{ name: "A", items: [{ type: "all-features" }, esp, newPiece("spots")] }] };
    call("menu.set", { layout });
    const rows = () => call<{ menu: ResolvedMenu }>("menu.resolved").menu;
    const id = rows().tabs[0].items.find((x) => x.type === "feature")!.id;
    call("menu.act", { op: "favorite", id, on: true });
    call("menu.act", { op: "pin", id, on: true });
    call("menu.act", { op: "enabled", id: esp.id, on: true });
    call("menu.act", { op: "spot.add", name: "Camp" });
    const menu = rows(), items = menu.tabs[0].items;
    assert.ok(items.find((x) => x.id === id)!.favorite && items.find((x) => x.id === id)!.pinned);
    assert.equal(items.find((x) => x.type === "esp")!.on, true);
    assert.deepEqual(items.find((x) => x.type === "spots")!.spots, [{ index: 0, name: "Camp", map: "Main" }]);
    assert.ok(menu.notices?.some((n) => n.text === "Saved Camp"));

    const ask = { engine: "unity", type: { full: "Wallet" }, member: "AddGold" };
    assert.equal(call<CodeReply>("explorer.code", ask).ready, false);
    const code = call<CodeReply>("explorer.code", ask);
    assert.ok(code.ready && code.links!.every((l) => code.text.slice(l.start, l.end).length === l.end - l.start));
  } finally {
    stop();
  }
});

test("the preview draws the pieces, search, stars, the pinned panel and messages", () => {
  const items: ResolvedItem[] = [
    { type: "feature", id: "a", text: "God mode", control: "none", favorite: true, pinned: true },
    { type: "grid", key: "1", title: "Give item", columns: 2, rows: [{ name: "<Potion>", value: 1 }] },
    { type: "spots", title: "Teleport", spots: [{ index: 0, name: "Camp" }] },
    { type: "esp", id: "e", title: "See enemies", range: 50, groups: [{ engine: "unity", ref: {}, label: "Enemies", color: "#ff0000" }] },
    { type: "radar", id: "r", title: "Radar", size: 160 },
    { type: "aim", id: "m", title: "Aim assist", key: "MouseRight", available: false, reason: "Not available: no camera." },
  ];
  const html = renderToStaticMarkup(createElement(MenuPreview, { title: "M", hotkey: "Insert", accent: "", width: 380, tabs: [{ name: "One", items }], notices: [{ text: "God mode on", kind: "good" }], onAct: () => {} }));
  for (const words of ["Search the menu", "Favorites", "Favorite God mode", 'aria-label="Pinned"', "God mode on", "Give item", "Teleport", "See enemies", "Radar", "Aim assist"])
    assert.ok(html.includes(words), words);
  // Pieces start folded: a name, one control and an arrow.
  assert.equal(html.match(/class="gm-fold" aria-expanded="false"/g)!.length, 5);
  assert.ok(!html.includes("Save this spot") && !html.includes("&lt;Potion&gt;"));
  const opened = (it: ResolvedItem) => renderToStaticMarkup(createElement(PieceRow, { it, open: true, onOpen: () => {}, onAct: () => {} }));
  const [, grid, spots, , , aim] = items;
  // Without pictures the items are a plain list, a short one has no search box of its own, and nothing is picked yet.
  assert.ok(opened(grid).includes("gm-choice") && !opened(grid).includes("gm-cell") && !opened(grid).includes("Search") && !opened(grid).includes(">Use<"));
  assert.ok(opened({ ...grid, rows: [{ name: "Sword", value: 1, icon: "data:image/png;base64,AA" }] }).includes("gm-cell"));
  assert.ok(opened({ ...grid, rows: Array.from({ length: 13 }, (_, n) => ({ name: `Item ${n}`, value: n })) }).includes('placeholder="Search"'));
  assert.ok(opened(spots).includes("Save this spot") && opened(spots).includes("Go to Camp") && opened(spots).includes('aria-label="Remove Camp"') && !opened(spots).includes("Go back"));
  assert.ok(opened(aim).includes("Range") && opened(aim).includes("MouseRight") && opened(aim).includes("Not available: no camera."));
});

test("scripts: Tab indents, examples check out, shared scripts are read safely", () => {
  assert.deepEqual(indentAt("ab", 1, 1), { text: "a  b", caret: 3 });
  assert.deepEqual(packScripts({ tabs: [{ items: [{ type: "script", title: "A", text: "x" }, { type: "script", text: 5 }, null] }, 7] }), [{ title: "A", text: "x" }, { title: "Script", text: "" }]);
  assert.deepEqual(packScripts("junk"), []);
  const { call, stop } = pieceMock();
  try {
    for (const x of EXAMPLES) assert.equal(call<ScriptCheck>("script.check", { text: x.text }).ok, true, x.title);
    assert.deepEqual(call<ScriptCheck>("script.check", { text: "a = 1\nprint((2)" }), { ok: false, line: 2, error: "this ( is never closed" });
    call("script.run", { id: "s1", text: 'seer.log("hello")' });
    let log = call<ScriptLog>("script.log", { since: 0 });
    assert.deepEqual([log.running, log.lines.map((l) => l.text)], [["s1"], ["Started.", "hello"]]);
    call("script.stop", { id: "s1" });
    log = call<ScriptLog>("script.log", { since: log.next });
    assert.deepEqual([log.running, log.lines.map((l) => l.text)], [[], ["Stopped."]]);
    const script = { type: "script", id: "s1", title: "Mine", text: "return 1" };
    call("menu.set", { layout: { tabs: [{ name: "A", items: [script] }] } });
    const { pack } = call<{ pack: MenuPack }>("share.get", { kind: "file" });
    assert.deepEqual(call<OpenCheck>("menu.open.check", { pack }).scripts, [{ title: "Mine", text: "return 1" }]);
    assert.equal(call<{ menu: ResolvedMenu }>("menu.resolved").menu.tabs[0].items.length, 0);
  } finally {
    stop();
  }
});

test("tracing: what ran only while doing it comes first, and the mock follows the two steps", () => {
  const row = (title: string, count: number, only_second: boolean) => ({ title, count, per_second: 0, only_second });
  const sorted = sortTrace([row("Update", 900, false), row("Sound", 3, true), row("Jump", 1, true), row("Never", 0, false)]);
  assert.deepEqual([sorted.only.map((r) => r.title), sorted.other.map((r) => r.title)], [["Jump", "Sound"], ["Update"]]);
  assert.deepEqual(traceRef({ type: "Game.Player" }), { type: { full: "Game.Player" } });
  assert.equal(traceRef({}), null);
  assert.equal(argsText(["1.5", true]), "1.5, true");
  const { call, stop } = pieceMock();
  try {
    call("trace.start", { engine: "unity", mode: "find", class: { type: { full: "Player" } }, limit: 200 });
    const first = call<TraceStatus>("trace.status");
    assert.ok(first.running && first.seconds_left > 0 && first.rows.every((r) => !r.only_second) && first.refused[0].why);
    call("trace.phase", { phase: 2 });
    assert.deepEqual(sortTrace(call<TraceStatus>("trace.status").rows).only.map((r) => r.member), ["Jump", "PlayJumpSound"]);
    call("trace.stop");
    assert.equal(call<TraceStatus>("trace.status").running, false);
    call("trace.start", { engine: "unity", mode: "watch", functions: [{ type: { full: "Game.Wallet" }, member: "AddGold" }] });
    assert.equal(call<TraceStatus>("trace.status").rows[0].title, "Wallet.AddGold");
  } finally {
    stop();
  }
});

test("a builder row is one line until opened, and can be dragged like the arrows move it", () => {
  const rows = (s: string) => s.split(" ").map((x) => ({ type: x[0] === "S" ? "section" : "text", text: x }) as MenuItem);
  const dragged = (s: string, from: number, onto: number) => dragItem(rows(s), from, onto)?.items.map((x) => x.text).join(" ");
  assert.equal(dragged("a b c d", 0, 2), "b c a d");
  assert.equal(dragged("a b c d", 3, 0), "d a b c");
  assert.equal(dragged("a S1 b S2 c", 3, 1), "a S2 c S1 b", "a section takes its rows");
  assert.equal(dragged("a S1 b", 1, 2), undefined, "a section cannot land on its own row");
  assert.equal(dragged("a b", 1, 1), undefined);

  const none = () => {};
  const draw = (open: boolean) => renderToStaticMarkup(createElement(BuilderRow, { it: { type: "header", text: "Cheats", k: 1 }, open, onToggle: none, feats: [], defs: [], blocked: "",
    set: none, onEdit: none, up: true, down: false, onMove: none, onDrag: none, onDrop: none, onRemove: none }));
  assert.ok(draw(false).includes('aria-expanded="false"') && draw(false).includes("Cheats") && !draw(false).includes("Remove") && !draw(false).includes("<input"));
  for (const part of ['aria-expanded="true"', 'value="Cheats"', "Move up", "Remove"]) assert.ok(draw(true).includes(part), part);
});

test("one Add button lists features, then pieces, then layout rows", () => {
  const html = renderToStaticMarkup(createElement(AddMenu, { world: { supported: false, camera: false, player: false, note: "No camera here." }, onRow: () => {}, onPiece: () => {} }));
  assert.ok(html.includes('popover="auto"') && /popoverTarget/i.test(html));
  const names = [...html.matchAll(/<span>([^<]+)<\/span>|<h4>([^<]+)<\/h4>/g)].map((m) => m[1] ?? m[2]);
  assert.deepEqual(names, ["Feature", "All features", "Ready-made pieces", "Items", "Teleport", "ESP", "Radar", "Aim assist", "Layout", "Section", "Subtab", "Heading", "Text", "Line", "Reset"]);
  // A piece this game cannot have says why.
  assert.ok(html.includes('aria-disabled="true"') && html.includes("No camera here."));
});

test("find by shape asks only for what was filled in, and the mock finds classes by what is inside", () => {
  assert.equal(shapeArgs(emptyShape, "unity"), null);
  const form = { ...emptyShape, base: "MonoBehaviour", contains: [{ type: "float" as const, other: "", min: "2" }], ordered: "Decimal, Yes or no" };
  assert.deepEqual(shapeArgs(form, "unity"), { base: "MonoBehaviour", fields: [{ type: "float", min: 2 }], ordered: ["float", "bool"] });
  assert.deepEqual(shapeArgs({ ...emptyShape, contains: [{ type: "position", other: "", min: "" }], params: "none" }, "unreal"), { fields: [{ type: "Vector", min: 1 }], params: [] });
  const { call, stop } = pieceMock();
  try {
    const titles = (a: Record<string, unknown>) => call<ShapeReply>("explorer.shape", { engine: "unity", ...a }).results.map((r) => r.title);
    assert.ok(titles({ params: ["float"], returns: "Void" }).includes("PlayerHealth"));
    assert.ok(!titles({ returns: "bool", params: ["float"] }).includes("PlayerHealth"), "one function has to do both");
    assert.ok(titles({ fields: [{ type: "int", min: 1 }] }).length > 0);
    assert.deepEqual(titles({ field_count: { min: 1000 } }), []);
  } finally {
    stop();
  }
});

test("the mock hides what is not in use, and says so when it cannot tell", () => {
  const { call, stop } = pieceMock();
  try {
    const shape = (engine: string, live: boolean) => call<ShapeReply>("explorer.shape", { engine, classes: true, live, hide_empty: true });
    assert.ok(shape("unity", true).results.every((r) => r.live! > 0));
    assert.equal(shape("unity", false).results[0].live, undefined);
    assert.equal(shape("unity", true).live_note, undefined);
    assert.ok(shape("dotnet", true).live_note);
  } finally {
    stop();
  }
});

test("the mock finds a value in the game's objects, narrows it and sets it", () => {
  const { call, stop } = mock();
  assert.equal(call<{ can: boolean }>("fields.status", { engine: "unity" }).can, true);
  assert.equal(call<{ can: boolean }>("fields.status", { engine: "godot" }).can, false);
  call("fields.first", { engine: "unity", kind: "any", value: 100 });
  type Rows = { count: number; rows: { row: number; class: string; field: string; same: number; picked?: boolean; ref: { instance: string } }[] };
  let r = call<Rows>("fields.results", { engine: "unity" });
  assert.equal(r.count, 14);
  assert.equal(r.rows.filter((x) => x.class === "Enemy").length, 5, "a big group shows five");
  assert.equal(r.rows.find((x) => x.class === "Enemy")!.same, 12);
  assert.equal(r.rows[0].ref.instance, "first", "the rarest come first and survive a restart");
  const health = r.rows.find((x) => x.class === "PlayerHealth")!;
  call("fields.set", { engine: "unity", row: health.row, value: 60 });
  call("fields.next", { engine: "unity", mode: "decreased" });
  r = call<Rows>("fields.results", { engine: "unity" });
  assert.deepEqual(r.rows.map((x) => `${x.class}.${x.field}`), ["PlayerHealth.current"]);
  stop();
});
