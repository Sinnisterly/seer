// Exercise the built SDK against the bundled host only. Each run owns its files.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { copyFileSync, existsSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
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

async function connect(previous) {
  const log = join(dir, "seer.log");
  for (let attempt = 0; attempt < 60; ++attempt) {
    const text = existsSync(log) ? readFileSync(log, "utf8") : "";
    const url = text.match(/http:\/\/127\.0\.0\.1:\d+\/\?t=\w+/)?.[0];
    if (url && url !== previous) {
      const socket = new WebSocket(url.replace("http:", "ws:").replace("/?", "/ws?"));
      await once(socket, "open", {signal: AbortSignal.timeout(3000)});
      let id = 0;
      const request = (op, args = {}, expected = true) => new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(Error(op + " timed out")), 5000);
        socket.onmessage = event => {
          const m = JSON.parse(event.data);
          if (m.id !== id) return;
          clearTimeout(timer);
          if (m.ok === expected) resolve(m.result);
          else reject(Error(op + " unexpected reply " + m.error));
        };
        socket.send(JSON.stringify({ id: ++id, op, args }));
      });
      return {request, url, socket};
    }
    await sleep(100);
  }
  throw Error("Fixture dashboard did not start");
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
for (let run = 0; run < 2; ++run) {
  const child = spawn(join(dir, basename(host)), ["8", "600"], {cwd: dir, windowsHide: true});
  const exited = once(child, "exit");
  const {socket, request, url} = await connect(previous);
  previous = url;
  try {
    assert.ok((await request("engines")).some(e => e.id === "unity" && e.ready));
    assert.ok((await request("explorer.classes", {engine: "unity"})).classes.length);
    const list = async () => (await request("features.list")).defs;
    if (!run) {
      const f = await request("features.add", {feature: {kind: "set", target: {}, name: "Fixture", value: 4}});
      await request("features.update", {id: f.id, patch: {name: "Saved"}});
      await request("features.update", {id: f.id, patch: {kind: "invalid"}}, false);
      assert.equal((await list()).find(item => item.id === f.id).kind, "set");
      await request("settings.set", {hint: false});
      await exportMetadata(request, Buffer.alloc(4), /truncated/i);
      assert.ok(!existsSync(output));
      await exportMetadata(request, fixture(29, 8, 30));
    } else {
      assert.equal((await request("settings.get")).hint, false);
      const f = (await list()).find(item => item.name === "Saved");
      assert.ok(f);
      await request("features.remove", {id: f.id});
      assert.equal((await list()).length, 0);
      const original = readFileSync(output);
      await exportMetadata(request, fixture(41, 12, 31), /unsupported metadata version 41/i);
      assert.deepEqual(readFileSync(output), original);
      await exportMetadata(request, fixture(39, 12, 31));
      assert.match(readFileSync(join(dir, "dump", "il2cpp", "metadata.txt"), "utf8"), /v39.*31 sections/);
    }
  } finally {
    socket.close();
    assert.equal((await exited)[0], 0);
  }
}
