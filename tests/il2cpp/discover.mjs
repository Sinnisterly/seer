// Discover, dump and missing optional exports, against the fake IL2CPP game.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { copyFileSync, mkdtempSync, readFileSync } from "node:fs";
import { basename, join } from "node:path";
import { createInterface } from "node:readline";
import { setTimeout as sleep } from "node:timers/promises";

const [host, assembly, dll, noFromType, noFromName] = process.argv.slice(2);

async function session(ga, body) {
  const dir = mkdtempSync(join(process.cwd(), "seer-il2cpp-"));
  for (const path of [host, ga, dll]) copyFileSync(path, join(dir, basename(path)));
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
      return readFileSync(join(dir, "dump", "il2cpp", "dump.cs"), "utf8");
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
  const live = await request("explorer.inspect", {engine: "unity", id: player.find(m => m.link?.startsWith("obj:")).link});
  assert.deepEqual(live.sections.flatMap(s => s.members).find(m => m.name === "team").choices, teams);

  // The object is destroyed between listing and clicking.
  const phantom = unity({class: "Phantom", instance: "first"});
  await request("ref.call", {ref: {...phantom, method: "Roar"}});
  await request("ref.call", {ref: {...phantom, method: "Vanish"}});
  await refused("ref.call", {ref: {...phantom, method: "Roar"}}, /no live Phantom/);
  await refused("ref.write", {ref: {...phantom, field: "hp"}, value: 1}, /./);

  const cs = await dump();
  for (const line of ["All = 4294967295,", "Huge = 1099511627776,", "Minus = -1,", "const int Max = 5;"])
    assert.ok(cs.includes(line), "dump.cs lacks " + line);
});

await session(noFromType, async ({request, classPage, dump}) => {
  assert.ok((await request("discover", {engine: "unity"})).categories.length);
  assert.ok((await classPage("Player")).methods.length);
  await request("ref.read", {ref: unity({class: "Player", field: "team", instance: "first"})});
  await request("ref.read", {ref: unity({class: "Player", field: "spawn", instance: "first"})});
  assert.ok((await dump()).includes("All = 4294967295,"));
});

await session(noFromName, async ({request}) => {
  assert.equal((await request("game.info")).version, "2.4.1");
  assert.ok((await request("discover", {engine: "unity"})).categories.length);
  assert.equal((await request("ref.read", {ref: unity({class: "Player", field: "gold"})})).value, 50);
});
console.log("il2cpp discover: ok");
