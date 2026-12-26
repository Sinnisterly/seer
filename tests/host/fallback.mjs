// Every way a game can end up without a menu drawn inside it, forced in a test game: the menu
// window has to take over each time. Usage: node fallback.mjs RenderGame.exe seer.dll [VulkanGame.exe]
import assert from "node:assert/strict";
import {spawn} from "node:child_process";
import {copyFileSync, mkdtempSync, readFileSync, rmSync, writeFileSync} from "node:fs";
import {basename, join} from "node:path";
import {once} from "node:events";

const [host, dll, vulkanHost] = process.argv.slice(2);
const window_ = /drawn by Windows desktop overlay/;
const ingame = /drawn by the ImGui overlay/;

async function run(name, exe, args, fail, check) {
  const dir = mkdtempSync(join(process.cwd(), "seer-fallback-"));
  copyFileSync(exe, join(dir, basename(exe)));
  copyFileSync(dll, join(dir, "version.dll"));
  writeFileSync(join(dir, "mod_menu.json"), JSON.stringify({version: 1, enabled: true,
    tabs: [{name: "Main", items: [{type: "text", text: "hello"}]}]}));
  const env = {...process.env, SEER_GAMES_DIR: join(dir, "games")};
  delete env.SEER_TEST_IMGUI_FAIL;
  delete env.SEER_TEST_DX12_QUEUE;
  if (typeof fail === "object") Object.assign(env, fail);
  else if (fail) env.SEER_TEST_IMGUI_FAIL = fail;
  // Not windowsHide: the 15 seconds only count while the game window is showing.
  const child = spawn(join(dir, basename(exe)), args, {cwd: dir, env});
  let out = "";
  child.stdout.on("data", data => out += data);
  const hung = setTimeout(() => child.kill(), 90000);
  const [code] = await once(child, "exit");
  clearTimeout(hung);
  let log = "";
  try { log = readFileSync(join(dir, "seer.log"), "utf8"); } catch {}
  try {
    if (/no Vulkan/.test(out)) { console.log("skip " + name + " (no Vulkan here)"); return true; }
    assert.equal(code, 0, "the game did not end cleanly");
    check(log, out);
    console.log("ok   " + name);
    try { rmSync(dir, {recursive: true, force: true}); } catch {}
    return true;
  } catch (e) {
    console.log(`FAIL ${name}: ${e.message}\n  ${dir}\n${out}${log.split("\n").slice(-25).join("\n")}`);
    return false;
  }
}

// The window took over, and it really exists, owned by the game.
function takes_over(log, out) {
  assert.match(log, window_);
  assert.match(out, /menu window 1/, "no menu window over the game");
}

const cases = [
  // Long enough for the 15 second rule too: on a busy build machine the first frame can take that long.
  ...["dx9", "dx11", "dx12", "gl"].map(api => [`ImGui fails to start (${api})`, host, [api, "24"], "1", takes_over]),
  ["ImGui crashes (dx11)", host, ["dx11", "24"], "crash", (log, out) => {
    assert.match(log, /The overlay crashed/);
    takes_over(log, out);
  }],
  // Windows runs DirectX 10 on DirectX 11, so Seer either draws inside it or opens the window.
  // Seer can need its 8 second probe first, and a busy build machine takes longer still.
  ["a DirectX 10 game gets a menu", host, ["dx10", "24"], "", (log, out) => {
    if (window_.test(log)) takes_over(log, out);
    else assert.match(out, /drew 1/, "Seer says it draws, but nothing shows");
  }],
  ["no frame arrives (gdi)", host, ["gdi", "26"], "", (log, out) => {
    takes_over(log, out);
    assert.doesNotMatch(log, /Drawing on/, "Seer took its own window's device for the game's");
  }],
  ["a late game gets the menu back inside it", host, ["late", "44"], "", log => {
    const took = log.search(window_);
    assert.ok(took >= 0, "the window never took over");
    assert.match(log.slice(took), ingame);
    assert.match(log.slice(took), /Drawing on DirectX 11/);
  }],
  // Godot presents through a composition swap chain, which names no window.
  ["a DirectX 12 composition swap chain", host, ["dx12comp", "24", "recreate"], "", (log, out) => {
    assert.match(log, /DirectX 12 command queue (came from the swap chain|was seen)/);
    assert.match(log, /Drawing on DirectX 12/);
    assert.doesNotMatch(log, window_);
  }],
  ["a DirectX 12 swap chain that will not name its queue", host, ["dx12", "24"], {SEER_TEST_DX12_QUEUE: "seen"}, log => {
    assert.match(log, /DirectX 12 command queue is the game's direct queue/);
    assert.match(log, /Drawing on DirectX 12/);
    assert.doesNotMatch(log, window_);
  }],
  ["a game that draws keeps the menu inside it", host, ["dx11", "24"], "", (log, out) => {
    assert.match(log, /Drawing on DirectX 11/);
    assert.doesNotMatch(log, window_);
    assert.match(out, /menu window 0/);
  }],
];
if (vulkanHost) cases.push(["Vulkan drawing fails", vulkanHost, ["24"], "1", log => assert.match(log, window_)]);

const passed = await Promise.all(cases.map(c => run(...c)));
assert.ok(passed.every(Boolean), "fallback cases failed");
