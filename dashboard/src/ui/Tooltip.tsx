// Hover and focus tooltips. Each tip is a popover in the top layer
// (popover="hint" where supported, "manual" elsewhere) positioned next to its
// trigger. Escape closes it, the pointer can move onto it, and it stays open
// while the trigger is hovered or focused (WCAG 1.4.13).
import { cloneElement, isValidElement, useCallback, useEffect, useId, useLayoutEffect, useRef, useState, type ReactElement, type ReactNode } from "react";

const hintSupported = (() => {
  if (typeof document === "undefined") return false;
  const d = document.createElement("div");
  try {
    d.setAttribute("popover", "hint");
    return (d as HTMLElement & { popover?: string }).popover === "hint";
  } catch {
    return false;
  }
})();

// Moving between triggers quickly should not wait the full delay again.
let lastClose = 0;

type Side = "top" | "bottom" | "right" | "left";

export function Tip({ content, children, side = "top", delay = 350 }: { content: ReactNode; children: ReactElement; side?: Side; delay?: number }) {
  const id = useId();
  const tipRef = useRef<HTMLSpanElement>(null);
  const trigger = useRef<HTMLElement | null>(null);
  const [open, setOpen] = useState(false);
  const timers = useRef<{ show?: number; hide?: number }>({});

  const show = useCallback(() => {
    clearTimeout(timers.current.hide);
    const wait = Date.now() - lastClose < 400 ? 0 : delay;
    timers.current.show = window.setTimeout(() => setOpen(true), wait);
  }, [delay]);
  const hide = useCallback((now = false) => {
    clearTimeout(timers.current.show);
    clearTimeout(timers.current.hide);
    const close = () => {
      setOpen(false);
      lastClose = Date.now();
    };
    if (now) close();
    else timers.current.hide = window.setTimeout(close, 120);
  }, []);

  useEffect(() => () => {
    clearTimeout(timers.current.show);
    clearTimeout(timers.current.hide);
  }, []);

  useEffect(() => {
    if (!open) return;
    const onKey = (e: KeyboardEvent) => {
      if (e.key === "Escape") hide(true);
    };
    document.addEventListener("keydown", onKey, true);
    return () => document.removeEventListener("keydown", onKey, true);
  }, [open, hide]);

  useLayoutEffect(() => {
    const tip = tipRef.current;
    if (!tip) return;
    if (!open) {
      try { tip.hidePopover?.(); } catch { /* already closed */ }
      return;
    }
    try { tip.showPopover?.(); } catch { /* not supported or already open */ }
    const t = trigger.current?.getBoundingClientRect();
    if (!t) return;
    const r = tip.getBoundingClientRect();
    const gap = 8;
    let x = 0, y = 0;
    let s = side;
    if (s === "top" && t.top - r.height - gap < 4) s = "bottom";
    if (s === "bottom" && t.bottom + r.height + gap > innerHeight - 4) s = "top";
    if (s === "right" && t.right + r.width + gap > innerWidth - 4) s = "left";
    if (s === "top" || s === "bottom") {
      x = t.left + t.width / 2 - r.width / 2;
      y = s === "top" ? t.top - r.height - gap : t.bottom + gap;
    } else {
      y = t.top + t.height / 2 - r.height / 2;
      x = s === "right" ? t.right + gap : t.left - r.width - gap;
    }
    tip.style.left = `${Math.max(6, Math.min(x, innerWidth - r.width - 6))}px`;
    tip.style.top = `${Math.max(6, Math.min(y, innerHeight - r.height - 6))}px`;
  }, [open, side, content]);

  if (!isValidElement(children)) return children;
  const props = children.props as Record<string, unknown>;
  const label = typeof props["aria-label"] === "string" ? (props["aria-label"] as string) : "";
  const same = typeof content === "string" && label.trim().toLowerCase() === content.trim().toLowerCase();
  const chain = (name: string, fn: (e: unknown) => void) => (e: unknown) => {
    (props[name] as ((e: unknown) => void) | undefined)?.(e);
    fn(e);
  };

  return (
    <>
      {cloneElement(children as ReactElement<Record<string, unknown>>, {
        ref: (el: HTMLElement | null) => {
          trigger.current = el;
        },
        "aria-describedby": same ? props["aria-describedby"] : [props["aria-describedby"], id].filter(Boolean).join(" "),
        onPointerEnter: chain("onPointerEnter", (e) => {
          if ((e as PointerEvent).pointerType !== "touch") show();
        }),
        onPointerLeave: chain("onPointerLeave", () => hide()),
        onFocus: chain("onFocus", () => {
          if (trigger.current?.matches(":focus-visible")) show();
        }),
        onBlur: chain("onBlur", () => hide(true)),
        onPointerDown: chain("onPointerDown", () => hide(true)),
      })}
      {/* A span: the trigger can sit inside a <p>. */}
      <span
        ref={tipRef}
        id={id}
        role="tooltip"
        popover={hintSupported ? ("hint" as "manual") : "manual"}
        className="tip"
        onPointerEnter={() => clearTimeout(timers.current.hide)}
        onPointerLeave={() => hide()}
      >
        {content}
      </span>
    </>
  );
}
