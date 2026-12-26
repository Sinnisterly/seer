// Shared state: the transport, the hello info, settings and theme.
import { createContext, useCallback, useContext, useEffect, useRef, useState, type ReactNode } from "react";
import type { Hello, Settings } from "../protocol";
import type { ConnState, Transport } from "../transport/client";

interface Store {
  t: Transport;
  hello: Hello | null;
  conn: ConnState;
  settings: Settings | null;
  setSettings: (patch: Partial<Settings>) => Promise<void>;
  refreshHello: () => Promise<void>;
  rev: number;               // goes up on Refresh, so loaded pages read again
  refreshAll: () => void;
}

const Ctx = createContext<Store | null>(null);
/** For parts that also render outside the app, such as the menu preview in a test. */
export const useOptionalStore = () => useContext(Ctx);
export function useStore() {
  const s = useContext(Ctx);
  if (!s) throw new Error("no store");
  return s;
}

// Readable text on top of the accent: white, or near black for light accents.
function onAccent(hex: string) {
  const n = parseInt(hex.slice(1), 16);
  const ch = [(n >> 16) & 255, (n >> 8) & 255, n & 255].map((c) => {
    const s = c / 255;
    return s <= 0.03928 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4;
  });
  const lum = 0.2126 * ch[0] + 0.7152 * ch[1] + 0.0722 * ch[2];
  return lum > 0.45 ? "#0b0f14" : "#ffffff";
}

export function applyTheme(theme: "dark" | "light", accent: string) {
  const meta = document.querySelector<HTMLMetaElement>('meta[name="color-scheme"]');
  if (meta) meta.content = theme;
  const root = document.documentElement.style;
  root.setProperty("--user-accent", accent);
  root.setProperty("--on-accent", onAccent(accent));
  try {
    localStorage.setItem("seer.theme", theme);
    localStorage.setItem("seer.accent", accent);
  } catch {
    /* storage blocked: the theme still applies for this visit */
  }
}

export function StoreProvider({ t, children }: { t: Transport; children: ReactNode }) {
  const [hello, setHello] = useState<Hello | null>(null);
  const [conn, setConn] = useState<ConnState>("connecting");
  const [settings, setLocal] = useState<Settings | null>(null);
  const [rev, setRev] = useState(0);

  const refreshHello = useCallback(async () => {
    const h = await t.request<Hello>("hello");
    setHello(h);
    setLocal(h.settings);
    applyTheme(h.settings.theme, h.settings.accent);
  }, [t]);

  useEffect(() => t.onState(setConn), [t]);

  // The game may be too busy to answer the first time: try until it does.
  useEffect(() => {
    if (conn !== "open") return;
    let alive = true;
    let timer: ReturnType<typeof setTimeout> | undefined;
    const run = () => refreshHello().catch(() => { if (alive) timer = setTimeout(run, 2000); });
    run();
    return () => { alive = false; clearTimeout(timer); };
  }, [conn, refreshHello]);

  // Another tab changed the theme.
  useEffect(() => {
    const onStorage = (e: StorageEvent) => {
      if (e.key === "seer.theme" && (e.newValue === "light" || e.newValue === "dark")) setLocal((s) => (s ? { ...s, theme: e.newValue as "dark" | "light" } : s));
    };
    addEventListener("storage", onStorage);
    return () => removeEventListener("storage", onStorage);
  }, []);

  useEffect(() => {
    if (settings) applyTheme(settings.theme, settings.accent);
  }, [settings]);

  const setSettings = useCallback(async (patch: Partial<Settings>) => {
    let before: Settings | null = null;
    setLocal((s) => { before = s; return s ? { ...s, ...patch } : s; });
    try {
      setLocal(await t.request<Settings>("settings.set", patch));
    } catch (e) {
      // Not saved: show the old values again.
      setLocal((s) => s && before && { ...s, ...Object.fromEntries(Object.keys(patch).map((k) => [k, before![k as keyof Settings]])) });
      throw e;
    }
  }, [t]);

  const refreshAll = useCallback(() => { setRev((r) => r + 1); refreshHello().catch(() => {}); }, [refreshHello]);

  return <Ctx.Provider value={{ t, hello, conn, settings, setSettings, refreshHello, rev, refreshAll }}>{children}</Ctx.Provider>;
}

// Subscribes to a transport event for the life of the component.
export function useEvent<T>(event: string, fn: (data: T) => void) {
  const { t } = useStore();
  const ref = useRef(fn);
  ref.current = fn;
  useEffect(() => t.on(event, (d) => ref.current(d as T)), [t, event]);
}

// Calls fn, waits for it to finish, then waits ms before the next call. Unlike
// setInterval, slow replies never pile up. fn gets an "alive" check.
export function usePoll(fn: (alive: () => boolean) => Promise<void> | void, ms: number, deps: unknown[], enabled = true) {
  useEffect(() => {
    let alive = true;
    let timer: ReturnType<typeof setTimeout> | undefined;
    const run = async () => {
      try {
        await fn(() => alive);
      } catch {
        /* the next round tries again */
      }
      if (alive && enabled) timer = setTimeout(run, ms);
    };
    run();
    return () => {
      alive = false;
      clearTimeout(timer);
    };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [...deps, enabled, ms]);
}

// Runs fn when the socket is open: on mount, when deps change, after a
// reconnect and on Refresh. Whatever it loads must not replace something the user has not saved.
export function useLoad(fn: () => unknown, deps: unknown[]) {
  const { conn, rev } = useStore();
  useEffect(() => {
    if (conn === "open") fn();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [conn, rev, ...deps]);
}

// Runs a request and reloads it when deps change. Errors are kept, not thrown.
export function useRequest<T>(op: string, args: unknown, deps: unknown[] = []) {
  const { t } = useStore();
  const [data, setData] = useState<T | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [loading, setLoading] = useState(true);
  const reload = useCallback(async () => {
    setLoading(true);
    try {
      setData(await t.request<T>(op, args));
      setError(null);
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    } finally {
      setLoading(false);
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [t, op, JSON.stringify(args)]);
  useLoad(reload, [reload, ...deps]);
  return { data, error, loading, reload, setData };
}
