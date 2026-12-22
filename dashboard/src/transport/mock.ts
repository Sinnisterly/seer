import { MockBackend } from "../mock/backend";
import { Emitter, type ConnState, type Listener, type Transport } from "./client";
import { decodeWire, encodeWire } from "../lib/num";

// Runs the mock game inside the page. Used by `npm run dev` and when the page
// is opened without a token, so the UI can be tried without a game.
export class MockTransport implements Transport {
  readonly mock = true;
  private events = new Emitter();
  private backend = new MockBackend((event, data) => this.events.emit(event, data));

  async request<T>(op: string, args?: unknown): Promise<T> {
    await new Promise((r) => setTimeout(r, 40 + Math.random() * 80));
    // Through the same text form as the game's socket.
    const reply = this.backend.handle({ id: 0, op, args: decodeWire(encodeWire(args ?? {})) as object });
    if (!reply.ok) throw new Error(reply.error);
    return structuredClone(reply.result) as T;
  }
  on(event: string, fn: Listener) {
    return this.events.on(event, fn);
  }
  onState(fn: (s: ConnState) => void) {
    fn("open");
    return () => {};
  }
  close() {
    this.backend.stop();
  }
}
