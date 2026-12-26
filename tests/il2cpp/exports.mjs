// Finding the il2cpp functions when GameAssembly.dll does not export them, against the fake game.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { copyFileSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { createInterface } from "node:readline";
import { setTimeout as sleep } from "node:timers/promises";

const [host, assembly, dll, plain, renamed, noGetters] = process.argv.slice(2);

// The names the fake player looks up, in its order, standing in for a known Unity version's list.
const source = readFileSync(new URL("fake_player.cpp", import.meta.url), "utf8");
const list = macro => [...source.split(`#define ${macro}(X)`)[1].split(/\r?\n\r?\n|#define/)[0].matchAll(/X\((\w+)\)/g)].map(m => m[1]);
const order = [...list("FUNCTIONS"), ...list("GETTERS")].join();

async function run({player, hidden = true, env = {}}) {
  const dir = mkdtempSync(join(process.cwd(), "seer-il2cpp-exports-"));
  for (const path of [host, assembly, dll, player]) copyFileSync(path, join(dir, basename(path)));
  if (hidden) {
    const file = join(dir, basename(assembly));
    writeFileSync(file, readFileSync(file, "latin1").replaceAll("\0il2cpp_", "\0jl2cpp_"), "latin1");
  }
  const child = spawn(join(dir, basename(host)), ["40", "1500", "--test-pipe"], {cwd: dir, windowsHide: true, env: {...process.env, ...env}});
  const exited = once(child, "exit");
  try {
    const [line] = await once(createInterface({input: child.stdout}), "line", {signal: AbortSignal.timeout(30000)});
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
    const log = () => readFileSync(join(dir, "seer.log"), "utf8");
    // The explorer is ready, or has said why not.
    for (let i = 0; i < 200 && !/stays off|IL2CPP features are disabled/.test(log()); i++) {
      if ((await send("explorer.classes", {engine: "unity", filter: "DebugTuning"})).result?.classes?.length) break;
      await sleep(100);
    }
    const reply = await send("explorer.classes", {engine: "unity", filter: "DebugTuning"});
    const found = reply.result?.classes?.find(c => c.name === "DebugTuning");
    const fields = found && (await send("explorer.class", {engine: "unity", id: found.id})).result.fields;
    assert.equal(child.exitCode, null, "the game is still running");
    socket.close();
    return {log: log(), fields: fields && Object.fromEntries(fields.map(f => [f.name, f]))};
  } finally {
    child.kill();
    await exited;
  }
}

const found = (log, n, from) => assert.match(log, new RegExp(`Found \\d+ il2cpp functions: 0 from the export table, ${n} from ${from}`), log);
const total = order.split(",").length;

// UnityPlayer.dll looked them all up by name.
let r = await run({player: plain});
found(r.log, total, "UnityPlayer\\.dll");
assert.match(r.log, /From UnityPlayer\.dll: .*domain_get/, r.log);
const expected = r.fields;
assert.ok(expected.MaxHealth && expected.mana, "the explorer reads a class");

// The exports are there but passed over: every answer is the same as theirs.
r = await run({player: plain, hidden: false, env: {SEER_IL2CPP_SKIP: "export"}});
found(r.log, total, "UnityPlayer\\.dll");
assert.match(r.log, new RegExp(`${total} of ${total} answers equal the export table's`), r.log);

// Scrambled names: taken by their order.
r = await run({player: renamed, env: {SEER_IL2CPP_ORDER: order}});
found(r.log, total, "their order in UnityPlayer\\.dll");
assert.deepEqual(r.fields, expected);

// Getters nobody looked up: read straight from the game's structures.
r = await run({player: noGetters, env: {FAKE_CORE_FIELDS: "1"}});
assert.match(r.log, /, 6 from known classes/, r.log);
assert.deepEqual(r.fields, expected);

// Any doubt means off.
for (const env of [{SEER_IL2CPP_ORDER: order, FAKE_BAD_SLOT: "1"}, {SEER_IL2CPP_ORDER: order + ",extra"}]) {
  r = await run({player: renamed, env});
  assert.match(r.log, /Could not find these il2cpp functions, so the explorer stays off: .*domain_get/, r.log);
  assert.equal(r.fields, undefined);
}
console.log("il2cpp export fallbacks passed");
