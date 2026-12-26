// node tests/godot/run.mjs <game exe with its .pck next to it> <linked version.dll> [engine arguments]
// The project in tests/godot/project, exported for the Godot version under test. See README.md.
import assert from "node:assert/strict";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { setTimeout as sleep } from "node:timers/promises";
import { play } from "../live.mjs";

const [exe, dll, ...args] = process.argv.slice(2);
const s = await play(exe, dll, args, { as: "winmm.dll" });
const godot = (op, a) => s.ask(op, { engine: "godot", ...a });
const rows = (page, name) => page.sections.find((x) => x.name === name)?.members ?? [];
const row = (page, name) => page.sections.flatMap((x) => x.members).find((m) => m.name === name);
// Older versions print whole numbers without the .0
const nums = (s) => String(s).split(",").map(Number);
const done = (what) => console.log("ok", what);
try {
  await s.until("Godot being ready", async () => (await s.ask("engines")).find((e) => e.id === "godot")?.ready);
  assert.ok(!/SceneTree anchor/.test(s.log()), "Seer fell back to reading memory");
  done("found the interface: " + s.log().match(/Extension interface found, (.*)/)?.[1]);

  const [root] = (await godot("explorer.tree")).nodes;
  const top = (await godot("explorer.tree", { parent: root.id })).nodes;
  assert.deepEqual(top.map((n) => n.name), ["GameState", "Main"]);
  const main = top[1], state = top[0];
  const player = (await godot("explorer.tree", { parent: main.id })).nodes.find((n) => n.name === "Player");
  assert.equal(player.kind, "Node2D");
  done("scene tree");

  let page = await godot("explorer.inspect", { id: player.id });
  assert.deepEqual([row(page, "speed").value, row(page, "speed").type], [220, "double"]);
  assert.equal(row(page, "lives").type, "int64");
  assert.deepEqual(nums(row(page, "aim").value), [1, 2, 3]);
  assert.deepEqual(nums(row(page, "position").value), [100, 50]);
  assert.equal(row(page, "title").value, "Hero");
  assert.ok(rows(page, "Script methods").some((m) => m.name === "take_damage"));
  assert.ok(rows(page, "Engine methods").some((m) => m.name === "queue_free"));
  done("script and engine properties");

  const set = async (id, member, value) => (await godot("explorer.set", { id, member, value })).value;
  assert.equal(await set(player.id, "speed", "300.5"), 300.5);
  assert.equal(await set(player.id, "invincible", true), true);
  assert.equal(await set(player.id, "title", "Zoë 名"), "Zoë 名");
  assert.deepEqual(nums(await set(player.id, "aim", "4, 5.5, 6")), [4, 5.5, 6]);
  assert.deepEqual(nums(await set(player.id, "tint", "0, 0.5, 1, 1")), [0, 0.5, 1, 1]);
  assert.deepEqual(nums(await set(player.id, "position", "7, 8")), [7, 8]);
  assert.equal(await set(player.id, "clamped", 99), 10, "a script setter must run");
  await assert.rejects(set(player.id, "speed", "fast"), /not a number/);
  await assert.rejects(set(player.id, "aim", "1, 2"), /3 numbers/);
  await assert.rejects(set(player.id, "stats", "x"), /can not be edited/);
  assert.equal((await godot("explorer.inspect", { id: player.id })).sections.flatMap((x) => x.members).find((m) => m.name === "speed").value, 300.5);
  done("edits, script setters and bad input");

  const stats = row(await godot("explorer.inspect", { id: player.id }), "stats");
  page = await godot("explorer.inspect", { id: stats.link });
  assert.equal(await set(stats.link, "health", 42), 42);
  assert.equal(row(page, "health").ref.property, "stats:health");
  page = await godot("explorer.inspect", { id: state.id });
  const save = row(page, "save"), party = row(await godot("explorer.inspect", { id: save.link }), "party");
  const first = row(await godot("explorer.inspect", { id: party.link }), "[0]");
  assert.equal(await set(first.link, "hp", 999), 999);
  assert.equal(await set(save.link, "#7", "eight"), "eight");
  const odd = row(await godot("explorer.inspect", { id: save.link }), "a:b");
  assert.equal(odd.editable, false, "a key that is not a path can only be shown");
  assert.match(String(row(await godot("explorer.inspect", { id: state.id }), "save").value), /999/);
  await assert.rejects(set(save.link, "removed", 1), /no removed here/);
  await assert.rejects(set(player.id, "removed", 1), /no removed here/);
  assert.equal(row(await godot("explorer.inspect", { id: save.link }), "removed"), undefined, "a missing key must not be created");
  assert.equal(await set(state.id, "nothing", 5), 5, "a variable that is empty can still be set");
  done("values inside resources, dictionaries and lists");

  const call = async (member, ...a) => (await godot("explorer.invoke", { id: player.id, member, args: a })).result;
  assert.equal(await call("take_damage", "2"), 40);
  assert.deepEqual(nums(await call("move_to", "9, 10")), [9, 10]);
  await assert.rejects(call("take_damage"), /argument/);
  await assert.rejects(call("no_such_thing"), /no method/i);
  assert.ok(s.alive());
  done("calls with arguments");

  await godot("types.build");
  while ((await godot("types.status")).state === "building") await new Promise((r) => setTimeout(r, 50));
  const used = (await godot("explorer.shape", { live: true })).results;
  assert.ok(used.some((r) => r.type.module === "res://player.gd" && r.live === 1), "a script with a node in the scene");
  const search = (await godot("explorer.search", { query: "health" })).results;
  assert.ok(search.some((r) => r.title === "Player" || /health/i.test(r.title)));
  assert.ok((await godot("explorer.search", { query: "Label" })).results.some((r) => r.group === "object"));
  const reply = await godot("discover");
  const found = reply.categories.flatMap((c) => c.items);
  const item = (member) => found.find((i) => i.member === member);
  assert.deepEqual([item("stats:health").live, item("gold").value, item("speed").value], [true, 50, 300.5]);
  assert.ok(item("save:party:#0:hp"), "Discover looks inside dictionaries and lists");
  assert.deepEqual([item("set_god_mode").action, item("set_god_mode").argType], [true, "bool"]);
  assert.deepEqual(found.filter((i) => /^(get|is|has|can|on)_/.test(i.member)), [], "getters and signal callbacks are not buttons");
  assert.equal(reply.partial, false, "values are read live, so these are not matches by name only");
  assert.deepEqual([item("speed").usable, item("speed").reason, item("speed").target], [true, "", "Player"]);
  const burst = item("god_burst");
  assert.deepEqual([burst.usable, burst.params.map((p) => p.kind)], [true, ["bool", "number", "string"]]);
  assert.equal(reply.unusable.find((i) => i.member === "fly_to").reason, "Needs a value Seer cannot supply: Vector2.");
  const script = await godot("explorer.inspect", { id: "gs:res://player.gd" });
  const methods = script.sections.find((x) => x.name === "Methods").members;
  assert.ok(methods.length && methods.every((m) => m.editable === false), "a class page has no object to call");
  done("search and Discover");

  await set(player.id, "invincible", false);
  const add = (def) => s.ask("features.add", { feature: def });
  const health = async () => row(await godot("explorer.inspect", { id: stats.link }), "health").value;
  await add({ id: "hp", name: "Health", kind: "freeze", value_type: "int64", value: 77, target: item("stats:health").ref });
  await s.ask("features.toggle", { id: "hp", on: true });
  await s.until("the freeze", async () => (await health()) === 77);
  await sleep(2500);
  assert.ok((await health()) >= 76, "the freeze must hold against the game");
  await call("swap_scene");
  await s.ask("explorer.invoke", { engine: "godot", id: player.id, member: "take_damage", args: [50] });
  await s.until("the freeze after the node was renamed", async () => (await health()) === 77);
  await s.ask("features.toggle", { id: "hp", on: false });
  await add({ id: "pace", name: "Pace", kind: "set", value_type: "double", value: 12.5, target: { ...item("stats:health").ref, property: "speed", type: "double" } });
  await s.ask("features.trigger", { id: "pace" });
  await s.until("a set", async () => row(await godot("explorer.inspect", { id: player.id }), "speed").value === 12.5);
  await godot("explorer.set", { id: player.id, member: "big", value: "9007199254740995" });
  assert.match(s.raw(), /9007199254740995/, "whole numbers past 2^53 must stay exact");
  await add({ id: "god", name: "God", kind: "toggle", value_type: "bool", on_value: 1, off_value: 0, target: item("set_god_mode").ref });
  await s.ask("features.toggle", { id: "god" });
  await s.until("a toggle that calls a method", async () => row(await godot("explorer.inspect", { id: player.id }), "invincible").value === true);
  done("features: freeze, rename, set, toggle by method");

  await s.ask("dump.run", { parts: ["engine"] });
  await s.until("the dump", async () => { const d = await s.ask("dump.status"); return !d.busy && existsSync(join(s.dir, "dump/godot/classes.txt")); }, 40);
  const text = (f) => readFileSync(join(s.dir, "dump/godot", f), "utf8");
  assert.match(text("scripts.gd"), /func take_damage\((amount|arg1): int64\) -> int64/);
  assert.match(text("scene_tree.txt"), /GameState \(Node, res:\/\/game_state\.gd\)/);
  assert.ok(text("classes.txt").split("\nclass ").length > 500);
  assert.match(text("classes.txt"), /class CharacterBody2D : PhysicsBody2D/);
  const types = text("types.jsonl").trim().split("\n").map((line) => JSON.parse(line));
  const playerType = types.find((t) => t.module === "res://player.gd" && t.kind === "class");
  assert.equal(playerType.base, "Node2D");
  const field = (name) => playerType.fields.find((f) => f.name === name);
  assert.deepEqual([field("START_LIVES").const, field("START_LIVES").value], [true, "3"]);
  assert.equal(field("big").type, "int64");
  assert.ok(playerType.methods.some((m) => m.name === "take_damage" && m.returns === "int64" && m.params.length === 1));
  const mood = types.find((t) => t.kind === "enum" && t.name === `${playerType.name}.mood`);
  assert.deepEqual(mood.values, [{ name: "Calm", value: 0 }, { name: "Angry", value: 7 }]);
  done(`dump (${text("classes.txt").split("\nclass ").length} engine classes)`);

  await call("vanish");
  await sleep(500);
  await assert.rejects(godot("explorer.inspect", { id: player.id }), /gone/);
  await assert.rejects(set(player.id, "speed", 1), /gone/);
  assert.ok(s.alive(), "using a freed node must not crash the game");
  done("a freed node is reported, not touched");
  const bad = s.log().split("\n").filter((l) => /\[error\]/.test(l));
  assert.deepEqual(bad, []);
} finally {
  await s.stop();
}
