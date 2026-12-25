import type { EventMsg, Reply } from "../protocol";
import { decodeWire, encodeWire } from "../lib/num";

export type Listener = (data: unknown) => void;
export type ConnState = "connecting" | "open" | "closed" | "denied";

// Anything that can answer dashboard requests: the DLL over WebSocket or the mock.
export interface Transport {
  readonly mock: boolean;
  request<T = unknown>(op: string, args?: unknown): Promise<T>;
  on(event: string, fn: Listener): () => void;
  onState(fn: (s: ConnState) => void): () => void;
  close(): void;
}

export class Emitter {
  private map = new Map<string, Set<Listener>>();
  on(event: string, fn: Listener) {
    let set = this.map.get(event);
    if (!set) this.map.set(event, (set = new Set()));
    set.add(fn);
    return () => set!.delete(fn);
  }
  emit(event: string, data: unknown) {
    this.map.get(event)?.forEach((fn) => {
      try {
        fn(data);
      } catch (e) {
        console.error(e);
      }
    });
  }
}

// WebSocket to the DLL. Reconnects with backoff while the game runs; a closed
// server (game exited, idle stop) shows as "closed" in the UI.
export class WsTransport implements Transport {
  readonly mock = false;
  private ws: WebSocket | null = null;
  private next = 1;
  private pending = new Map<number, { resolve: (v: unknown) => void; reject: (e: Error) => void; timer: number }>();
  private events = new Emitter();
  private states = new Set<(s: ConnState) => void>();
  private state: ConnState = "connecting";
  private retry = 0;
  private stopped = false;
  private lost = false;   // the socket dropped and has not come back
  private queue = new Map<number, string>();

  constructor(private url: string) {
    this.connect();
  }

  private setState(s: ConnState) {
    this.state = s;
    this.states.forEach((fn) => fn(s));
  }

  private connect() {
    if (this.stopped) return;
    this.setState("connecting");
    const ws = new WebSocket(this.url);
    this.ws = ws;
    ws.onopen = () => {
      this.retry = 0;
      this.lost = false;
      this.setState("open");
      for (const m of this.queue.values()) ws.send(m);
      this.queue.clear();
    };
    ws.onmessage = (e) => {
      let msg: Reply & EventMsg;
      try {
        msg = decodeWire(String(e.data)) as Reply & EventMsg;
        // A menu pack is saved to a file, so its 64-bit numbers must stay numbers.
        if ((msg.result as { pack?: unknown } | undefined)?.pack) msg = decodeWire(String(e.data), true) as Reply & EventMsg;
      } catch {
        return;
      }
      if (msg.event) {
        this.events.emit(msg.event, msg.data);
        return;
      }
      const p = this.pending.get(msg.id);
      if (!p) return;
      this.pending.delete(msg.id);
      clearTimeout(p.timer);
      if (msg.ok) p.resolve(msg.result);
      else p.reject(new Error(msg.error || "request failed"));
    };
    ws.onclose = (e) => {
      // Requests that never went out are dropped, not replayed on the next connection:
      // a late write or call could surprise the user.
      this.queue.clear();
      this.lost = true;
      for (const [, p] of this.pending) {
        clearTimeout(p.timer);
        p.reject(new Error("connection lost"));
      }
      this.pending.clear();
      if (this.stopped) return;
      // A refused upgrade shows up as 1006, so ask /health whether the key is still good.
      // A restarted dashboard has a new key: retrying with the old one will not help.
      if (e.code === 1008) return this.setState("denied");
      this.setState("closed");
      this.checkKey().then((ok) => {
        if (ok === false) return this.setState("denied");
        const wait = Math.min(15000, 500 * 2 ** this.retry++);
        setTimeout(() => this.connect(), wait);
      });
    };
  }

  // true or false from /health, null when the server is not answering at all.
  private async checkKey(): Promise<boolean | null> {
    try {
      const u = new URL(this.url.replace(/^ws/, "http"));
      const r = await fetch(`${u.origin.replace(/^ws/, "http")}/health?t=${encodeURIComponent(u.searchParams.get("t") ?? "")}`, { cache: "no-store" });
      const j = (await r.json()) as { ok?: boolean };
      return j.ok === true;
    } catch {
      return null;
    }
  }

  request<T>(op: string, args?: unknown): Promise<T> {
    if (this.stopped || this.state === "denied") return Promise.reject(new Error("connection closed"));
    // After a drop nothing is queued: a write must fail now, not arrive later.
    if (this.lost) return Promise.reject(new Error("not connected to the game"));
    const id = this.next++;
    const text = encodeWire({ id, op, args: args ?? {} });
    return new Promise<T>((resolve, reject) => {
      const timer = window.setTimeout(() => {
        this.queue.delete(id);
        this.pending.delete(id);
        reject(new Error(`${op} timed out`));
      }, 15000);
      this.pending.set(id, { resolve: resolve as (v: unknown) => void, reject, timer });
      if (this.ws && this.ws.readyState === WebSocket.OPEN) this.ws.send(text);
      else this.queue.set(id, text);
    });
  }

  on(event: string, fn: Listener) {
    return this.events.on(event, fn);
  }

  onState(fn: (s: ConnState) => void) {
    this.states.add(fn);
    fn(this.state);
    return () => {
      this.states.delete(fn);
    };
  }

  close() {
    this.stopped = true;
    this.queue.clear();
    for (const p of this.pending.values()) {
      clearTimeout(p.timer);
      p.reject(new Error("connection closed"));
    }
    this.pending.clear();
    this.ws?.close();
  }
}
