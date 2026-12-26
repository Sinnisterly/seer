// Discover, dump and missing optional exports, against the fake IL2CPP game.
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { copyFileSync, existsSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { basename, dirname, join } from "node:path";
import { createInterface } from "node:readline";
import { setTimeout as sleep } from "node:timers/promises";

const [host, assembly, dll, noFromType, noFromName, compiler] = process.argv.slice(2);

// Plain version 39 metadata holding only string literals.
function literals(values) {
  const data = values.map(v => Buffer.from(v, "utf8"));
  const offsets = Buffer.alloc((data.length + 1) * 4);
  let at = 0;
  data.forEach((d, i) => { offsets.writeUInt32LE(at, i * 4); at += d.length; });
  offsets.writeUInt32LE(at, data.length * 4);
  const header = Buffer.alloc(8 + 12 * 5);
  header.writeUInt32LE(0xFAB11BAF, 0);
  header.writeUInt32LE(39, 4);
  const sections = [[offsets, data.length + 1], [Buffer.concat(data), data.length]];
  let start = header.length;
  for (let i = 0; i < 5; i++) {
    const [bytes, count] = sections[i] ?? [Buffer.alloc(0), 0];
    header.writeUInt32LE(start, 8 + i * 12);
    header.writeUInt32LE(bytes.length, 12 + i * 12);
    header.writeUInt32LE(count, 16 + i * 12);
    start += bytes.length;
  }
  return Buffer.concat([header, ...sections.map(s => s[0])]);
}

// il2cpp.h must be C, and its structs must put every field where the game has it.
function compile({dir, out}, unknown = []) {
  const lines = readFileSync(join(dir, "fake_offsets.txt"), "utf8").trim().split(/\r?\n/);
  const checks = lines.filter(line => !unknown.includes(line.split(" ")[1])).map((line, i) => {
    const [type, field, offset] = line.split(" ");
    return `typedef char check_${i}_${type}_${field}[(long long)&((${type}_o*)0)->${field} == ${offset} ? 1 : -1];`;
  });
  assert.ok(checks.length > 20, "offsets to check: " + checks.length);
  writeFileSync(join(dir, "check.c"), `#include "il2cpp.h"\n${checks.join("\n")}\n`);
  writeFileSync(join(dir, "il2cpp.h"), out("il2cpp.h"));
  const msvc = /cl(\.exe)?$/i.test(compiler);
  const args = msvc ? ["/nologo", "/c", "/TC", "/std:c11", "/W3", "check.c"] : ["-std=c11", "-fsyntax-only", "check.c"];
  // cl finds its own stdbool.h without a developer prompt.
  const env = msvc ? {...process.env, INCLUDE: join(dirname(compiler), "../../../include")} : process.env;
  try {
    execFileSync(compiler, args, {cwd: dir, env, stdio: "pipe"});
  } catch (e) {
    assert.fail("il2cpp.h does not compile:\n" + String(e.stdout).slice(0, 3000) + String(e.stderr));
  }
}

async function session(ga, body) {
  const dir = mkdtempSync(join(process.cwd(), "seer-il2cpp-"));
  for (const path of [host, ga, dll]) copyFileSync(path, join(dir, basename(path)));
  const metadata = join(dir, "FakeUnity_Data", "il2cpp_data", "Metadata");
  mkdirSync(metadata, {recursive: true});
  writeFileSync(join(metadata, "global-metadata.dat"), literals(["Hello", "Loaded literal", "", "caf\u00e9 \"x\""]));
  const child = spawn(join(dir, basename(host)), ["40", "600", "--test-pipe"], {cwd: dir, windowsHide: true});
  const exited = once(child, "exit");
  try {
    const [line] = await once(createInterface({input: child.stdout}), "line", {signal: AbortSignal.timeout(9000)});
    const socket = new WebSocket(line.trim().replace("http:", "ws:").replace("/?", "/ws?"));
    await once(socket, "open", {signal: AbortSignal.timeout(3000)});
    let id = 0;
    const send = (op, args = {}) => new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(Error(op + " timed out")), 9000);
      socket.onmessage = event => {
        const m = JSON.parse(event.data);
        if (m.id !== id) return;
        clearTimeout(timer);
        resolve(m);
      };
      socket.send(JSON.stringify({id: ++id, op, args}));
    });
    const request = async (op, args) => {
      const m = await send(op, args);
      assert.ok(m.ok, op + " failed: " + m.error);
      return m.result;
    };
    const refused = async (op, args, why) => {
      const m = await send(op, args);
      assert.ok(!m.ok, op + " should have been refused: " + JSON.stringify(args));
      assert.match(m.error, why);
    };
    const classPage = async name => {
      const found = (await request("explorer.classes", {engine: "unity", filter: name})).classes.find(c => c.name === name);
      return request("explorer.class", {engine: "unity", id: found.id});
    };
    const dump = async () => {
      await request("dump.run", {parts: ["engine"]});
      for (let i = 0; i < 100 && (await request("dump.status")).busy; i++) await sleep(100);
      const out = name => readFileSync(join(dir, "dump", "il2cpp", name), "utf8");
      const types = out("types.jsonl").trim().split("\n").map(line => JSON.parse(line));
      return {dir, out, types, type: name => types.find(t => (t.namespace ? t.namespace + "." : "") + t.name === name)};
    };
    await body({request, refused, classPage, dump});
    socket.close();
  } finally {
    child.kill();
    await exited;
  }
}

const read_only = "Read-only.";
const no_object = "No live object. Load into the world and press Look again.";
const needs = type => `Needs a value Seer cannot supply: ${type}.`;
const unity = extra => ({engine: "unity", ns: "Game", ...extra});

await session(assembly, async ({request, refused, classPage, dump}) => {
  // A menu over a game that locks its cursor: freed while it is open, then as the game had it.
  const cursor = (await request("explorer.classes", {engine: "unity", filter: "Cursor"})).classes.find(c => c.name === "Cursor");
  const read = async member => JSON.stringify((await request("explorer.invoke", {engine: "unity", id: cursor.id, member, args: []})).result);
  const becomes = async (lock, shown) => {
    let now;
    for (let i = 0; i < 40; i++, await sleep(100)) {
      now = [await read("get_lockState"), await read("get_visible")].join();
      if (now === `${lock},${shown}`) return;
    }
    assert.fail(`the cursor is ${now}, not ${lock},${shown}`);
  };
  await request("menu.set", {layout: {enabled: true, renderer: "desktop", tabs: []}, send: true});
  await becomes(0, true);
  await request("menu.visible", {visible: false});
  await becomes(1, false);

  const fields = Object.fromEntries((await classPage("DebugTuning")).fields.map(f => [f.name, f]));
  const flags = f => [f.const, f.readonly, f.writable];
  assert.deepEqual(flags(fields.MaxHealth), [true, false, false]);
  assert.deepEqual(flags(fields.goldStart), [false, true, false]);
  assert.deepEqual(flags(fields.mana), [false, false, true]);
  assert.deepEqual(flags(fields.Stamina), [false, true, false]);

  const reply = await request("discover", {engine: "unity"});
  const usable = reply.categories.flatMap(c => c.items);
  const all = [...usable, ...reply.unusable];
  const row = (list, owner, member) => {
    const hits = list.filter(r => r.owner === owner && r.member === member);
    assert.equal(hits.length, 1, `${owner}.${member}: ${hits.length} rows`);
    return hits[0];
  };
  const none = (owner, member) => assert.ok(!all.some(r => r.owner === owner && r.member === member), `${owner}.${member} is listed`);
  none("DebugTuning", "MaxHealth");  // a constant
  none("Player", "OnGodDamaged");    // a callback
  assert.equal(row(reply.unusable, "DebugTuning", "goldStart").reason, read_only);
  assert.equal(row(reply.unusable, "DebugTuning", "Stamina").reason, read_only);
  assert.equal(row(reply.unusable, "DebugTuning", "health").reason, no_object);
  assert.equal(row(usable, "DebugTuning", "mana").target, "static");
  assert.equal(row(usable, "DebugTuning", "mana").reason, "");
  assert.equal(row(usable, "Player", "health").target, "Player");  // the fake names only GameObjects

  const nested = usable.find(r => r.member === "_currentHp");
  assert.equal(nested.usable, true);
  assert.equal(nested.reason, "");
  assert.equal(nested.target, "CharacterController");

  const god = row(usable, "Player", "SetGodMode");
  assert.deepEqual(god.params, [{name: "on", type: "Boolean", kind: "bool"}]);
  assert.equal(god.argType, "bool");
  const fly = row(usable, "Player", "Fly");
  assert.deepEqual(fly.params.map(p => [p.name, p.kind]), [["speed", "number"], ["count", "number"], ["tag", "string"], ["team", "enum"]]);
  assert.deepEqual(fly.params[3].choices, [{name: "Red", value: 0}, {name: "Blue", value: 1}]);
  assert.equal(row(reply.unusable, "Player", "Immortal").reason, needs("Vector3"));
  assert.equal(row(reply.unusable, "Player", "GhostAll").reason, needs("more than six values"));
  assert.deepEqual(row(usable, "Player", "Noclip").params.map(p => p.name), ["ticks"]);
  const cheats = reply.categories.find(c => c.id === "cheats").items.map(r => r.member);
  assert.ok(cheats.indexOf("GhostForm") < cheats.indexOf("FlyFast"), "A function with parameters outranks one without: " + cheats);

  // The row's ref calls the function with its values.
  await request("ref.call", {ref: {engine: "unity", ...fly.ref}, args: [3, 4, "x", "Blue"]});
  assert.equal((await request("ref.read", {ref: unity({class: "Player", field: "team"})})).value, "Blue");

  // The Explorer sends an enum's names with its value, as a dropdown's choices.
  const teams = [{name: "Red", value: 0}, {name: "Blue", value: 1}];
  const inspect = async name => {
    const found = (await request("explorer.classes", {engine: "unity", filter: name})).classes.find(c => c.name === name);
    return (await request("explorer.inspect", {engine: "unity", id: found.id})).sections.flatMap(s => s.members);
  };
  const loadout = Object.fromEntries((await inspect("Loadout")).map(m => [m.name, m]));
  assert.deepEqual(loadout.team.choices, teams);
  assert.equal(loadout.bits.choices, undefined, "flags are not a list of choices");
  assert.equal(loadout.many.choices, undefined, "65 names do not fit a dropdown");
  const player = await inspect("Player");
  assert.deepEqual(player.find(m => m.name === "team").choices, teams);
  const liveId = player.find(m => m.link?.startsWith("obj:")).link;
  const live = await request("explorer.inspect", {engine: "unity", id: liveId});
  assert.deepEqual(live.sections.flatMap(s => s.members).find(m => m.name === "team").choices, teams);

  // The page leaves the engine's own values out. A script that names one gets it.
  const named = async (extra) => (await request("explorer.inspect", {engine: "unity", id: liveId, ...extra})).sections.flatMap(s => s.members).find(m => m.name === "name");
  assert.equal(await named({}), undefined);
  assert.equal((await named({member: "name"}))?.type, "String");

  // Classes by what is inside them, and only those with an object in the game.
  const built = async () => { while ((await request("types.status", {engine: "unity"})).state === "building") await sleep(50); };
  await request("types.build", {engine: "unity"});
  await built();
  const shape = args => request("explorer.shape", {engine: "unity", ...args});
  const every = await shape({classes: true, limit: 1000});
  const inUse = await shape({base: "MonoBehaviour", live: true, hide_empty: true, limit: 1000});
  assert.deepEqual(inUse.results.map(r => [r.title, r.live]).sort(), [["Boss", 1], ["Phantom", 1], ["Player", 1]]);
  assert.ok(every.total > inUse.total && inUse.live_note === "", "classes with no object are left out");

  // Which code uses a member, from the calls in the compiled code.
  const relay = (await request("explorer.classes", {engine: "unity", filter: "Relay"})).classes.find(c => c.name === "Relay" && c.assembly === "Assembly-CSharp.dll");
  const usedBy = async (member, dir) => {
    for (;;) {
      const r = await request("explorer.usedby", {engine: "unity", id: relay.id, member, dir});
      if (r.ready) return r;
    }
  };
  const uses = async (...a) => (await usedBy(...a)).rows.map(r => r.how + " " + r.title).sort();
  assert.deepEqual(await uses("Ping"), ["calls Relay.Call", "calls Relay.Later"]);
  assert.deepEqual(await uses("Level"), ["reads Relay.Raise", "writes Relay.Raise"]);
  assert.deepEqual(await uses("Raise", "from"), ["reads Relay.Level", "writes Relay.Level"]);
  assert.deepEqual(await uses("Later", "from"), ["calls Relay.Ping"]);
  const twins = await usedBy("Twins", "from");
  assert.deepEqual(twins.rows.map(r => r.member).sort(), ["TwinA", "TwinB"]);
  assert.match(twins.note, /share the same compiled code/);
  assert.match((await usedBy("TwinA")).note, /share the same compiled code/);
  const count = await usedBy("count");
  assert.deepEqual([count.code, count.rows], [false, []]);
  await refused("explorer.usedby", {engine: "unity", id: relay.id, member: "Nope"}, /has no Nope/);

  // A type from the saved list, or an open object that only knows its class name.
  for (const type of [{module: "Assembly-CSharp.dll", ns: "Game", name: "Relay"}, {full: "Game.Relay"}])
    assert.equal((await request("explorer.usedby", {engine: "unity", type, member: "Ping"})).rows.length, 2);

  // The object is destroyed between listing and clicking.
  const phantom = unity({class: "Phantom", instance: "first"});
  await request("ref.call", {ref: {...phantom, method: "Roar"}});
  await request("ref.call", {ref: {...phantom, method: "Vanish"}});
  await refused("ref.call", {ref: {...phantom, method: "Roar"}}, /no live Phantom/);
  await refused("ref.write", {ref: {...phantom, field: "hp"}, value: 1}, /./);

  const d = await dump();
  const value = name => d.type("Game." + name).values[0];
  assert.deepEqual([value("Mask"), value("Big"), value("Small")],
    [{name: "All", value: 4294967295}, {name: "Huge", value: 1099511627776}, {name: "Minus", value: -1}]);
  const max = d.type("Game.DebugTuning").fields.find(f => f.name === "Max");
  assert.deepEqual([max.type, max.const, max.value], ["int", true, "5"]);

  const soldier = d.type("Game.Soldier");
  assert.deepEqual([soldier.base, soldier.interfaces, soldier.extra.access], ["Game.Unit", ["Game.ITarget"], "public"]);
  assert.equal(d.type("Game.OnDied").kind, "delegate");
  assert.equal(d.type("Game.ITarget").kind, "interface");
  assert.equal(d.type("Game.Two").kind, "struct");
  assert.equal(d.type("Game.Two").size, 8);
  assert.deepEqual(d.type("Game.Unit").events, [{type: "OnDied", name: "Died"}, {type: "OnDied", name: "Spawned"}]);
  assert.deepEqual(d.type("Game.Unit").extra.static_events, ["Spawned"]);
  const cs = d.out("dump.cs");
  for (const line of ["public class Soldier : Game.Unit, Game.ITarget", "All = 4294967295,", "const int Max = 5;", "static event OnDied Spawned"])
    assert.ok(cs.includes(line), "dump.cs lacks " + line);
  assert.deepEqual(d.type("Game.GameManager").extra.nested, ["Settings", "SessionState"]);
  assert.ok(d.type("Game.GameManager.Settings"));
  assert.ok(d.type("System.Collections.Generic.List`1").notes);
  assert.ok(d.type("Game.Broken").notes, "an unreadable class is listed with a note");
  assert.equal(d.type("Game.Broken").fields[0].name, "ok");
  assert.ok(d.types.indexOf(d.type("Game.Broken")) < d.types.length - 1, "types after it are still listed");

  const method = (type, name) => d.type(type).methods.find(m => m.name === name);
  assert.equal(method("Game.Soldier", "Aim").signature,
    "int32_t Game_Soldier__Aim (Game_Soldier_o* __this, UnityEngine_Vector3_o at, Team_o _int, const MethodInfo* method);");
  assert.equal(method("Game.Combat", "Two").signature, "Game_Two_o Game_Combat__Two (const MethodInfo* method);");
  assert.equal(method("Game.Combat", "Ref").signature, "int32_t* Game_Combat__Ref (const MethodInfo* method);");
  assert.equal(method("Game.Combat", "Ref").returns, "ref int");
  assert.ok(method("Game.Timer", "Tick").rva > 0);

  const script = JSON.parse(d.out("script.json"));
  const aim = script.ScriptMethod.find(m => m.Name === "Game.Soldier$$Aim");
  assert.equal(aim.Address, method("Game.Soldier", "Aim").rva);
  assert.equal(aim.Signature, method("Game.Soldier", "Aim").signature);
  assert.deepEqual(script.Addresses, [...new Set(script.ScriptMethod.map(m => m.Address))].sort((a, b) => a - b));
  const literal = script.ScriptString.find(s => s.Value === "Loaded literal");
  assert.ok(literal.Address > 0);
  assert.ok(script.ScriptMetadata.some(m => m.Name === "Game.Player_TypeInfo" && m.Signature === "Il2CppClass*" && m.Address > 0));
  assert.ok(script.ScriptMetadataMethod.some(m => m.Name.startsWith("Method$Game.Player.") && m.MethodAddress > 0));

  const strings = JSON.parse(d.out("stringliteral.json"));
  assert.deepEqual(strings.map(s => s.value), ["Hello", "Loaded literal", "", "caf\u00e9 \"x\""]);
  assert.equal(Number(strings[1].address), literal.Address);

  const header = d.out("il2cpp.h");
  assert.match(header, /struct Game_Loadout_StaticFields/);
  assert.match(header, /Team__Blue = 1,/);
  assert.match(header, /Il2CppValue_8 bonus;/);
  compile(d);
});

// Tale of Immortal has FindObjectsOfType(type, includeInactive) and not FindObjectsOfType(type).
process.env.FAKE_NO_SHORT_FIND = "1";
await session(assembly, async ({request}) => {
  await request("types.build", {engine: "unity"});
  while ((await request("types.status", {engine: "unity"})).state === "building") await sleep(50);
  const inUse = await request("explorer.shape", {engine: "unity", base: "MonoBehaviour", live: true});
  assert.deepEqual([inUse.live_note, ...inUse.results.map(r => r.title).sort()], ["", "Boss", "Phantom", "Player"]);
});
delete process.env.FAKE_NO_SHORT_FIND;

// Find a value in the game's objects.
await session(assembly, async ({request}) => {
  const engine = "unity";
  const done = async (op, args) => {
    await request(op, {engine, ...args});
    for (let i = 0; i < 100; i++, await sleep(50)) {
      const s = await request("fields.status", {engine});
      if (!s.running) return s;
    }
    assert.fail("the search never finished");
  };
  const rows = async () => (await request("fields.results", {engine})).rows;
  const row = (list, cls, field) => list.find(r => r.class === cls && r.field === field);
  assert.equal((await request("fields.status", {engine})).can, true);

  await done("fields.first", {kind: "whole", value: 50});
  const gold = row(await rows(), "Player", "gold");
  assert.equal(gold.value, 50);
  assert.equal(gold.type, "int32");
  assert.equal(gold.ref.instance, "first", "the only Player is found again after a restart");

  // A feature made from the row holds the same member.
  const added = await request("features.add", {feature: {kind: "freeze", name: "Hold gold", value_type: gold.type, value: 777, target: gold.ref}});
  await request("features.toggle", {id: added.id, on: true});
  await sleep(300);
  await request("fields.set", {engine, row: gold.row, value: 1});
  await sleep(300);
  assert.equal((await request("ref.read", {ref: gold.ref})).value, 777);
  await request("features.remove", {id: added.id});

  await request("ref.write", {ref: gold.ref, value: 900});
  await done("fields.next", {mode: "increased"});
  assert.equal(row(await rows(), "Player", "gold").previous, 900);

  // A read-only static cannot be changed, so it is not a result.
  await done("fields.first", {kind: "any", value: 7311});
  assert.deepEqual((await rows()).map(r => r.field), ["mana"]);

  // A destroyed object stays in memory with its old value, and is never read again.
  await done("fields.first", {kind: "whole", value: 300});
  const boss = row(await rows(), "Boss", "hp");
  assert.ok(boss);
  const bossClass = (await request("explorer.classes", {engine, filter: "Boss"})).classes.find(c => c.name === "Boss").id;
  await request("explorer.invoke", {engine, id: bossClass, member: "Respawn", args: []});
  await assert.rejects(request("fields.set", {engine, row: boss.row, value: 5}), /gone/);
  await done("fields.next", {mode: "unchanged"});
  assert.equal(row(await rows(), "Boss", "hp"), undefined);

  // Limited to one class, as "Find a value in these objects" asks.
  await done("fields.first", {kind: "any", value: 450, type: bossClass});
  assert.deepEqual((await rows()).map(r => `${r.class}.${r.field}=${r.value}`), ["Boss.hp=450"]);
  assert.equal((await request("fields.reset", {engine})).first_done, false);
});

await session(noFromType, async ({request, classPage, dump}) => {
  assert.ok((await request("discover", {engine: "unity"})).categories.length);
  assert.ok((await classPage("Player")).methods.length);
  await request("ref.read", {ref: unity({class: "Player", field: "team", instance: "first"})});
  await request("ref.read", {ref: unity({class: "Player", field: "spawn", instance: "first"})});
  const d = await dump();
  assert.equal(d.type("Game.Mask").values[0].value, 4294967295);
  // Without class_from_type the size of a struct or enum field is unknown, and the header says so.
  assert.match(d.out("il2cpp.h"), /team at 0x[0-9A-F]+ is left out: its size is unknown/);
  compile(d, ["team", "spawn", "bonus"]);
});

await session(noFromName, async ({request}) => {
  assert.equal((await request("game.info")).version, "2.4.1");
  assert.ok((await request("discover", {engine: "unity"})).categories.length);
  assert.equal((await request("ref.read", {ref: unity({class: "Player", field: "gold"})})).value, 50);
});
console.log("il2cpp discover: ok");
