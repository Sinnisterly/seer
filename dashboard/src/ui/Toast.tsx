// Toasts live in one labelled region in the top layer. Errors stay until
// closed; other toasts close after a few seconds unless focus is inside them.
// Everything shown here is also written to the live log on the Offsets & Log page.
import { createContext, useCallback, useContext, useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { Icon } from "./Icon";

export type ToastKind = "info" | "success" | "warn" | "error";
interface Toast { id: number; kind: ToastKind; title: string; text?: string }
type Push = (kind: ToastKind, title: string, text?: string) => void;

const Ctx = createContext<Push>(() => {});
export const useToast = () => useContext(Ctx);

let nextId = 1;

function announce(text: string) {
  const doc = document as Document & { ariaNotify?: (msg: string) => void };
  if (typeof doc.ariaNotify === "function") {
    doc.ariaNotify(text);
    return;
  }
  const live = document.getElementById("toast-live");
  if (live) {
    live.textContent = "";
    setTimeout(() => (live.textContent = text), 30);
  }
}

export function ToastProvider({ children }: { children: ReactNode }) {
  const [toasts, setToasts] = useState<Toast[]>([]);
  const region = useRef<HTMLDivElement>(null);

  const close = useCallback((id: number) => {
    setToasts((list) => {
      const i = list.findIndex((t) => t.id === id);
      const el = document.getElementById(`toast-${id}`);
      // Keep keyboard users in the stack when they close a focused toast.
      if (el?.contains(document.activeElement)) {
        const next = list[i + 1] ?? list[i - 1];
        setTimeout(() => (next ? document.querySelector<HTMLElement>(`#toast-${next.id} button`)?.focus() : document.querySelector<HTMLElement>("main")?.focus()), 0);
      }
      return list.filter((t) => t.id !== id);
    });
  }, []);

  const push = useCallback<Push>((kind, title, text) => {
    const t = { id: nextId++, kind, title, text };
    setToasts((list) => [...list.slice(-4), t]);
    announce(text ? `${title}. ${text}` : title);
    if (kind !== "error") {
      const tryClose = () => {
        const el = document.getElementById(`toast-${t.id}`);
        if (el?.contains(document.activeElement) || el?.matches(":hover")) setTimeout(tryClose, 1500);
        else close(t.id);
      };
      setTimeout(tryClose, kind === "warn" ? 7000 : 4500);
    }
  }, [close]);

  const newest = toasts.at(-1)?.id ?? 0;
  const raised = useRef(0);
  useLayoutEffect(() => {
    const el = region.current as (HTMLDivElement & { showPopover?: () => void; hidePopover?: () => void }) | null;
    if (!el) return;
    try {
      if (!toasts.length) el.hidePopover?.();
      else if (newest > raised.current) {
        // Shown again for each new toast, so it is above a dialog that opened after the last one.
        raised.current = newest;
        if (el.matches(":popover-open")) el.hidePopover?.();
        el.showPopover?.();
      }
    } catch {
      /* state already matches */
    }
  }, [toasts.length, newest]);

  useEffect(() => {
    const onError = (e: PromiseRejectionEvent) => console.warn(e.reason);
    addEventListener("unhandledrejection", onError);
    return () => removeEventListener("unhandledrejection", onError);
  }, []);

  const icon = { info: "info", success: "check", warn: "alert", error: "alert" } as const;
  return (
    <Ctx.Provider value={push}>
      {children}
      <div ref={region} popover="manual" className="toasts" role="region" aria-label="Notifications">
        {toasts.map((t) => (
          <div key={t.id} id={`toast-${t.id}`} className={`toast ${t.kind}`}>
            <Icon name={icon[t.kind]} size={18} />
            <div className="grow">
              <div className="toast-title">{t.title}</div>
              {t.text && <div className="toast-text">{t.text}</div>}
            </div>
            <button className="btn ghost icon sm" aria-label="Close notification" onClick={() => close(t.id)}>
              <Icon name="x" size={14} />
            </button>
          </div>
        ))}
      </div>
      <p className="sr-only">Notifications</p>
      <div id="toast-live" className="sr-only" aria-live="polite" />
    </Ctx.Provider>
  );
}
