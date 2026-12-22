// A thread that draws the menu must never wait for the features: the main thread waits for
// it every frame, and whoever holds the features may be waiting for the main thread.
import assert from "node:assert/strict";
import {spawn} from "node:child_process";
import {copyFileSync, mkdtempSync, readFileSync, writeFileSync} from "node:fs";
import {basename, join} from "node:path";
import {once} from "node:events";

const [host, assembly, dll] = process.argv.slice(2);
const dir = mkdtempSync(join(process.cwd(), "seer-render-"));
for (const path of [host, assembly]) copyFileSync(path, join(dir, basename(path)));
copyFileSync(dll, join(dir, "version.dll"));
const player = {engine:"unity", ns:"Game", class:"Player", instance:"first"};
// Property freezes write through the setter, which only the main thread may run.
writeFileSync(join(dir, "mod_features.json"), JSON.stringify({version:1, features:[
  {name:"Polled", kind:"freeze", value:64, enabled:true, target:{...player, field:"gold"}},
  ...[1, 2, 3].map(n => ({name:"Speed " + n, kind:"freeze", value:9, enabled:true, target:{...player, property:"Speed"}}))]}));
writeFileSync(join(dir, "render.flag"), "");

const child = spawn(join(dir, basename(host)), ["10", "300", "--test-pipe"], {cwd: dir, windowsHide: true});
child.stdout.on("data", () => {});  // the dashboard link is not used
const hung = setTimeout(() => child.kill(), 40000);
const [code] = await once(child, "exit");
clearTimeout(hung);
const status = readFileSync(join(dir, "status.txt"), "utf8");
assert.equal(code, 0, status);
const number = name => Number(status.match(new RegExp(name + " (\\d+)"))[1]);
console.log(status.slice(status.indexOf("stall")));
assert.ok(number("frame") < 500, "A frame waited for the drawing thread: " + status);
assert.ok(number("copies") > 5, "The drawn menu did not follow the changes: " + status);
assert.equal(number("shown"), number("sent"), "The drawn menu kept an old value: " + status);
