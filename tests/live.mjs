// Starts a real game with a linked test copy of Seer (see tests/host/link.cpp) and talks to its dashboard.
import { spawn } from "node:child_process";
import { once } from "node:events";
import { copyFileSync, existsSync, readFileSync, rmSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { setTimeout as sleep } from "node:timers/promises";

// hidden: on its own Windows desktop, for a game that would otherwise take over the screen.
export async function play(exe, dll, args = [], { as = "version.dll", env = {}, hidden = false, start = 15 } = {}) {
  const dir = dirname(exe), link = join(dir, "seer-test-link.txt");
  for (const f of [link, join(dir, "seer.log"), join(dir, "mod_features.json")]) rmSync(f, { force: true });
  copyFileSync(dll, join(dir, as));
  const [run, runArgs] = hidden
    ? ["powershell", ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", fileURLToPath(new URL("hidden.ps1", import.meta.url)), "-Exe", exe, "-Arguments", args.join(" ")]]
    : [exe, args];
  const game = spawn(run, runArgs, { cwd: hidden ? import.meta.dirname : dir, stdio: "ignore", env: { SEER_GAMES_DIR: join(dir, "seer-games"), ...process.env, ...env } });
  let ended = null;
  game.on("exit", (code) => { ended = code; });
  const log = () => (existsSync(join(dir, "seer.log")) ? readFileSync(join(dir, "seer.log"), "utf8") : "");
  try {
    let url = "";
    for (let i = 0; i < start * 10 && !url; i++) {
      if (ended !== null) throw new Error(`The game ended with ${ended} before Seer was ready\n${log()}`);
      await sleep(100);
      if (existsSync(link)) url = readFileSync(link, "utf8").trim();
    }
    if (!url) throw new Error("Seer never wrote its link\n" + log());
    const ws = new WebSocket(url.replace("http:", "ws:").replace("/?", "/ws?"));
    await once(ws, "open");
    const waiting = new Map();
    let id = 0, raw = "";
    ws.onmessage = (e) => { raw = e.data; const m = JSON.parse(raw); waiting.get(m.id)?.(m); waiting.delete(m.id); };
    // Rejects with the error the dashboard would show.
    const ask = (op, a = {}) => new Promise((ok, fail) => {
      waiting.set(++id, (m) => (m.ok ? ok(m.result) : fail(new Error(m.error))));
      setTimeout(() => fail(new Error(`${op} got no answer in 30 seconds`)), 30000).unref();
      ws.send(JSON.stringify({ id, op, args: a }));
    });
    const until = async (what, f, seconds = 15) => {
      let last;
      for (const end = Date.now() + seconds * 1000; Date.now() < end; await sleep(100)) {
        try { last = await f(); } catch (e) { last = e.message; continue; }
        if (last) return last;
      }
      throw new Error(`${what} did not happen in ${seconds} seconds (last: ${JSON.stringify(last)})\n${log()}`);
    };
    return { dir, game, ask, until, log, raw: () => raw, alive: () => ended === null, stop: async () => { ws.close(); if (ended === null) { game.kill(); await once(game, "exit"); } } };
  } catch (e) {
    if (ended === null) game.kill();
    throw e;
  }
}
