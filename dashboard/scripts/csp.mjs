// The page's Content Security Policy. Its inline scripts are allowed by hash, so injected ones do not run.
// Made from the built page, for the DLL (embed.mjs) and the mock server alike.
import { createHash } from "node:crypto";

export function csp(html) {
  // Browsers replace a NUL while reading the page, so the script would change and its hash not match.
  if (html.includes("\0")) throw new Error("the page contains a NUL character");
  // Browsers turn CRLF into LF before they hash a script.
  const hashes = [...html.matchAll(/<script\b[^>]*>([\s\S]*?)<\/script>/g)]
    .map((m) => `'sha256-${createHash("sha256").update(m[1].replace(/\r\n?/g, "\n")).digest("base64")}'`);
  return "frame-ancestors 'none'; base-uri 'none'; object-src 'none'; form-action 'none'; " +
    "default-src 'self' data: ws://127.0.0.1:* ws://localhost:*; " +
    `script-src ${hashes.join(" ")}; style-src 'unsafe-inline'; img-src 'self' data:`;
}
