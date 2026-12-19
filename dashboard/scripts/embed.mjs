// Gzips dist/index.html into dist/dashboard.html.gz for the DLL's resources.
import { readFileSync, writeFileSync } from "node:fs";
import { gzipSync, constants } from "node:zlib";

const html = readFileSync(new URL("../dist/index.html", import.meta.url));
const gz = gzipSync(html, { level: constants.Z_BEST_COMPRESSION });
writeFileSync(new URL("../dist/dashboard.html.gz", import.meta.url), gz);
console.log(`dashboard.html.gz: ${(html.length / 1024).toFixed(0)} KB -> ${(gz.length / 1024).toFixed(0)} KB`);
