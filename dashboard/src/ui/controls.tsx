import { useState, type CSSProperties, type ReactNode } from "react";
import type { Status } from "../protocol";
import { Icon } from "./Icon";
import { Tip } from "./Tooltip";
import { useToast } from "./Toast";
import { hotkeyFrom } from "../lib/hotkey";

export function Switch({ checked, onChange, label, disabled }: { checked: boolean; onChange: (v: boolean) => void; label: string; disabled?: boolean }) {
  return <button type="button" role="switch" aria-checked={checked} aria-label={label} className="switch" disabled={disabled} onClick={() => onChange(!checked)} />;
}

export function Seg<T extends string>({ value, onChange, options, label }: { value: T; onChange: (v: T) => void; options: { value: T; label: ReactNode; tip?: string; disabled?: boolean }[]; label: string }) {
  return (
    <div className="seg" role="group" aria-label={label}>
      {options.map((o) => {
        const b = (
          <button key={o.value} type="button" aria-pressed={value === o.value} disabled={o.disabled} onClick={() => onChange(o.value)}>
            {o.label}
          </button>
        );
        return o.tip ? <Tip key={o.value} content={o.tip}>{b}</Tip> : b;
      })}
    </div>
  );
}

const statusText: Record<Status, string> = { ok: "OK", healed: "Healed", pending: "Needs you", broken: "Broken" };
const statusTip: Record<Status, string> = {
  ok: "Found where it was expected.",
  healed: "Moved after an update and was found again automatically. Live for this session; press Save to keep it.",
  pending: "Found more than one possible match. Pick the right one.",
  broken: "Not found. Features that use it are turned off, the rest of the mod keeps working.",
};
export function StatusBadge({ status }: { status: Status }) {
  return (
    <Tip content={statusTip[status]}>
      <span className={`badge ${status}`} tabIndex={0}>
        <span className="dot" />
        {statusText[status]}
      </span>
    </Tip>
  );
}

export function Empty({ icon = "info", title, children, action }: { icon?: string; title: string; children?: ReactNode; action?: ReactNode }) {
  return (
    <div className="empty">
      <Icon name={icon} size={28} />
      <h3>{title}</h3>
      {children && <p>{children}</p>}
      {action}
    </div>
  );
}

export function Kbd({ children }: { children: ReactNode }) {
  return <span className="kbd">{children}</span>;
}

// Captures a key combo like "Ctrl+Shift+F5". Escape cancels, Backspace clears.
export function HotkeyInput({ value, onChange, size = "sm" }: { value: string; onChange: (v: string) => void; size?: "sm" | "md" }) {
  const [listening, setListening] = useState(false);
  const toast = useToast();
  const label = listening ? "Press a key..." : value || "Set hotkey";
  return (
    <Tip content={listening ? "Press the key combo. Esc cancels, Backspace clears." : "Click, then press a key combo. Works while the game window is focused."}>
      <button
        type="button"
        className={`btn ${size === "sm" ? "sm" : ""} ${listening ? "primary" : ""}`}
        aria-label={value ? `Hotkey ${value}, click to change` : "Set hotkey"}
        onClick={() => setListening((l) => !l)}
        onBlur={() => setListening(false)}
        onKeyDown={(e) => {
          if (!listening) return;
          // Tab always moves focus, so it is never captured. Leaving the button stops listening.
          if (e.key === "Tab") return;
          e.preventDefault();
          e.stopPropagation();
          if (e.key === "Escape") return setListening(false);
          if (e.key === "Backspace" || e.key === "Delete") {
            onChange("");
            return setListening(false);
          }
          const k = hotkeyFrom(e);
          if (k === undefined) return;
          if (k === null) return toast("warn", `${e.key} can not be a hotkey`, "Use a letter, a number, F1 to F24, a numpad number, Space, Enter, Insert, Home, End, Page Up, Page Down or an arrow key.");
          onChange(k);
          setListening(false);
        }}
      >
        <Icon name="keyboard" size={13} />
        <span className="mono" style={{ fontSize: 12 }}>{label}</span>
      </button>
    </Tip>
  );
}

export function Sparkline({ values, width = 120, height = 28 }: { values: number[]; width?: number; height?: number }) {
  const v = values.filter((x) => Number.isFinite(x));
  if (v.length < 2) return <svg className="spark" width={width} height={height} aria-hidden="true" />;
  const min = Math.min(...v), max = Math.max(...v);
  const span = max - min || 1;
  const pts = v.map((x, i) => `${(i / (v.length - 1)) * width},${height - 3 - ((x - min) / span) * (height - 6)}`).join(" ");
  const last = pts.split(" ").pop()!.split(",");
  return (
    <svg className="spark" width={width} height={height} viewBox={`0 0 ${width} ${height}`} aria-hidden="true">
      <polyline points={`0,${height} ${pts} ${width},${height}`} fill="var(--accent-soft)" stroke="none" />
      <polyline points={pts} fill="none" stroke="var(--accent)" strokeWidth="1.6" strokeLinejoin="round" />
      <circle cx={last[0]} cy={last[1]} r="2.5" fill="var(--accent)" />
    </svg>
  );
}

export function CopyButton({ text, label = "Copy" }: { text: string; label?: string }) {
  const toast = useToast();
  return (
    <Tip content={label}>
      <button
        className="btn ghost icon sm"
        aria-label={label}
        onClick={async () => {
          try {
            await navigator.clipboard.writeText(text);
            toast("success", "Copied");
          } catch {
            toast("error", "Could not copy", "The browser blocked clipboard access.");
          }
        }}
      >
        <Icon name="copy" size={14} />
      </button>
    </Tip>
  );
}

export function IconBtn({ icon, tip, onClick, disabled, danger, size = "sm", focusKey }: { icon: string; tip: string; onClick: () => void; disabled?: boolean; danger?: boolean; size?: "sm" | "md"; focusKey?: string }) {
  return (
    <Tip content={tip}>
      <button className={`btn ghost icon ${size === "sm" ? "sm" : ""} ${danger ? "danger" : ""}`} aria-label={tip} disabled={disabled} onClick={onClick} data-focus={focusKey}>
        <Icon name={icon} size={size === "sm" ? 14 : 16} />
      </button>
    </Tip>
  );
}

export function download(name: string, data: string | Blob, type = "application/json") {
  const url = URL.createObjectURL(new Blob([data], { type }));
  const a = document.createElement("a");
  a.href = url;
  a.download = name;
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

// A range input with a filled track. The fill is passed as --fill because Chromium has
// no pseudo-element for the filled part of the track.
export function Slider({ value, min, max, step, onChange, onCommit, label, valueText, disabled, className, style }: {
  value: number; min: number; max: number; step?: number | "any"; onChange: (v: number) => void; onCommit?: (v: number) => void;
  label: string; valueText?: string; disabled?: boolean; className?: string; style?: CSSProperties;
}) {
  const span = max - min;
  const fill = span > 0 ? Math.min(100, Math.max(0, ((value - min) / span) * 100)) : 0;
  return (
    <input
      type="range"
      className={`slider ${className ?? ""}`}
      min={min}
      max={max}
      step={step ?? 1}
      value={value}
      aria-label={label}
      aria-valuetext={valueText}
      disabled={disabled}
      style={{ ...style, ["--fill" as string]: `${fill}%` }}
      onChange={(e) => onChange(Number(e.target.value))}
      onPointerUp={(e) => onCommit?.(Number(e.currentTarget.value))}
      onKeyUp={(e) => onCommit?.(Number(e.currentTarget.value))}
    />
  );
}
