import { createInterface } from "node:readline";
// Exercise the built SDK against the bundled host only. Each run owns its files.
import assert from "node:assert/strict";
import net from "node:net";
import { spawn } from "node:child_process";
import { createHash } from "node:crypto";
import { once } from "node:events";
import { copyFileSync, existsSync, renameSync, mkdirSync, mkdtempSync, rmSync, readdirSync, readFileSync, writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { setTimeout as sleep } from "node:timers/promises";

const [host, assembly, dll] = process.argv.slice(2);
assert.equal(basename(host), "FakeUnity.exe");
const dir = mkdtempSync(join(process.cwd(), "seer-fixture-"));
for (const path of [host, assembly, dll]) copyFileSync(path, join(dir, basename(path)));
const data = join(dir, "FakeUnity_Data", "il2cpp_data", "Metadata");
mkdirSync(data, { recursive: true });
const metadata = join(data, "global-metadata.dat");
const output = join(dir, "dump", "il2cpp", "global-metadata.dat");

function fixture(version, stride, count) {
  const header = 8 + count * stride;
  const b = Buffer.alloc(header + count * 8);
  b.writeUInt32LE(0xfab11baf);
  b.writeUInt32LE(version, 4);
  for (let i = 0; i < count; i++) {
    b.writeUInt32LE(header + i * 8, 8 + i * stride);
    b.writeUInt32LE(8, 12 + i * stride);
    if (stride === 12) b.writeUInt32LE(2, 16 + i * stride);
  }
  return b;
}

async function connect(child, previous) {
  const line = await once(createInterface({input:child.stdout}), "line", {signal: AbortSignal.timeout(9000)});
  const url = line[0].toString().trim();
  assert.ok(/^http:\/\/127\.0\.0\.1:\d+\/\?t=[0-9a-f]{32}$/.test(url), "Fixture did not return a session");
  const current = new URL(url);
  const key = current.searchParams.get("t");
  const rejected = async path => {
    const response = await fetch(current.origin + path);
    assert.equal(response.status, 403);
    await response.text();
  };
  await rejected("/");
  await rejected("/export");
  const crossSite = await fetch(current.origin + "/export" + current.search, {
    headers: {Origin:"https://untrusted.invalid"}
  });
  assert.equal(crossSite.status, 403);
  await crossSite.text();
  assert.equal((await (await fetch(current.origin + "/health")).json()).ok, false);
  assert.equal((await (await fetch(current.origin + "/health" + current.search)).json()).ok, true);
  if (previous) {
    const old = new URL(previous).searchParams.get("t");
    assert.ok(key !== old, "Session key was reused");
    await rejected("/?t=" + old);
  }
  const page = await fetch(url);
  assert.equal(page.status, 200);
  assert.equal(page.headers.get("cache-control"), "no-store");
  assert.equal(page.headers.get("x-frame-options"), "DENY");
  // Only the page's own inline scripts may run: each is listed by hash, nothing else is.
  const policy = page.headers.get("content-security-policy");
  const scripts = [...(await page.text()).matchAll(/<script\b[^>]*>([\s\S]*?)<\/script>/g)]
    .map(m => `'sha256-${createHash("sha256").update(m[1].replace(/\r\n?/g, "\n")).digest("base64")}'`);
  assert.ok(scripts.length, "The page has no script");
  assert.equal(policy.match(/script-src ([^;]*)/)?.[1], scripts.join(" "));
  assert.doesNotMatch(policy.match(/default-src ([^;]*)/)[1], /unsafe-inline/);
  const socket = new WebSocket(url.replace("http:", "ws:").replace("/?", "/ws?"));
  await once(socket, "open", {signal: AbortSignal.timeout(3000)});
  let id = 0;
  const request = (op, args = {}, expected = true) => new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(Error(op + " timed out")), 5000);
    socket.onmessage = event => {
      // Keep 64-bit integers as their digits: a double cannot hold them.
      const m = JSON.parse(event.data, (_, v, c) => typeof v === "number" && !Number.isSafeInteger(v) && /^-?\d+$/.test(c.source) ? c.source : v);
      if (m.id !== id) return;
      clearTimeout(timer);
      if (m.ok === expected) resolve(expected ? m.result : m.error);
      else reject(Error(op + " unexpected reply " + m.error));
    };
    socket.send(JSON.stringify({ id: ++id, op, args }));
  });
  return {request, url, socket};
}

async function expectGold(value) {
  for (let i = 0; i < 35; ++i) {
    const file = join(dir, "status.txt");
    if (existsSync(file) && readFileSync(file, "utf8").includes("gold " + value + " ")) return;
    await sleep(80);
  }
  throw Error("Game did not report gold " + value);
}

async function exportMetadata(request, input, expectedError) {
  writeFileSync(metadata, input);
  let state = await request("dump.run", {parts: ["metadata"]});
  for (let n = 0; state.busy && n < 60; n++) {
    await sleep(50);
    state = await request("dump.status");
  }
  assert.equal(state.busy, false);
  if (expectedError) {
    assert.match(state.errors.join(" "), expectedError);
    assert.ok(!state.files.includes("il2cpp/global-metadata.dat"));
  } else {
    assert.deepEqual(state.errors, []);
    assert.ok(state.files.includes("il2cpp/global-metadata.dat"));
    assert.deepEqual(readFileSync(output), input);
  }
}

let previous;
for (let run = 0; run < 3; ++run) {
  const child = spawn(join(dir, basename(host)), ["10", "600", "--test-pipe"], {cwd: dir, windowsHide: true});
  const exited = once(child, "exit");
  const {socket, request, url} = await connect(child, previous);
  previous = url;
  try {
    assert.ok((await request("engines")).some(e => e.id === "unity" && e.ready));
    assert.ok((await request("explorer.classes", {engine: "unity"})).classes.length);
    // 64-bit values are exact through the scanner, memory writes and native refs.
    const wide = "81985529216486895", raw = text => JSON.rawJSON(text);
    const scanned = async () => {
      for (let i = 0; i < 300 && (await request("scan.status")).busy; i++) await sleep(50);
      return (await request("scan.results", {limit: 500})).rows;
    };
    await request("scan.first", {type: "int64", value: raw(wide)});
    let rows = await scanned();
    // previous is what matched. Some heap copies change before the results are read.
    assert.deepEqual([...new Set(rows.map(r => r.previous))], [wide]);
    const spot = rows.find(r => r.static && r.module.startsWith("FakeUnity.exe+"));
    assert.ok(spot, "The fixture's own value was not found");
    await request("mem.write", {address: spot.address, type: "int64", value: raw("81985529216486897")});
    assert.equal((await request("mem.value", {address: spot.address})).int64, "81985529216486897");
    assert.match(await request("mem.write", {address: spot.address, type: "int64"}, false), /missing "value"/);
    assert.match(await request("hooks.toggle", {name: "overlay.present", on: false}, false), /menu hooks stay on/);
    await request("scan.next", {mode: "increased"});
    assert.ok((await scanned()).some(r => r.address === spot.address && r.value === "81985529216486897"));
    const native = {engine: "native", type: "address", address: spot.address, value_type: "int64"};
    assert.equal((await request("ref.write", {ref: native, value: raw("-9223372036854775807")})).value, "-9223372036854775807");
    await request("scan.reset");
    // The signature picks between overloads that take as many arguments.
    const cls = (await request("explorer.classes", {engine: "unity", filter: "Player"})).classes.find(c => c.name === "Player");
    const hero = (await request("explorer.invoke", {engine: "unity", id: cls.id, member: "__instances"})).result[0];
    const health = async () => (await request("ref.read", {ref: {engine: "unity", ns: "Game", class: "Player", instance: "first", field: "health"}})).value;
    const before = await health();
    await request("explorer.invoke", {engine: "unity", id: hero.id, member: "Heal", args: [1.5], signature: ["Single amount"]});
    assert.equal(await health(), before + 1.5);
    // Freeze and set keep 64-bit values exact, in the game and in the saved file.
    const player = name => ({engine: "unity", ns: "Game", class: "Player", instance: "first", field: name});
    const holds = async (name, want) => {
      let value;
      for (let i = 0; i < 40 && value !== want; i++) {
        if (i) await sleep(50);
        value = (await request("ref.read", {ref: player(name)})).value;
      }
      assert.equal(value, want, name);
    };
    const kept = "81985529216486899", most = "18446744073709551615";
    const saved64 = async name => (await request("features.list")).defs.find(item => item.name === name);
    if (run === 0) {
      const xp = await request("features.add", {feature: {kind: "freeze", name: "Hold xp", value_type: "int64", value: raw("81985529216486897"), target: player("xp")}});
      await request("features.toggle", {id: xp.id, on: true});
      await holds("xp", "81985529216486897");
      await request("features.value", {id: xp.id, value: raw(kept)});
      await holds("xp", kept);
      const coins = await request("features.add", {feature: {kind: "set", name: "Fill coins", value_type: "uint64", value: raw(most), target: player("coins")}});
      await request("features.trigger", {id: coins.id});
      await holds("coins", most);
    } else if (run === 1) {
      const xp = await saved64("Hold xp"), coins = await saved64("Fill coins");
      assert.equal(xp.value, kept);
      assert.equal(coins.value, most);
      await holds("xp", kept);
      await request("features.trigger", {id: coins.id});
      await holds("coins", most);
      for (const id of [xp.id, coins.id]) await request("features.remove", {id});
    }
    const list = async () => (await request("features.list")).defs;
    const target = {engine:"unity", ns:"Game", class:"Player", instance:"first", field:"gold"};
    if (!run) {
      const values = (await request("discover", {engine:"unity"})).categories.flatMap(c => c.items);
      const player = values.find(v => v.ref?.instance === "static:Game.GM::Core._mainCharacters[0]" && v.member === "_currentHp");
      assert.ok(player, "Missing the character stored under GM.Core");
      assert.equal((await request("ref.read", {ref:{engine:"unity", ...player.ref}})).value, 37.5);
      // Objects the game replaces must be looked up again, not read from the cache.
      for (const [type, field, action, before, after] of [["Run","turns","NewGame",1,2], ["Boss","hp","Respawn",300,450]]) {
        const ref = {engine:"unity", ns:"Game", class:type, field};
        assert.equal((await request("ref.read", {ref})).value, before);
        assert.equal((await request("ref.read", {ref})).value, before);
        await request("ref.call", {ref:{engine:"unity", ns:"Game", class:type, method:action}});
        assert.equal((await request("ref.read", {ref})).value, after, type + " was read from a replaced object");
      }
      // A static reference field must receive the object itself.
      const title = {engine:"unity", ns:"Game", class:"Run", field:"title"};
      assert.equal((await request("ref.write", {ref:title, value:"Second run"})).value, "Second run");
      // Reference fields take anything assignable and nothing else.
      const held = field => ({engine:"unity", ns:"Game", class:"Holder", field});
      const idOf = async field => (await request("ref.read", {ref:held(field)})).value;
      const soldier = await idOf("soldier"), squad = await idOf("squad"), stranger = await idOf("stranger");
      for (const [field, value] of [["asUnit",soldier], ["asTarget",soldier], ["asObject",stranger], ["asObject",squad], ["asUnits",squad], ["asUnit",null]])
        assert.equal((await request("ref.write", {ref:held(field), value}).catch(e => { throw Error(field + " " + value + " " + e.message); })).value, value, field + " refused " + value);
      for (const [field, value] of [["asUnit",stranger], ["asTarget",stranger], ["asUnits",soldier], ["asUnit","obj:0x1234"]]) {
        await request("ref.write", {ref:held(field), value}, false).catch(e => { throw Error(field + " " + value + " " + e.message); });
        assert.equal(await idOf(field), field === "asUnits" ? squad : field === "asTarget" ? soldier : null, field + " took " + value);
      }
      // A skipped method returns zero of its own type, and runs again once switched off.
      for (const [method, real, skipped] of [["Float",7,0], ["Double",14,0], ["Long",30064771079,0], ["Two","7, 2","0, 0"],
          ["Three","7, 2, 3","0, 0, 0"], ["Five","7, 2, 3, 4, 5","0, 0, 0, 0, 0"], ["Ref",9,0]]) {
        const ref = {engine:"unity", ns:"Game", class:"Combat", method};
        const skip = await request("features.add", {feature:{kind:"patch", target:ref, name:"Skip " + method, bytes:"C3"}});
        for (const [on, expected] of [[true,skipped], [false,real], [true,skipped], [false,real]]) {
          await request("features.toggle", {id:skip.id, on});
          assert.equal((await request("ref.call", {ref}).catch(e => { throw Error(method + " " + on + " " + e.message); })).result, expected, method + (on ? " skipped" : " restored"));
        }
        await request("features.remove", {id:skip.id});
      }
      const nested = values.find(v => v.ref?.instance === "static:GameManager.SessionState::state.player" && v.member === "health");
      assert.ok(nested, "Missing the root held by a nested class");
      assert.equal((await request("ref.read", {ref:{engine:"unity", ...nested.ref}})).value, 64);
      for (const [route, expected] of [["Players[key:7]",83], ["Party[id:19]",49]]) {
        const instance = "static:Game.Roster::" + route;
        const hit = values.find(v => v.ref?.instance === instance && v.member === "health");
        assert.ok(hit, "Missing " + instance);
        const ref = {engine:"unity", ...hit.ref};
        assert.equal((await request("ref.read", {ref})).value, expected);
        const missing = {...ref, instance:instance.replace(/:\d+\]/, ":999]")};
        assert.equal((await request("ref.read", {ref:missing})).value, null);
      }
      const f = await request("features.add", {feature: {kind: "set", target, name: "Fixture?t=" + "a".repeat(32), value: 41}});
      const log = JSON.stringify(await request("logs.tail"));
      assert.ok(log.includes("Fixture?t=[redacted]") && !log.includes("a".repeat(32)));
      await request("features.update", {id: f.id, patch: {name: "Saved"}});
      await request("features.update", {id: f.id, patch: {kind: "invalid"}}, false);
      assert.equal((await list()).find(item => item.id === f.id).kind, "set");
      await request("features.trigger", {id: f.id});
      await expectGold(41);
      const lock = await request("features.add", {feature: {kind:"freeze", target, name:"Hold gold", value:73}});
      await request("features.toggle", {id:lock.id,on:true});
      await expectGold(73);
      await request("features.value", {id:lock.id,value:82});
      await expectGold(82);
      await request("features.value", {id:lock.id}, false);
      const config = join(dir, "mod_features.json");
      const saved = readFileSync(config);
      const before = await list();
      mkdirSync(config + ".tmp");
      await request("features.add", {feature:{name:"Rejected",kind:"freeze",target,value:99}}, false);
      await request("features.update", {id:lock.id,patch:{name:"Rejected",value:99}}, false);
      await request("features.remove", {id:lock.id}, false);
      assert.deepEqual(await list(), before);
      // Switches, values and hotkeys stay on when they cannot be written, and the list says so.
      await request("features.toggle", {id:lock.id,on:false});
      await request("features.toggle", {id:lock.id,on:true});
      await request("features.value", {id:lock.id,value:99});
      await expectGold(99);
      await request("features.value", {id:lock.id,value:82});
      await sleep(800);
      assert.equal((await request("features.list")).saveFailed, true);
      renameSync(config + ".tmp", config + ".blocked");
      assert.deepEqual(readFileSync(config), saved);
      assert.equal((await list()).find(item => item.id === lock.id).value, 82);
      await expectGold(82);
      await request("features.update", {id:lock.id,patch:{name:"Saved freeze",value:91}});
      await expectGold(91);
      await request("features.hotkey", {id:lock.id,hotkey:"F9"});
      await request("settings.set", {hint: false});
      await exportMetadata(request, Buffer.alloc(4), /truncated/i);
      assert.ok(!existsSync(output));
      await exportMetadata(request, fixture(29, 8, 30));
    } else if (run === 1) {
      assert.equal((await request("settings.get")).hint, false);
      const f = (await list()).find(item => item.name === "Saved");
      assert.ok(f);
      const lock = (await list()).find(item => item.name === "Saved freeze");
      assert.ok(lock?.enabled);
      assert.equal(lock.value,91);
      assert.equal(lock.hotkey,"F9");
      await expectGold(91);
      await request("features.trigger", {id:f.id});
      await sleep(800);
      await expectGold(91);
      await request("features.toggle",{id:lock.id,on:false});
      await request("features.trigger",{id:f.id});
      await expectGold(41);
      await sleep(750);
      await expectGold(41);
      await request("features.remove",{id:lock.id});
      await request("features.remove", {id: f.id});
      assert.equal((await list()).length, 0);
      const original = readFileSync(output);
      await exportMetadata(request, fixture(41, 12, 31), /unsupported metadata version 41/i);
      assert.deepEqual(readFileSync(output), original);
      await exportMetadata(request, fixture(39, 12, 31));
      assert.match(readFileSync(join(dir, "dump", "il2cpp", "metadata.txt"), "utf8"), /v39.*31 sections/);
    } else {
      assert.equal((await list()).length, 0);
      await expectGold(50);
    }
    const key = new URL(url).searchParams.get("t");
    assert.ok(!JSON.stringify(await request("logs.tail")).includes(key), "Session leaked to log history");
    assert.ok(!readFileSync(join(dir, "seer.log"), "utf8").includes(key), "Session leaked to disk");
  } finally {
    socket.close();
    assert.equal((await exited)[0], 0);
    renameSync(join(dir, "status.txt"), join(dir, "status-" + run + ".txt"));
  }
}

// Server robustness. Each case gets its own host, so a stalled client cannot disturb the checks above.
async function withHost(body) {
  const child = spawn(join(dir, basename(host)), ["240", "600", "--test-pipe"], {cwd: dir, windowsHide: true});
  const exited = once(child, "exit");
  let session;
  try {
    session = await connect(child);
    await body(session);
  } finally {
    session?.socket.close();
    child.kill();
    await exited;
  }
}

// Strangers that never finish their headers must not lock the key holder out.
await withHost(async ({request, url}) => {
  const current = new URL(url);
  const held = [];
  const started = Date.now();
  for (let i = 0; i < 16; i++) {
    const socket = net.connect(Number(current.port), "127.0.0.1");
    socket.on("error", () => {}).resume();
    const closed = new Promise(resolve => socket.on("close", () => resolve(Date.now() - started)));
    await once(socket, "connect");
    socket.write("G");
    held.push({socket, closed});
  }
  const trickle = setInterval(() => held.forEach(h => h.socket.writable && h.socket.write("E")), 1000);
  try {
    const health = await fetch(current.origin + "/health" + current.search, {signal: AbortSignal.timeout(3000)});
    assert.equal((await health.json()).ok, true);
    await request("ping");
    assert.ok(await Promise.race([held[0].closed, sleep(2000)]) < 5000, "The oldest stranger kept its slot");
    const last = await Promise.race([held.at(-1).closed, sleep(14000)]);
    assert.ok(last >= 9000 && last < 13000, "Headers need one ten second deadline, closed after " + last);
    await request("ping");
  } finally {
    clearInterval(trickle);
    held.forEach(h => h.socket.destroy());
  }
});

// A websocket the test reads by hand, so it can stop reading like a sleeping tab.
async function rawDashboard(url) {
  const current = new URL(url);
  const socket = net.connect(Number(current.port), "127.0.0.1");
  socket.on("error", () => {});
  await once(socket, "connect");
  socket.write(`GET /ws${current.search} HTTP/1.1\r\nHost: ${current.host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: c2Vlcg==\r\n\r\n`);
  const [head] = await once(socket, "data");
  assert.ok(head.toString().startsWith("HTTP/1.1 101"));
  socket.pause();
  const messages = [];
  let buffer = head.subarray(head.indexOf("\r\n\r\n") + 4);
  const parse = chunk => {
    buffer = Buffer.concat([buffer, chunk]);
    while (buffer.length >= 2) {
      let length = buffer[1] & 0x7f, at = 2;
      if (length === 126) { if (buffer.length < 4) return; length = buffer.readUInt16BE(2); at = 4; }
      else if (length === 127) { if (buffer.length < 10) return; length = Number(buffer.readBigUInt64BE(2)); at = 10; }
      if (buffer.length < at + length) return;
      messages.push(JSON.parse(buffer.subarray(at, at + length).toString()));
      buffer = buffer.subarray(at + length);
    }
  };
  return {socket, messages, read: () => socket.on("data", parse).resume()};
}

// A tab that stops reading must not hold up the game or the other dashboards, and must catch up later.
await withHost(async ({request, socket, url}) => {
  const slow = await rawDashboard(url);
  // Many watches on a value that always moves (the Windows clock) fill its buffers quickly.
  for (let i = 0; i < 4000; i++) await request("watches.add", {expr: "0x7FFE0008", type: "uint32"});
  const times = [];
  socket.addEventListener("message", event => {
    const m = JSON.parse(event.data);
    if (m.event === "watch") times.push(m.data.t);
  });
  await sleep(10000);
  const seen = times.length;
  await sleep(2000);
  assert.ok(times.length - seen >= 4, "A stalled client stopped the events, got " + (times.length - seen));
  await request("ping");
  const newest = times.at(-1);
  slow.read();
  const snapshots = () => slow.messages.filter(m => m.event === "watch").map(m => m.data.t);
  for (let i = 0; i < 100 && !(snapshots().at(-1) > newest); i++) await sleep(100);
  assert.ok(snapshots().at(-1) > newest, "The slow client never caught up");
  assert.ok(!slow.socket.destroyed && !slow.socket.readableEnded, "The slow client was dropped");
  assert.deepEqual(snapshots(), [...snapshots()].sort((a, b) => a - b));
  // Windows buffers some old ones itself (over 1 MB on some versions). After those must come a jump to the newest.
  const gaps = snapshots().map((t, i, all) => i ? t - all[i - 1] : 0);
  assert.ok(Math.max(...gaps) > 2000, `Old snapshots piled up: ${snapshots().length} of ${times.length}, longest gap ${Math.max(...gaps)} ms`);
  slow.socket.destroy();
});

// Address expressions may nest as deeply as a request can hold.
await withHost(async ({request}) => {
  const at = async expr => BigInt((await request("mem.resolve", {expr})).address);
  assert.equal(await at("0x30 - 0x10+0x5"), 0x25n);
  const bits = (await request("hello")).arch === "x86" ? 32 : 64; // [x] reads one pointer
  const header = BigInt.asUintN(bits, Buffer.from((await request("mem.read", {expr: "GameAssembly.dll", size: 8})).bytes.replaceAll(" ", ""), "hex").readBigUInt64LE());
  assert.equal(await at("[ [GameAssembly.dll+8-8]-[GameAssembly.dll] + GameAssembly.dll ] + 0x10-8"), header + 8n);
  for (const bad of ["[1", "1]", "[]", "[1]"]) await request("mem.resolve", {expr: bad}, false);
  const depth = 400000;
  await request("mem.resolve", {expr: "[".repeat(depth) + "1" + "]".repeat(depth)}, false);
  await request("ping");
});

// A request may nest 256 levels, counting its own braces. Deeper ones are refused before anything walks them.
await withHost(async ({request, socket}) => {
  const send = text => new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(Error("No reply to a request of " + text.length + " bytes")), 5000);
    socket.onmessage = event => {
      const m = JSON.parse(event.data);
      if (m.event) return;
      clearTimeout(timer);
      resolve(m);
    };
    socket.send(text);
  });
  const arrays = n => "[".repeat(n) + "]".repeat(n);
  const objects = n => '{"a":'.repeat(n) + "1" + "}".repeat(n);
  for (const nest of [arrays, objects]) {
    // The request is one level and "args" another, so these totals are exactly 256, 257 and 100000.
    for (const [levels, ok] of [[256, true], [257, false], [100000, false]]) {
      const inId = await send(`{"id":${nest(levels - 1)},"op":"ping"}`);
      const inArgs = await send(`{"id":7,"op":"ping","args":{"x":${nest(levels - 2)}}}`);
      for (const reply of [inId, inArgs]) {
        assert.equal(reply.ok, ok, `${levels} levels gave ${JSON.stringify(reply).slice(0, 80)}`);
        if (!ok) assert.match(reply.error, /nested/);
      }
      assert.equal(inArgs.id, 7);
      await request("ping");
    }
  }
  // Brackets inside a string are text, and an escaped quote or backslash does not end or extend one.
  const brackets = await send(JSON.stringify({id: 8, op: "ping", args: {x: '"\\' + "[{".repeat(1000) + '\\"['}}));
  assert.equal(brackets.ok, true);
  assert.equal((await send(`{"id":9,"op":"ping","args":{"x":"\\\\","y":${arrays(300)}}}`)).ok, false);
});

// Live watch values keep the server up only while a dashboard is there to see them.
writeFileSync(join(dir, "seer.ini"), "idle_minutes=1\r\n");
await withHost(async ({request, socket, url}) => {
  const current = new URL(url);
  await request("watches.add", {expr: "0x7FFE0008", type: "uint32"});
  await sleep(70000);
  await request("ping");
  socket.close();
  await sleep(70000);
  // Another program may have taken the port since, so only our key counts.
  const alive = await fetch(current.origin + "/health" + current.search, {signal: AbortSignal.timeout(3000)})
    .then(response => response.json()).then(body => body.ok, () => false);
  assert.ok(!alive, "The server never idled out after the dashboard closed");
});
// Each session starts the game again over files a user could have left behind.
async function session(body, seconds = 6) {
  const child = spawn(join(dir, basename(host)), [String(seconds), "300", "--test-pipe"], {cwd: dir, windowsHide: true});
  const exited = once(child, "exit");
  // A hung game never exits on its own.
  const hung = setTimeout(() => child.kill(), 30000 + seconds * 1000);
  try {
    const {socket, request, url} = await connect(child);
    try {
      // The fixture expects at least one engine call from a worker thread before it exits.
      assert.ok((await request("explorer.classes", {engine:"unity"})).classes.length);
      await body(request, url);
      // A feature still ticking at exit would leave the fixture's thread attach unbalanced.
      for (const f of (await request("features.list")).defs)
        if (f.enabled) await request("features.toggle", {id:f.id, on:false});
    } finally { socket.close(); }
  } finally {
    assert.equal((await exited)[0], 0);
    clearTimeout(hung);
  }
}
const featureFile = join(dir, "mod_features.json");
const gold = {engine:"unity", ns:"Game", class:"Player", instance:"first", field:"gold"};
const featureNames = async request => (await request("features.list")).defs.map(f => f.name).sort();

// One wrong-typed entry is skipped on its own, and the user's file stays recoverable.
const damaged = JSON.stringify({version:1, features:[
  {name:5},
  {name:"Bad flag", kind:"freeze", target:gold, value:1, enabled:"yes"},
  {name:"Bad offset", kind:"patch", bytes:"90", patch_offset:"x", target:gold},
  {name:"Good", kind:"freeze", target:gold, value:64, enabled:true}]});
writeFileSync(featureFile, damaged);
await session(async request => {
  assert.deepEqual(await featureNames(request), ["Good"]);
  await expectGold(64);
  assert.ok(readdirSync(dir).some(n => n.startsWith("mod_features.broken.") && readFileSync(join(dir, n), "utf8") === damaged));
});

const damagedOffsets = JSON.stringify({
  targets:[{name:5, anchors:[{kind:"string"}]}],
  rvas:{Odd:{module:7, rva:"0x10"}, Fine:{module:"GameAssembly.dll", rva:"0x40"}},
  structs:{Bad:{size:4, fields:{hp:"0x10 int32"}}}});
writeFileSync(join(dir, "mod_offsets.json"), damagedOffsets);
await session(async request => {
  const {targets} = await request("targets.list");
  assert.equal(targets.find(t => t.name === "Fine")?.status, "ok");
  assert.equal(targets.find(t => t.name === "Odd")?.status, "broken");
  assert.ok(readdirSync(dir).some(n => n.startsWith("mod_offsets.broken.") && readFileSync(join(dir, n), "utf8") === damagedOffsets));
});
rmSync(join(dir, "mod_offsets.json"));

// A list where an object belongs is a broken file: keep it, and keep the good backup.
const backup = JSON.stringify({version:1, features:[{name:"Kept", kind:"freeze", target:gold, value:5}]});
const listOnly = JSON.stringify([{name:"Lost", kind:"freeze", target:gold, value:6}]);
writeFileSync(featureFile + ".bak", backup);
writeFileSync(featureFile, listOnly);
await session(async request => {
  assert.deepEqual(await featureNames(request), ["Kept"]);
  assert.equal(readFileSync(featureFile + ".bak", "utf8"), backup);
  assert.ok(readdirSync(dir).some(n => n.startsWith("mod_features.broken.") && readFileSync(join(dir, n), "utf8") === listOnly));
});

// A patch saved as on stays on while its target is missing, and goes in once it appears.
const patch = (name, target) => ({name, kind:"patch", bytes:"90", target:{type:"target", name:target}, enabled:true});
writeFileSync(featureFile, JSON.stringify({version:1, features:[
  patch("Waits", "Late"), patch("Given up", "Never"), {name:"Good", kind:"freeze", target:gold, value:64}]}));
// Switches and values reach the file a moment later.
const savedOn = async name => { await sleep(800); return JSON.parse(readFileSync(featureFile)).features.find(f => f.name === name).enabled; };
await session(async request => {
  const defs = async name => (await request("features.list")).defs.find(f => f.name === name);
  const waits = await defs("Waits");
  assert.equal(waits.enabled, true);
  assert.equal(waits.available, false);
  await request("features.value", {id:(await defs("Good")).id, value:65});
  assert.equal(await savedOn("Waits"), true, "Saving another feature dropped a waiting patch");
  await request("features.update", {id:waits.id, patch:{name:"Waits"}});
  assert.equal((await defs("Waits")).enabled, true);
  await request("features.toggle", {id:(await defs("Given up")).id, on:false});
  assert.equal(await savedOn("Given up"), false);

  const at = "GameAssembly.dll+0x40";
  const byte = async () => (await request("mem.read", {expr:at, size:1})).bytes.slice(0, 2);
  const original = await byte();
  await request("offsets.pin", {section:"rvas", name:"Late", entry:{module:"GameAssembly.dll", rva:"0x40"}});
  for (let i = 0; i < 40 && await byte() !== "90"; i++) await sleep(100);
  assert.equal(await byte(), "90");
  await request("features.toggle", {id:waits.id, on:false});
  assert.equal(await byte(), original);
});

// Overlapping patches: the bytes are always the original plus whatever is still on, in any order.
writeFileSync(featureFile, JSON.stringify({version:1, features:[]}));
await session(async request => {
  const rva = {type:"module", module:"GameAssembly.dll", rva:"0x40"};
  const add = async (name, bytes, patch_offset) => (await request("features.add", {feature:{name, kind:"patch", bytes, patch_offset, target:rva}})).id;
  const wide = await add("Wide", "90 90 90", 0), mid = await add("Mid", "CC", 1), tail = await add("Tail", "F4 F4", 2);
  const read = async () => (await request("mem.read", {expr:"GameAssembly.dll+0x40", size:4})).bytes.replace(/ /g, "");
  const o = (await read()).match(/../g);
  const set = (id, on) => request("features.toggle", {id, on});
  for (const order of [[wide, mid, tail], [tail, mid, wide], [mid, wide, tail]]) {
    await set(wide, true); await set(mid, true); await set(tail, true);
    assert.equal(await read(), "90CCF4F4");
    for (const id of order) await set(id, false);
    assert.equal(await read(), o.join(""));
  }
  await set(wide, true); await set(mid, true); await set(wide, false);
  assert.equal(await read(), o[0] + "CC" + o[2] + o[3]);
  await set(mid, false);
  assert.equal(await read(), o.join(""));
});

// Keeping a broken file never replaces one kept earlier, even within the same second.
const stamp = ms => { const d = new Date(ms), two = n => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())}_${two(d.getHours())}-${two(d.getMinutes())}-${two(d.getSeconds())}`; };
const earlier = [];
for (let s = -1; s < 30; s++) {
  earlier.push(join(dir, `mod_features.broken.${stamp(Date.now() + s * 1000)}.json`));
  writeFileSync(earlier.at(-1), "kept earlier");
}
const garbled = "not json {";
writeFileSync(featureFile, garbled);
await session(async () => {
  for (const file of earlier) assert.equal(readFileSync(file, "utf8"), "kept earlier");
  assert.ok(readdirSync(dir).some(n => n.startsWith("mod_features.broken.") && readFileSync(join(dir, n), "utf8") === garbled));
});

// An approved match is remembered across restarts, and asked about again once it is gone.
const offsetFile = join(dir, "mod_offsets.json");
writeFileSync(featureFile, JSON.stringify({version:1, features:[]}));
writeFileSync(join(dir, "seer.ini"), "repair_policy=ask\r\n");
writeFileSync(offsetFile, JSON.stringify({
  targets:[{name:"Pick", module:"GameAssembly.dll", anchors:[{kind:"rva", rva:"0x40"}, {kind:"rva", rva:"0x80"}], seen:{site:"0x100"}}],
  unity:{"Purse":{ns:"Game", class:"Player", field:"glod"}}}));
const found = async (request, name) => (await request("targets.list")).targets.find(t => t.name === name);
await session(async request => {
  for (const [name, wanted] of [["Pick", c => Number(c.rva) === 0x80], ["Purse", () => true]]) {
    const target = await found(request, name);
    assert.equal(target.status, "pending");
    const index = target.candidates.findIndex(wanted);
    await request("targets.approve", {name, rva:target.candidates[index].rva, index});
  }
  await request("targets.save");
});
await session(async request => {
  const pick = await found(request, "Pick");
  assert.equal(pick.status, "ok", "The approved match was forgotten");
  assert.equal(Number(pick.rva), 0x80);
  assert.equal((await found(request, "Purse")).status, "ok", "The approved binding was not saved");
});
const saved = JSON.parse(readFileSync(offsetFile));
saved.targets.find(t => t.name === "Pick").anchors[1].rva = "0x90";
writeFileSync(offsetFile, JSON.stringify(saved));
await session(async request => {
  assert.equal((await found(request, "Pick")).status, "pending");
});
rmSync(offsetFile);
rmSync(join(dir, "seer.ini"));

// A packed or protected module can have garbage headers: the dump must get through it.
await session(async request => {
  const u32 = async at => Buffer.from((await request("mem.read", {expr:at, size:4})).bytes.replace(/ /g, ""), "hex").readUInt32LE();
  const exportDir = `GameAssembly.dll+0x${(await u32("GameAssembly.dll+0x3C") + 0x88).toString(16)}`;
  const original = await u32(exportDir);
  const dumpNative = async () => {
    let state = await request("dump.run", {parts:["native"]});
    for (let n = 0; state.busy && n < 200; n++) { await sleep(50); state = await request("dump.status"); }
    assert.equal(state.busy, false);
    assert.ok(state.files.includes("native/modules.txt"));
  };
  await dumpNative();
  assert.match(readFileSync(join(dir, "dump", "native", "exports", "GameAssembly.dll.txt"), "utf8"), /0x[0-9A-F]{8} fake_setup/);
  const cpp = readFileSync(join(dir, "dump", "native", "types.jsonl"), "utf8").trim().split("\n").map(JSON.parse).find(t => t.name === "SeerRttiProbe");
  assert.ok(cpp, "RTTI class missing from the native type list");
  assert.equal(cpp.module, "GameAssembly.dll");
  assert.ok(cpp.extra.vtable > 0 && cpp.methods[0].rva > 0 && cpp.methods[0].virtual);
  await request("mem.write", {address:exportDir, type:"uint32", value:0x7ffffff0});
  try {
    await dumpNative();
  } finally {
    await request("mem.write", {address:exportDir, type:"uint32", value:original});
  }
});

// A value that starts in one 1 MB read and ends in the next is still found.
await session(async request => {
  let state = await request("scan.first", {type:"double", value:123456.789});
  for (let n = 0; state.busy && n < 400; n++) { await sleep(50); state = await request("scan.status"); }
  assert.equal(state.busy, false);
  const {rows} = await request("scan.results", {limit:500});
  assert.ok(rows.some(r => (BigInt(r.address) & 0xffffn) === 0xfffcn), "Missed a value on the read boundary");
});

const menuFile = join(dir, "mod_menu.json");
const keptCopy = text => readdirSync(dir).some(n => n.startsWith("mod_menu.broken.") && readFileSync(join(dir, n), "utf8") === text);

// A menu file that needs cleaning is copied before it is rewritten.
const oddKey = JSON.stringify({version:1, title:"Mine", hotkey:"NotAKey"});
writeFileSync(menuFile, oddKey);
await session(async request => {
  assert.equal((await request("menu.get")).layout.title, "Mine");
  assert.ok(keptCopy(oddKey), "The original menu file was not kept");
  assert.equal(JSON.parse(readFileSync(menuFile + ".bak", "utf8")).title, "Mine");
});

// One wrong-typed value in the menu file is skipped on its own, and everything still starts.
const oddTypes = JSON.stringify({version:1, width:1e300, title:7, tabs:[
  {name:5, items:[{type:7}, {type:"header", text:"Kept"}]}]});
writeFileSync(menuFile, oddTypes);
await session(async request => {
  const {layout} = await request("menu.get");
  assert.deepEqual(layout.tabs, [{name: "Tab", icon: "", items:[{type:"header", text:"Kept"}]}]);
  assert.equal(layout.width, 1600);
  assert.ok(keptCopy(oddTypes));
});

await session(async request => {
  // Long text is cut between characters, so the layout still saves.
  const long = n => "a".repeat(n - 1) + "\u00e9";
  const {layout} = await request("menu.set", {layout:{title:long(60), tabs:[{name:long(40), items:[{type:"text", text:long(200)}]}]}});
  assert.equal(layout.title, "a".repeat(59));
  assert.equal(layout.tabs[0].name, "a".repeat(39));
  assert.equal(layout.tabs[0].items[0].text, "a".repeat(199));
});

await session(async request => {
  // Ids made from long names fit LoatheFeature.id, which is char[64], and stay unique.
  const name = "a".repeat(80);
  for (let i = 0; i < 2; i++) await request("features.add", {feature:{name, kind:"freeze", value:5, target:gold}});
  const ids = (await request("features.list")).defs.filter(f => f.name === name).map(f => f.id);
  assert.equal(new Set(ids).size, 2);
  assert.ok(ids.every(id => id.length < 64), "Ids are too long: " + ids);
  for (const id of ids) await request("features.remove", {id});
});

await session(async request => {
  const add = async feature => (await request("features.add", {feature})).id;
  const clamp = await add({name:"Keep gold", kind:"clamp", value:80, clamp_min:10, clamp_max:90, max:100, group:"Money", target:gold});
  const loose = await add({name:"Loose", kind:"freeze", value:1, target:gold});
  const world = await add({name:"World", kind:"freeze", value:1, group:"World", target:gold});
  const coins = await add({name:"More", kind:"set", value:1, group:"Money", target:gold});
  await request("menu.set", {layout:{title:"All", tabs:[{name:"All", items:[{type:"all-features"}]}]}});
  const drawn = async () => (await request("menu.resolved")).menu.tabs[0].items;
  assert.deepEqual((await drawn()).map(i => i.text), ["Loose", "Money", "Keep gold", "More", "World", "World"]);
  // A clamp's slider shows its lower limit, moves it, and stops at the upper one.
  const slider = async () => (await drawn()).find(i => i.id === clamp).value;
  const saved = async () => (await request("features.list")).defs.find(f => f.id === clamp);
  assert.equal(await slider(), 10);
  await request("features.value", {id:clamp, value:40});
  assert.equal(await slider(), 40);
  assert.equal((await saved()).clamp_min, 40);
  await request("features.value", {id:clamp, value:200});
  assert.equal(await slider(), 90);
  assert.equal((await saved()).clamp_min, 90);
  for (const id of [clamp, loose, world, coins]) await request("features.remove", {id});

  // A saved call feature sends its stored values to the game.
  const health = async () => (await request("ref.read", {ref:{...gold, field:"health"}})).value;
  const heal = await add({name:"Heal", kind:"call", args:[2.5], target:{engine:"unity", ns:"Game", class:"Player", instance:"first", method:"Heal", signature:["Single amount"]}});
  const before = await health();
  await request("features.trigger", {id:heal});
  await sleep(300);
  assert.equal(await health(), before + 2.5);
  await request("features.remove", {id:heal});
});
rmSync(menuFile);

// The game's own thread can use the feature API while the features are working, including
// from inside a method that a feature is calling.
writeFileSync(featureFile, JSON.stringify({version:1, features:[
  {name:"Polled", kind:"freeze", value:64, enabled:true, target:gold},
  // Property freezes write through the setter, which only the main thread may run.
  ...[1, 2, 3].map(n => ({name:"Speed " + n, kind:"freeze", value:9, enabled:true, target:{engine:"unity", ns:"Game", class:"Player", instance:"first", property:"Speed"}})),
  {name:"Self off", kind:"toggle", enabled:true, target:{engine:"unity", ns:"Game", class:"Player", instance:"first", method:"SelfOff"}}]}));
writeFileSync(join(dir, "poll.flag"), "");
await session(async (request, url) => {
  const status = () => readFileSync(join(dir, "status.txt"), "utf8");
  const enabled = async () => (await request("features.list")).defs.find(f => f.name === "Self off").enabled;
  const restored = async times => {
    for (let i = 0; i < 40 && !status().includes(`self ${times}/${times} `); i++) await sleep(100);
    assert.match(status(), new RegExp(`self ${times}/${times} `), "The feature was not put back");
    assert.equal(await enabled(), false);
  };
  await expectGold(64);
  await restored(1);
  await request("features.toggle", {id:"self-off", on:true});
  await restored(2);
  // The same method run from the dashboard: the engine call holds the engine while the
  // freezes hold the features, and the game thread needs both to move on.
  const cls = (await request("explorer.classes", {engine:"unity", filter:"Player"})).classes.find(c => c.name === "Player");
  const hero = (await request("explorer.invoke", {engine:"unity", id:cls.id, member:"__instances"})).result[0];
  for (let i = 0; i < 20; i++) await request("explorer.invoke", {engine:"unity", id:hero.id, member:"SelfOff", args:[true]});
  // A rescan holds the target lock while it waits for the engine, and the engine is busy
  // with a game method that is about to ask for a target.
  const other = new WebSocket(url.replace("http:", "ws:").replace("/?", "/ws?"));
  await once(other, "open", {signal: AbortSignal.timeout(3000)});
  const found = request("explorer.invoke", {engine:"unity", id:hero.id, member:"FindTarget"});
  await sleep(100);
  other.send(JSON.stringify({id:1, op:"targets.rescan", args:{name:""}}));
  await found;
  other.close();
  await sleep(1000);
  assert.ok(Number(status().match(/stall (\d+)/)[1]) < 2000, "A call on the game thread stalled: " + status());
});
rmSync(join(dir, "poll.flag"));

// Saving runs behind the changes: quick ones become few writes, a failed one is retried,
// nothing old comes back after an add, edit or delete, and a change right before the game
// exits is kept.
writeFileSync(featureFile, JSON.stringify({version:1, features:[{name:"Polled", kind:"freeze", value:64, enabled:true, target:gold}]}));
await session(async (request, url) => {
  const saved = () => JSON.parse(readFileSync(featureFile)).features;
  const savedValue = () => saved().find(f => f.name === "Polled").value;
  const failed = async () => (await request("features.list")).saveFailed;
  const set = value => request("features.value", {id:"polled", value});

  await sleep(800);
  const writes = new Set([savedValue()]);
  const started = Date.now();
  for (let v = 1000; v < 1100; v++) { await set(v); writes.add(savedValue()); await sleep(10); }
  const most = Math.ceil((Date.now() - started) / 300) + 2;
  await sleep(800);
  writes.add(savedValue());
  assert.equal(savedValue(), 1099);
  assert.ok(writes.size <= most, `${writes.size} writes for 100 quick changes, expected at most ${most}`);

  const warned = () => readFileSync(join(dir, "seer.log"), "utf8").split("active in the game but not saved").length - 1;
  mkdirSync(featureFile + ".tmp");
  for (const v of [500, 501, 502]) { await set(v); await sleep(600); }
  assert.equal(await failed(), true);
  assert.equal(savedValue(), 1099);
  assert.equal(warned(), 1, "A failed save should be logged once");
  rmSync(featureFile + ".tmp", {recursive: true});
  await set(503);
  await sleep(800);
  assert.equal(await failed(), false);
  assert.equal(savedValue(), 503);

  const other = new WebSocket(url.replace("http:", "ws:").replace("/?", "/ws?"));
  await once(other, "open", {signal: AbortSignal.timeout(3000)});
  let value = 2000, sliding = true;
  const slider = (async () => {
    while (sliding) { other.send(JSON.stringify({id:1, op:"features.value", args:{id:"polled", value: ++value}})); await sleep(7); }
  })();
  for (let i = 0; i < 15; i++) {
    const temp = await request("features.add", {feature:{name:"Temp " + i, kind:"freeze", value:1, target:gold}});
    assert.ok(saved().some(f => f.name === "Temp " + i));
    await request("features.update", {id:temp.id, patch:{name:"Edited " + i}});
    await sleep(320);
    assert.ok(saved().some(f => f.name === "Edited " + i), "An older copy replaced an edit");
    await request("features.remove", {id:temp.id});
    assert.equal(saved().length, 1);
    await sleep(320);
    assert.equal(saved().length, 1, "An older copy brought back a deleted feature");
  }
  sliding = false;
  await slider;
  other.close();
  await sleep(800);
  assert.equal(savedValue(), value);
  writeFileSync(join(dir, "exit.flag"), "");
}, 24);
assert.equal(JSON.parse(readFileSync(featureFile)).features[0].value, 123, "A change made just before exit was lost");
rmSync(join(dir, "exit.flag"));

// An exported menu keeps the player's own hotkey. It is a pack at the end of the DLL.
{
  const game = join(dir, "player");
  mkdirSync(join(game, "FakeUnity_Data"), {recursive: true});
  for (const path of [host, assembly]) copyFileSync(path, join(game, basename(path)));
  const pack = Buffer.from(JSON.stringify({format:1, game:{id:"fake", exes:["FakeUnity.exe"]},
    features:[{id:"rebind", name:"Rebind", kind:"freeze", value:1, hotkey:"F5", target:gold},
      ...["moved", "old"].map(id => ({id, name:id, kind:"clamp", value:80, clamp_min:10, clamp_max:90, target:gold}))]}));
  // A player's clamp slider is its lower limit. An older file only holds the unused "value".
  writeFileSync(join(game, "seer_player.json"), JSON.stringify({version:1, features:{moved:{clamp_min:30}, old:{value:80}}}));
  const length = Buffer.alloc(8);
  length.writeBigUInt64LE(BigInt(pack.length));
  writeFileSync(join(game, "version.dll"), Buffer.concat([readFileSync(dll), pack, length, Buffer.from("SEERPAK1")]));
  writeFileSync(join(game, "hotkey.flag"), "");
  const child = spawn(join(game, basename(host)), ["3", "100"], {cwd: game, windowsHide: true});
  assert.equal((await once(child, "exit", {signal: AbortSignal.timeout(20000)}))[0], 0);
  const kept = JSON.parse(readFileSync(join(game, "seer_player.json"))).features;
  assert.equal(kept.rebind.hotkey, "F6");
  assert.equal(kept.moved.clamp_min, 30);
  assert.equal(kept.old.clamp_min, 10);
}
