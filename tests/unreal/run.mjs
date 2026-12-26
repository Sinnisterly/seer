// Checks the Unreal engine against a fake game with the memory layout of each engine version.
// node tests/unreal/run.mjs path/to/FakeUE-Win64-Shipping.exe path/to/linked/version.dll [case...]
import assert from "node:assert/strict";
import { copyFileSync, cpSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, join } from "node:path";
import { play } from "../live.mjs";

const [exe, dll, ...only] = process.argv.slice(2);
const cases = only.length ? only : ["4.18", "4.20", "4.24", "4.27", "5.2", "5.3", "5.6", "5.7", "5.8", "outline", "case", "studio", "blind", "never"];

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
      await g.ask("types.build", { engine });
      await g.until("The list", async () => (await g.ask("types.status", { engine })).state === "ready", 30);
      const shape = async (args) => (await g.ask("explorer.shape", { engine, ...args }));
      const used = (await shape({ base: "Actor", live: true })).results;
      assert.deepEqual(used.map((r) => [r.title, r.live]).filter(([t]) => t === "ACrate" || t === "ABP_Hero_C"), [["ACrate", 70000], ["ABP_Hero_C", 1]]);
      assert.ok(used.length < (await shape({ base: "Actor" })).total, "classes with no object are left out");
      // Unreal keeps the return value among the parameters. It is not one of what a function takes.
      const takes = async (params) => (await shape({ returns: "float", params, game_only: false })).results.map((r) => r.title);
      assert.ok((await takes(["float", "bool", "string"])).includes("APawn"));
      assert.deepEqual(await takes(["float", "bool", "string", "float"]), []);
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
    await test("a class opens as a type, and its members open on a live object", async () => {
      const type = { full: "Pawn" }, cls = await g.ask("explorer.locate", { engine, type });
      const at = await g.ask("explorer.locate", { engine, type, member: "Health" });
      assert.deepEqual([cls.name, at.live, at.name], ["Pawn", true, "Hero_0"]);
      const types = await g.ask("explorer.inspect", { engine, id: cls.id });
      const names = (section) => types.sections.find((s) => s.name === section).members.map((m) => m.name);
      assert.deepEqual([types.type, types.title], ["class", "Pawn"]);
      assert.ok(names("Live objects").includes("Hero_0") && names("Properties").includes("Health"));
    });
    await test("a class also stands for the ones built on it", async () => {
      const ref = { engine, class: "Pawn" };
      assert.equal((await g.ask("ref.read", { ref: { ...ref, property: "Health" } })).value, 75.5);
      const { rows } = await g.ask("list.rows", { source: { kind: "objects", engine, ref } });
      assert.ok(rows.some((r) => r.name === "Hero_0"), JSON.stringify(rows));
    });
    await test("edits", async () => {
      const set = async (member, v) => (await g.ask("explorer.set", { engine, id: hero.id, member, value: v })).value;
      assert.equal(await set("Health", 60), 60);
      assert.equal(await set("bHidden", true), true);
      page = await g.ask("explorer.inspect", { engine, id: hero.id });
      assert.equal(row("bCanBeDamaged").value, true, "the neighbor bit stays");
      await assert.rejects(set("Weapon", 1), /can not be edited/);
    });
    await test("find a value in the game's objects", async () => {
      const done = async (op, args) => {
        await g.ask(op, { engine, ...args });
        await g.until("The search", async () => !(await g.ask("fields.status", { engine })).running, 20);
      };
      const rows = async () => (await g.ask("fields.results", { engine })).rows;
      const before = await value("Pawn", "Health");
      await g.ask("ref.write", { ref: { engine, class: "Pawn", property: "Health" }, value: 4321 });
      await done("fields.first", { kind: "decimal", value: 4321 });
      const found = (await rows()).find((r) => r.field === "Health");
      assert.deepEqual([found.class, found.object, found.value], ["Pawn", "Hero_0", 4321]);
      const added = await g.ask("features.add", { feature: { kind: "freeze", name: "Hold health", value_type: found.type, value: 88, target: found.ref } });
      await g.ask("features.toggle", { id: added.id, on: true });
      await g.until("The freeze", async () => (await value("Pawn", "Health")) === 88, 10);
      await g.ask("fields.set", { engine, row: found.row, value: 5 });
      await g.until("The freeze again", async () => (await value("Pawn", "Health")) === 88, 10);
      await g.ask("features.remove", { id: added.id });
      await done("fields.next", { mode: "decreased" });
      assert.deepEqual((await rows()).map((r) => [r.field, r.value]), [["Health", 88]]);
      await done("fields.first", { kind: "any", value: 88, type: (await g.ask("explorer.classes", { engine, filter: "Pawn" })).classes[0].id });
      assert.ok((await rows()).every((r) => r.class === "Pawn"));
      await g.ask("fields.reset", { engine });
      await g.ask("ref.write", { ref: { engine, class: "Pawn", property: "Health" }, value: before });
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
    await test("watching calls swaps the function's own pointer and puts it back", async () => {
      const watch = { engine, mode: "watch", functions: [{ id: hero.id, member: "SetHealth" }] };
      if (version === "blind") return assert.rejects(g.ask("trace.start", watch), /could not find where/);
      const started = await g.ask("trace.start", watch);
      const rows = (await g.ask("trace.status")).rows;
      assert.deepEqual(rows.map((r) => [r.member, r.count]), [["SetHealth", 0]], JSON.stringify(started));
      await g.ask("trace.stop");
      assert.equal((await g.ask("trace.status")).running, false);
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
    await test("used by", async () => {
      const id = async (name) => (await g.ask("explorer.classes", { engine, filter: name })).classes.find((c) => c.name === name && c.ns !== "/Script/Engine" || name !== "Relay" && c.name === name).id;
      const usedBy = async (cls, member, dir) => {
        const at = await id(cls);
        for (;;) {
          const r = await g.ask("explorer.usedby", { engine, id: at, member, dir });
          if (r.ready) return r;
        }
      };
      const uses = async (...a) => (await usedBy(...a)).rows.map((r) => `${r.how} ${r.title}`).sort();
      const health = await usedBy("Pawn", "Health");
      assert.deepEqual(health.rows.map((r) => `${r.how} ${r.title}`).sort(), ["uses BP_Hero_C.UseRead", "writes BP_Hero_C.UseWrite"]);
      assert.match(health.note, /C\+\+ code that uses this cannot be seen\. Blueprint functions that could not be read: 1\./);
      assert.deepEqual(await uses("Pawn", "bGodMode"), ["writes BP_Hero_C.UseBool"]);
      assert.deepEqual(await uses("Pawn", "SetHealth"), ["calls BP_Hero_C.UseCall"]);
      assert.deepEqual(await uses("BP_Hero_C", "UseWrite", "from"), ["writes Pawn.Health"]);
      assert.deepEqual(await uses("BP_Hero_C", "UseCall", "from"), ["calls Pawn.SetHealth"]);
      // A type from the saved list, or an open object that only knows its class name.
      for (const type of [{ path: "/Script/ShooterGame.Relay", name: "URelay" }, { full: "Relay" }])
        assert.ok((await g.ask("explorer.usedby", { engine, type, member: "RelayOne" })).code !== undefined);
      // Without the function flags native code is not looked for.
      if (version === "blind") return;
      const one = await uses("Relay", "RelayOne");
      assert.equal(one.length, 2, one.join());
      assert.match(one[0], /^calls FakeUE-Win64-Shipping\.exe\+0x/);
      assert.equal(one[1], "calls Relay.RelayTwo");
      assert.deepEqual(await uses("Relay", "RelayTwo", "from"), ["calls Relay.RelayOne"]);
    });
    await test("dump", async () => {
      const r = await g.ask("dump.run", { parts: ["engine"] });
      await g.until("The dump", async () => !(await g.ask("dump.status")).busy, 25);
      const at = (f) => readFileSync(join(dir, "dump", "unreal", f), "utf8");
      const sdk = at("sdk/Pkg_Engine.hpp");
      for (const line of ["TArray<std::int32_t>", "TMap<std::int32_t, std::int32_t, ", "TSet<std::int32_t, ", "TArray<AWeapon*>", "FPlayerStats"]) assert.ok(sdk.includes(line), `${line}\n${sdk.slice(0, 1500)}`);
      assert.match(at("enums.txt"), /EWeapon::Rifle = 1\r?\n\s+EWeapon::Rocket = 10/);
      assert.match(at("sdk/Types.hpp"), /enum class EWeapon : std::uint8_t \{\r?\n\s+Fist = 0,\r?\n\s+Rifle = 1,\r?\n\s+Rocket = 10,/);
      assert.ok(at("sdk/Pkg_Hud.hpp").includes("UHudWidget_C"), "widget Blueprint classes are dumped");
      if (process.env.SEER_KEEP_DUMP) cpSync(join(dir, "dump"), process.env.SEER_KEEP_DUMP, { recursive: true });
    });
    await test("type list", async () => {
      const at = (f) => readFileSync(join(dir, "dump", "unreal", f), "utf8");
      const types = new Map(at("types.jsonl").trim().split("\n").map((l) => JSON.parse(l)).map((t) => [t.name, t]));
      const facts = JSON.parse(at("facts.json"));
      const blind = version === "blind";
      const pawn = types.get("APawn");
      assert.deepEqual([pawn.kind, pawn.base, pawn.module, pawn.path, pawn.extra.name, pawn.align],
        ["class", "AActor", "Engine", "/Script/Engine.Pawn", "Pawn", 8]);
      const field = (name) => pawn.fields.find((f) => f.name === name);
      assert.deepEqual([field("Health").type, field("Health").size, field("Health").extra.property], ["float", 4, "FloatProperty"]);
      assert.deepEqual([field("Stats").type, field("Stats").extra.struct], ["FPlayerStats", "FPlayerStats"]);
      assert.equal(field("Weapons").type, "TArray<AWeapon*>");
      assert.deepEqual(field("Weapons").extra.inner, { property: "ObjectProperty", class: "AWeapon", size: 8 });
      assert.deepEqual([field("AmmoById").type, field("AmmoById").extra.key.property, field("AmmoById").extra.value.size],
        ["TMap<int32, int32>", "IntProperty", 4]);
      assert.equal(field("Unlocked").type, "TSet<int32>");
      assert.deepEqual([field("bGodMode").type, field("bGodMode").mask], ["bool", undefined]);
      assert.deepEqual(types.get("AActor").fields.slice(0, 2).map((f) => f.mask), [4, 8]);
      assert.equal(field("Health").extra.flags, 0x41000201);
      const weapon = types.get("AWeapon").fields;
      assert.deepEqual(weapon.map((f) => f.type), ["int32", "EWeapon", "uint8", "TEnumAsByte<EWeapon>"]);
      const e = types.get("EWeapon");
      assert.deepEqual([e.kind, e.underlying, e.values], ["enum", "uint8",
        [{ name: "Fist", value: 0 }, { name: "Rifle", value: 1 }, { name: "Rocket", value: 10 }]]);
      assert.deepEqual([types.get("ABP_Hero_C").base, types.get("ABP_Hero_C").module], ["AHeroCharacter", "BP_Hero"]);

      const method = (name) => pawn.methods.find((m) => m.name === name);
      const set = method("SetHealth");
      assert.deepEqual(set.flags, ["Native", "BlueprintCallable", "Public"]);
      assert.deepEqual([set.returns, set.extra.flags, set.extra.params_size], ["float", 0x04020400, 0x1c]);
      assert.deepEqual(set.params.map((p) => [p.name, p.type, p.offset, p.size, !!p.return]),
        [["NewHealth", "float", 0, 4, false], ["bAnnounce", "bool", 4, 1, false], ["Label", "FString", 8, 16, false], ["ReturnValue", "float", 0x18, 4, true]]);
      assert.deepEqual([method("OnDamaged").flags, method("OnDamaged").rva], [["Event", "BlueprintEvent", "Public"], undefined]);
      assert.equal(method("OnHealed").params[0].out, true);

      for (const key of ["GObjects", "GNames", "image_base", "pointer_size"]) assert.ok(facts[key] > 0, key);
      assert.equal(facts.module, basename(exe));
      assert.ok(facts.ProcessEvent.index > 0 && facts.ProcessEvent.rva > 0);
      const l = facts.layout, flags = l["UFunction.FunctionFlags"];
      assert.deepEqual([l["UFunction.NumParms"], l["UFunction.ParmsSize"], l["UFunction.ReturnValueOffset"]], [flags + 4, flags + 6, flags + 8]);
      assert.equal(l["UClass.ClassDefaultObject"], 0x180);
      assert.equal(l["UStruct.MinAlignment"], l["UStruct.PropertiesSize"] + 4);
      assert.equal(l["UEnum.ValueSize"], version === "4.18" ? 1 : 8);
      const event = types.get("ABP_Hero_C").methods.find((m) => m.name === "BndEvt_1");
      assert.deepEqual([event.flags, event.rva], [["BlueprintEvent"], undefined]);
      const world = Number(readFileSync(join(dir, "world.txt"), "utf8"));
      const missing = facts.missing.join(" ");
      if (blind) {
        // Two slots the code reads alike, and script functions that do not share their Func.
        assert.equal(facts.GWorld, undefined);
        assert.match(missing, /GWorld was not found: several pointers/);
        assert.match(missing, /Native function addresses were not found/);
        assert.deepEqual([set.rva, pawn.native, l["UFunction.Func"]], [undefined, undefined, undefined]);
      } else {
        assert.equal(facts.GWorld, world);
        assert.ok(set.rva > 0 && set.rva === method("Shift").rva, "the fake's natives share one thunk");
        assert.equal(pawn.native, basename(exe));
        assert.equal(l["UFunction.Func"], flags + 0x28);
        assert.equal(l["UClass.ClassCastFlags"], 0x100);
        assert.doesNotMatch(missing, /GWorld|Function flags|Native function|parameter|cast|alignment|default object/i);
      }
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
