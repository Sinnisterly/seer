// What mod_offsets.json bindings and method refs may touch, against the fake IL2CPP game.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { copyFileSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { createInterface } from "node:readline";

const [host, assembly, dll] = process.argv.slice(2);
const dir = mkdtempSync(join(process.cwd(), "seer-bindings-"));
for (const path of [host, assembly, dll]) copyFileSync(path, join(dir, basename(path)));
const player = {ns: "Game", class: "Player"};
writeFileSync(join(dir, "mod_offsets.json"), JSON.stringify({unity: {
  "Player.Health": {...player, field: "helth"},
  "Player.AddGold": {...player, method: "AddGold", params: 2},
  "Player.GodMode": {...player, method: "GetGodMode", params: 1},
}}));

async function session(body) {
  const child = spawn(join(dir, basename(host)), ["6", "600", "--test-pipe"], {cwd: dir, windowsHide: true});
  const exited = once(child, "exit");
  try {
    const [line] = await once(createInterface({input: child.stdout}), "line", {signal: AbortSignal.timeout(9000)});
    const socket = new WebSocket(line.trim().replace("http:", "ws:").replace("/?", "/ws?"));
    await once(socket, "open", {signal: AbortSignal.timeout(3000)});
    let id = 0;
    const send = (op, args = {}) => new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(Error(op + " timed out")), 5000);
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
      if (why) assert.match(m.error, why);
    };
    await body({request, refused});
    socket.close();
  } finally {
    child.kill();
    await exited;
  }
}

const log = () => readFileSync(join(dir, "seer.log"), "utf8");
const ref = extra => ({engine: "unity", ...player, instance: "first", ...extra});
const health = {engine: "unity", binding: "Player.Health"};

const saved = () => JSON.parse(readFileSync(join(dir, "mod_offsets.json"), "utf8")).unity["Player.Health"].field;

try {
  // An approval lives in memory until Save.
  await session(async ({request}) => {
    await request("targets.approve", {name: "Player.Health", index: 0, rva: ""});
    assert.equal((await request("targets.list")).unsaved, true);
    assert.equal(saved(), "helth", "Approve wrote the file");
  });
  await session(async ({request, refused}) => {
    const value = async field => (await request("ref.read", {ref: ref({field})})).value;
    const target = async name => (await request("targets.list")).targets.find(t => t.name === name);
    const view = async id => (await request("features.list")).features.find(f => f.id === id);

    // A name guess waits for the user, and nothing goes through it until then.
    const guess = await target("Player.Health");
    assert.equal(guess.status, "pending");
    assert.match(guess.candidates[0].note, /helth -> health/);
    assert.equal((await target("Player.GodMode")).status, "broken", "Get was matched to Set");
    assert.equal((await request("ref.read", {ref: health})).value, null);
    await refused("ref.write", {ref: health, value: 7});
    assert.equal(await value("health"), 100);
    const freeze = await request("features.add", {feature: {kind: "freeze", name: "Hold health", value: 55, target: health}});
    await refused("features.toggle", {id: freeze.id, on: true});
    assert.match((await view(freeze.id)).reason, /needs your approval/);
    assert.equal(await value("health"), 100);

    // Stated params name one overload.
    await refused("ref.call", {ref: ref({method: "AddGold", params: 2}), args: [5]}, /2 argument/);
    await refused("ref.call", {ref: {engine: "unity", binding: "Player.AddGold"}, args: [5]});
    assert.equal(await value("gold"), 50);
    await refused("ref.call", {ref: ref({method: "Heal", params: 0})}, /Heal/);
    // A custom feature records params 0 without asking the game.
    await request("ref.call", {ref: ref({method: "SetGodMode", params: 0}), args: [true]});
    assert.equal(await value("godMode"), true);
    await request("ref.call", {ref: ref({method: "AddGold"}), args: [5]});
    assert.equal(await value("gold"), 55);

    // Skipping a method whose code other methods share would skip them all.
    const skip = await request("features.add", {feature: {kind: "patch", name: "Skip reset", bytes: "C3", target: ref({method: "ResetAll"})}});
    await refused("features.toggle", {id: skip.id, on: true});
    assert.match(log(), /Skip reset: .*shares its code/);
    const own = (cls, method) => ({engine: "unity", ns: "Game", class: cls, method});
    const tick = await request("features.add", {feature: {kind: "patch", name: "Skip tick", bytes: "C3", target: own("Timer", "Tick")}});
    await request("features.toggle", {id: tick.id, on: true});
    await request("features.toggle", {id: tick.id, on: false});
    const drain = await request("features.add", {feature: {kind: "patch", name: "Skip drain", bytes: "C3", target: own("BulletPool", "Drain")}});
    await refused("features.toggle", {id: drain.id, on: true});
    assert.match(log(), /Skip drain: .*generic class/);

    // Constants are never written.
    const red = {engine: "unity", ns: "", class: "Team", instance: "static", field: "Red"};
    await refused("ref.write", {ref: red, value: 1});
    assert.equal((await request("ref.read", {ref: red})).value, "Red");

    await request("targets.approve", {name: "Player.Health", index: 0, rva: ""});
    await request("features.toggle", {id: freeze.id, on: true});
    for (let i = 0; i < 40 && await value("health") !== 55; i++) await new Promise(r => setTimeout(r, 50));
    assert.equal(await value("health"), 55);

    // When a game closes, IL2CPP waits for every time a thread was ever attached. A frozen
    // value writes 20 times a second, so it must not attach, and Discover only once.
    const attached = async () => {
      await new Promise(r => setTimeout(r, 700));  // the game writes the file twice a second
      return +readFileSync(join(dir, "status.txt"), "utf8").match(/attached (\d+)/)[1];
    };
    const before = await attached();
    await value("health");
    assert.ok((await request("discover")).scanned > 3);
    const more = await attached() - before;
    assert.ok(more < 8, `A frozen value and one Discover attached ${more} times`);

    await request("targets.rescan", {name: ""});
    assert.equal((await target("Player.Health")).status, "ok", "A rescan forgot the approval");
    await request("features.toggle", {id: freeze.id, on: false});
    await request("targets.save");
    assert.equal(saved(), "health");
    await new Promise(r => setTimeout(r, 600));  // feature changes are saved after 300 ms, and closing kills the game
  });
  await session(async ({request}) => {
    const after = (await request("targets.list")).targets.find(t => t.name === "Player.Health");
    assert.equal(after.status, "ok", "The approval did not survive a restart");
    assert.equal((await request("ref.write", {ref: health, value: 42})).value, 42);
  });
  console.log("Bindings, overload, shared code and constant checks passed.");
} finally {
  rmSync(dir, {recursive: true, force: true, maxRetries: 10, retryDelay: 200});
}
