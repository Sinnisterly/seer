// Checks the Unreal engine against a fake game with the memory layout of each engine version.
// node tests/unreal/run.mjs path/to/FakeUE-Win64-Shipping.exe path/to/linked/version.dll [case...]
import assert from "node:assert/strict";
import { copyFileSync, cpSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, join } from "node:path";
import { play } from "../live.mjs";

const [exe, dll, ...only] = process.argv.slice(2);
const cases = only.length ? only : ["4.18", "4.20", "4.24", "4.27", "5.2", "5.3", "5.6", "5.7", "5.8", "outline", "case", "studio", "never"];

async function check(version) {
  const dir = mkdtempSync(join(tmpdir(), "seer-ue-"));
  copyFileSync(exe, join(dir, basename(exe)));
  if (version === "5.3") writeFileSync(join(dir, "mod_offsets.json"), JSON.stringify({ unreal: { bindings: { "Player.Health": { class: "Pawn", property: "Helth" } } } }));
  const g = await play(join(dir, basename(exe)), dll, [version]);
  const done = [];
  const test = async (name, f) => {
    try { await f(); done.push(name); } catch (e) { throw new Error(`${version}, ${name}: ${e.message}\n${g.log().split("\n").filter((l) => /unreal|warn|error/i.test(l)).slice(-12).join("\n")}`); }
  };
  const engine = "unreal";
  const read = (cls, property, more = {}) => g.ask("ref.read", { ref: { engine, class: cls, property, ...more } });
  const value = async (...a) => { const r = await read(...a); return r && typeof r === "object" && "value" in r ? r.value : r; };
  try {
    if (version === "never") {
      // A table that stays missing is still reported, with the file that helps to repair it.
      await g.until("The report", () => /GObjects is broken/.test(g.log()) && /Wrote mod_offsets/.test(g.log()), 45);
      return `${version}: a missing object table is reported`;
    }
    await g.until("Measuring the layout", () => /Measured the/.test(g.log()), 25);
    let hero, page;
    const row = (name, p = page) => p.sections.flatMap((s) => s.members).find((m) => m.name === name);
    const find = async (name) => (await g.ask("explorer.search", { engine, query: name })).objects?.find((o) => o.name === name);
    if (version === "5.3") await test("a renamed binding waits for approval", async () => {
      const target = async () => (await g.ask("targets.list")).targets.find((t) => t.name === "Player.Health");
      await g.until("The binding", async () => (await target())?.status === "pending", 25);
      await g.ask("targets.approve", { name: "Player.Health", index: 0, rva: "" });
      await g.ask("targets.rescan", { name: "" });
      assert.equal((await target()).status, "ok");
    });
    await test("classes", async () => {
      const list = await g.ask("explorer.classes", { engine, filter: "Pawn" });
      assert.deepEqual(list.classes.map((c) => c.name), ["Pawn"]);
      const info = await g.ask("explorer.class", { engine, id: list.classes[0].id });
      assert.deepEqual(info.base, ["Actor", "Object"]);
      assert.deepEqual(info.fields.slice(0, 5).map((f) => `${f.name} ${f.type}`),
        ["Health FloatProperty", "Gold Int64Property", "Stats StructProperty", "Location StructProperty", "Scores ArrayProperty"]);
      const f = info.methods.find((m) => m.name === "SetHealth");
      assert.deepEqual([f.returns, f.params], ["float", ["float NewHealth", "bool bAnnounce", "string Label"]]);
    });
    await test("tree with numbered names", async () => {
      const roots = (await g.ask("explorer.tree", { engine })).nodes;
      const pkg = roots.find((n) => n.name === "/Script/ShooterGame");
      const level = (await g.ask("explorer.tree", { engine, parent: pkg.id })).nodes.find((n) => n.name === "PersistentLevel");
      const kids = (await g.ask("explorer.tree", { engine, parent: level.id, filter: "Rifle" })).nodes;
      assert.equal(kids[0].name, "Rifle_3");
      hero = (await g.ask("explorer.tree", { engine, parent: level.id, filter: "Hero" })).nodes[0];
      assert.equal(hero.name, "Hero_0");
    });
    await test("properties", async () => {
      page = await g.ask("explorer.inspect", { engine, id: hero.id });
      assert.equal(row("Health").value, 75.5);
      assert.equal(row("bHidden").value, false);
      assert.equal(row("bCanBeDamaged").value, true);
      assert.equal(row("Title").value, "Captain");
      assert.equal(row("NetDriverName").value, "GameNetDriver_6");
      assert.match(g.raw(), /9007199254740993/);
    });
    await test("edits", async () => {
      const set = async (member, v) => (await g.ask("explorer.set", { engine, id: hero.id, member, value: v })).value;
      assert.equal(await set("Health", 60), 60);
      assert.equal(await set("bHidden", true), true);
      page = await g.ask("explorer.inspect", { engine, id: hero.id });
      assert.equal(row("bCanBeDamaged").value, true, "the neighbor bit stays");
      await assert.rejects(set("Weapon", 1), /can not be edited/);
    });
    await test("enum values carry their names and take numbers", async () => {
      const level = (await g.ask("explorer.tree", { engine, parent: (await g.ask("explorer.tree", { engine })).nodes.find((n) => n.name === "/Script/ShooterGame").id }))
        .nodes.find((n) => n.name === "PersistentLevel");
      const rifle = (await g.ask("explorer.tree", { engine, parent: level.id, filter: "Rifle" })).nodes[0];
      page = await g.ask("explorer.inspect", { engine, id: rifle.id });
      const names = [{ name: "Fist", value: 0 }, { name: "Rifle", value: 1 }, { name: "Rocket", value: 10 }];
      assert.deepEqual(row("Kind").choices, names);
      assert.deepEqual(row("Mode").choices, names);
      assert.equal(row("Slot").choices, undefined);
      assert.equal(row("Kind").editable, true);
      const ref = { engine, class: "Weapon", property: "Kind", object: "Rifle_3" };
      assert.equal((await g.ask("ref.write", { ref, value: 10 })).value, 10);
      await assert.rejects(g.ask("ref.write", { ref, value: 300 }), /did not take/);
    });
    await test("paths into structs, arrays, maps and sets", async () => {
      assert.equal(await value("Pawn", "Stats.Level"), 7);
      assert.equal(await value("Pawn", "Location.Y"), 200.5);
      assert.equal(await value("Pawn", "Scores[1]"), 22);
      assert.equal(await value("Pawn", "Weapons[0].Ammo"), 30);
      assert.equal(await value("Pawn", "AmmoById[key:7]"), 120);
      assert.equal(await value("Pawn", "Unlocked[key:6]"), true);
      assert.equal(await value("Pawn", "Unlocked[key:9]"), false);
      assert.equal(await value("GameViewportClient", "GameInstance.LocalPlayers[0].PlayerController.Pawn.Health"), 60);
    });
    await test("saved object names with and without the number", async () => {
      assert.equal(await value("Weapon", "Ammo", { object: "Rifle_3" }), 30);
      assert.equal(await value("Weapon", "Ammo", { object: "Rifle" }), 30);
      assert.equal(await value("Weapon", "Ammo", { object: "Pistol" }), 12);
    });
    await test("templates are never the live object", async () => {
      assert.equal(await value("MoveComp", "MaxSpeed"), 600);
    });
    await test("instance functions never run on a class default object", async () => {
      await assert.rejects(g.ask("ref.call", { ref: { engine, class: "Turret", function: "Fire" }, args: [] }), /no live Turret/);
    });
    await test("calls", async () => {
      const call = async (member, args) => (await g.ask("explorer.invoke", { engine, id: hero.id, member, args })).result;
      assert.equal(await call("SetHealth", [42.5, true, "heal"]), 60);
      assert.equal(await value("Pawn", "Health"), 42.5);
      assert.equal(await call("SetHealth", [1, false, "heal"]), 42.5);
      assert.deepEqual(await call("Shift", ["1, 2.5, -3"]), { X: 2, Y: 5, Z: -6 });
      await assert.rejects(call("SetHealth", ["much"]), /NewHealth needs a number/);
      await assert.rejects(call("SetHealth", [1, true, "a", 4]), /takes 3 values/);
      const r = await g.ask("ref.call", { ref: { engine, class: "MathLibrary", function: "Double" }, args: [21] });
      assert.equal(r.result, 42);
    });
    await test("Discover", async () => {
      const found = await g.ask("discover", { engine });
      const local = found.categories.find((c) => c.id === "localPlayer");
      assert.ok(local?.items.some((i) => i.member.endsWith("PlayerController.Pawn.Health")), JSON.stringify(local));
      for (const end of ["Pawn.MP", "Pawn.Stats.Stamina", "GameInstance.Money"])
        assert.ok(local.items.some((i) => i.member.endsWith(end)), `${end} in ${local.items.map((i) => i.member)}`);
      const rows = found.categories.filter((c) => c !== local).flatMap((c) => c.items);
      const names = rows.map((i) => `${i.owner}.${i.member}`);
      const item = (name) => rows.find((i) => `${i.owner}.${i.member}` === name);
      for (const name of ["HeroCharacter.HP", "HeroCharacter.MaxHP", "BP_Hero_C.Coins", "HeroCharacter.SetGodMode", "HeroCheatManager.ForceGetItem", "Pawn.Health"])
        assert.ok(item(name), `${name} in ${names}`);
      for (const bad of [/LifeSpan/, /HeroHealthBar/, /HeroAnimator/, /ExecuteUbergraph/, /Receive/])
        assert.doesNotMatch(names.join(" "), bad);
      assert.equal(new Set(names).size, names.length, `each member once: ${names}`);
      assert.equal(found.categories.find((c) => c.id === "health").items[0].member, "Health", "the engine's own health comes first");
      const hp = item("HeroCharacter.HP");
      assert.deepEqual([hp.live, hp.value, hp.ref.class], [true, 40, "BP_Hero_C"]);
      assert.equal(item("HeroCharacter.SetGodMode").argType, "bool");
      assert.deepEqual(item("HeroCharacter.GiveGodItem").params, [{ name: "Count", type: "int32", kind: "number" }]);
      assert.deepEqual(item("HeroCheatManager.GiveGodWeapon").params, [{ name: "Kind", type: "EWeapon", kind: "enum",
        choices: [{ name: "Fist", value: 0 }, { name: "Rifle", value: 1 }, { name: "Rocket", value: 10 }] }]);
      assert.deepEqual([hp.usable, hp.reason, hp.target], [true, "", "Champion"]);
      await g.ask("ref.write", { ref: { engine, ...hp.ref }, value: 77 });
      assert.equal(await value("BP_Hero_C", "HP"), 77);
      await g.ask("ref.call", { ref: { engine, ...item("HeroCheatManager.ForceGetItem").ref }, args: [] });
      const classes = await g.ask("explorer.classes", { engine, filter: "BP_Hero" });
      assert.deepEqual(classes.classes.map((c) => c.name), ["BP_Hero_C"]);
    });
    await test("dump", async () => {
      const r = await g.ask("dump.run", { parts: ["engine"] });
      await g.until("The dump", async () => !(await g.ask("dump.status")).busy, 25);
      const at = (f) => readFileSync(join(dir, "dump", "unreal", f), "utf8");
      const sdk = at("sdk/Pkg_Engine.hpp");
      for (const line of ["TArray<std::int32_t>", "TMap<std::int32_t, std::int32_t>", "TSet<std::int32_t>", "TArray<ObjectRef<AWeapon>>", "FPlayerStats"]) assert.ok(sdk.includes(line), `${line}\n${sdk.slice(0, 1500)}`);
      assert.match(at("enums.txt"), /EWeapon::Rifle = 1\r?\n\s+EWeapon::Rocket = 10/);
      assert.match(at("unresolved.txt"), /No unresolved/);
      assert.match(at("sdk/Types.hpp"), /enum class EEWeapon : std::uint8_t \{\r?\n\s+Fist = 0,\r?\n\s+Rifle = 1,\r?\n\s+Rocket = 10,/);
      assert.ok(at("sdk/Pkg_Hud.hpp").includes("UHudWidget_C"), "widget Blueprint classes are dumped");
      if (process.env.SEER_KEEP_DUMP) cpSync(join(dir, "dump"), process.env.SEER_KEEP_DUMP, { recursive: true });
    });
    await test("a table that is only late is not an error", async () => {
      // A pending binding also writes a dump, so 5.3 only checks for errors.
      assert.doesNotMatch(g.log(), version === "5.3" ? /is broken/ : /is broken|Wrote mod_offsets/);
    });
    assert.ok(g.alive(), "the game is still running");
    return `${version}: ${done.length} checks passed. ${g.log().match(/Measured the.*/)[0].trim()}`;
  } finally {
    await g.stop();
    rmSync(dir, { recursive: true, force: true, maxRetries: 10, retryDelay: 100 });
  }
}

let failed = 0;
// Four games at a time. Seer finds the tables on its second look, 10 seconds after the start.
const queue = [...cases];
await Promise.all([0, 1, 2, 3].map(async () => {
  for (let v; (v = queue.shift()); ) {
    try { console.log(await check(v)); } catch (e) { failed++; console.error(`FAILED ${e.message}`); }
  }
}));
process.exit(failed ? 1 : 0);
