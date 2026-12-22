// Gzips dist/index.html into dist/dashboard.html.gz for the DLL's resources, and writes its CSP next to it.
import { readFileSync, writeFileSync } from "node:fs";
import { gzipSync, constants } from "node:zlib";
import { csp } from "./csp.mjs";

const html = readFileSync(new URL("../dist/index.html", import.meta.url));
const gz = gzipSync(html, { level: constants.Z_BEST_COMPRESSION });
writeFileSync(new URL("../dist/dashboard.html.gz", import.meta.url), gz);
writeFileSync(new URL("../dist/dashboard.csp", import.meta.url), csp(html.toString("utf8")));
console.log(`dashboard.html.gz: ${(html.length / 1024).toFixed(0)} KB -> ${(gz.length / 1024).toFixed(0)} KB`);
