/* Run with Node 22+ from the game directory, with the local dashboard running.
   This reads declarations only and never prints the dashboard access token. */
const fs = require("node:fs");
const { strict: assert } = require("node:assert");
// Supply the current dashboard link via redirected stdin. Never pass it as an argument.
if (process.stdin.isTTY) throw Error("Pipe the dashboard link to stdin.");
const input = fs.readFileSync(0, "utf8").trim();
assert(/^http:\/\/127\.0\.0\.1:\d{1,5}\/\?t=[a-f0-9]{32}$/.test(input), "Expected a local Seer dashboard link");
const url = new URL(input);
url.protocol = "ws:";
url.pathname = "/ws";
const socket = new WebSocket(url);
let id = 0, reply;
const timeout = setTimeout(() => { console.error("Explorer timed out"); process.exit(1); }, 60000);
socket.onmessage = event => {
  const m = JSON.parse(event.data);
  if (m.id === id) reply(m);
};
async function request(op, args = {}) {
  const m = await new Promise(resolve => {
    reply = resolve;
    socket.send(JSON.stringify({ id: ++id, op, args: { engine: "unreal", ...args } }));
  });
  assert(m.ok, op + " failed");
  return m.result;
}
socket.onerror = () => { console.error("Local dashboard connection failed"); process.exit(1); };
socket.onopen = async () => {
  try {
    const info = await request("game.info");
    console.log(info.engine, info.engineVersion, info.graphics);
    let total = 0;
    for (const filter of ["Player", "Actor", "Texture2D", "Pawn", "World", "Controller"]) {
      const classes = (await request("explorer.classes", { filter })).classes;
      const c = classes.find(x => x.name === filter);
      assert(c, "Missing class " + filter);
      const a = await request("explorer.class", { id: c.id });
      const tree = await request("explorer.tree", { parent: c.id });
      assert(!tree.truncated, "Incomplete tree for " + filter);
      for (const group of ["fields", "methods"]) {
        const names = new Set(a[group].map(x => x.name));
        assert.equal(names.size, a[group].length, filter + " duplicate " + group);
        for (const node of tree.nodes) {
          if (group === "fields" ? node.kind.endsWith("Property") : node.kind === "Function") {
            assert(names.has(node.name), filter + " missing " + node.name);
            total++;
          }
        }
      }
      console.log(filter, a.fields.length, "fields", a.methods.length, "methods");
    }
    assert(total > 0, "No declarations checked");
    console.log(total, "direct declarations matched");
  } catch (e) {
    console.error(e.message);
    process.exitCode = 1;
  } finally {
    socket.close();
    clearTimeout(timeout);
  }
};
