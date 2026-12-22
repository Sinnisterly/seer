// Mock game server: same HTTP + WebSocket protocol as the DLL, backed by the mock
// game. Lets you work on the dashboard, or try it, without Windows or a game.
//   npm run build && npm run mock    then open the printed link
import { randomBytes } from "node:crypto";
import { readFileSync } from "node:fs";
import { createServer } from "node:http";
import { WebSocketServer, type WebSocket } from "ws";
import { MockBackend } from "../src/mock/backend.ts";
import { decodeWire, encodeWire } from "../src/lib/num.ts";
import { csp } from "../scripts/csp.mjs";
import type { Request } from "../src/protocol.ts";

const port = Number(process.env.PORT ?? 7777);
const token = process.env.LOATHE_TOKEN ?? randomBytes(16).toString("hex");
const page = (() => {
  try {
    return readFileSync(new URL("../dist/index.html", import.meta.url));
  } catch {
    return null;
  }
})();

const clients = new Set<WebSocket>();
const backend = new MockBackend((event, data) => {
  const msg = JSON.stringify({ event, data });
  for (const c of clients) if (c.readyState === c.OPEN) c.send(msg);
});

const hostOk = (h = "") => /^(127\.0\.0\.1|localhost)(:\d+)?$/i.test(h);
const originOk = (o?: string) => !o || /^http:\/\/(127\.0\.0\.1|localhost)(:\d+)?$/i.test(o);
const keyOf = (url = "") => new URL(url, "http://x").searchParams.get("t");

// The DLL refuses requests nested more than 256 levels, so the mock does too.
const tooDeep = (value: unknown) => {
  let level = [value];
  for (let depth = 0; ; depth++) {
    const nested = level.filter((v): v is object => typeof v === "object" && v !== null);
    if (!nested.length) return false;
    if (depth === 256) return true;
    level = nested.flatMap((v) => Object.values(v));
  }
};

const server = createServer((req, res) => {
  const url = new URL(req.url ?? "/", "http://x");
  if (req.method !== "GET") return void res.writeHead(405).end("Only GET is supported.");
  if (!hostOk(req.headers.host)) return void res.writeHead(403).end("Wrong host.");
  const ok = url.searchParams.get("t") === token;
  if (url.pathname === "/health") return void res.writeHead(200, { "Content-Type": "application/json" }).end(JSON.stringify({ ok }));
  if (url.pathname === "/" || url.pathname === "/index.html") {
    if (!ok) return void res.writeHead(403, { "Content-Type": "text/plain" }).end("This link needs its key.");
    if (!page) return void res.writeHead(404).end("Run npm run build first.");
    return void res
      .writeHead(200, {
        "Content-Type": "text/html; charset=utf-8",
        "Content-Security-Policy": csp(page.toString("utf8")),
        "Cache-Control": "no-store",
      })
      .end(page);
  }
  if (url.pathname === "/export") {
    // A small stand-in file: the real one is the game's DLL with the menu packed on the end.
    if (!ok || !originOk(req.headers.origin)) return void res.writeHead(403).end("Not allowed.");
    const body = Buffer.from("MZ mock export of the menu\n" + JSON.stringify(backend.handle({ id: 0, op: "menu.get", args: {} }).result ?? {}));
    return void res.writeHead(200, { "Content-Type": "application/octet-stream", "Content-Disposition": 'attachment; filename="version.dll"', "Cache-Control": "no-store" }).end(body);
  }
  res.writeHead(404).end("Not found.");
});

const wss = new WebSocketServer({ noServer: true, maxPayload: 1 << 20 });
server.on("upgrade", (req, socket, head) => {
  if (!hostOk(req.headers.host) || keyOf(req.url) !== token || !originOk(req.headers.origin) || new URL(req.url ?? "/", "http://x").pathname !== "/ws") {
    socket.end("HTTP/1.1 403 Forbidden\r\n\r\n");
    return;
  }
  wss.handleUpgrade(req, socket, head, (ws) => {
    clients.add(ws);
    ws.on("close", () => clients.delete(ws));
    ws.on("message", (raw) => {
      let r: Request;
      try {
        r = decodeWire(String(raw)) as typeof r;  // 64-bit integers stay exact, as in the game
      } catch {
        return;
      }
      if (tooDeep(r)) return ws.send(JSON.stringify({ id: typeof r.id === "number" ? r.id : undefined, ok: false, error: "the request is nested more than 256 levels deep" }));
      ws.send(encodeWire(backend.handle(r)));
    });
  });
});

server.listen(port, "127.0.0.1", () => {
  console.log(`Mock dashboard: http://127.0.0.1:${port}/?t=${token}`);
});
const stop = () => {
  backend.stop();
  server.close();
  process.exit(0);
};
process.on("SIGINT", stop);
process.on("SIGTERM", stop);
