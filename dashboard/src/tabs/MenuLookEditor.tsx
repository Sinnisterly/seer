// The Look side of the Menu Builder: layout cards, theme cards, then every setting by group.
import { useCallback, useEffect, useState, type ReactNode } from "react";
import type { MenuFiles, MenuLayout, MenuLook } from "../protocol";
import { applyLayout, applyTheme, fillLook, LAYOUTS, readability, SYSTEM_FONTS, THEMES, contrast } from "../lib/menuLooks";
import { addFile, PICTURE } from "../lib/menuFiles";
import { useStore } from "../lib/store";
import { Seg, Slider, Switch } from "../ui/controls";
import { useToast } from "../ui/Toast";

// A button that opens the file picker. The input stays reachable by keyboard.
export function Upload({ label, accept, onFile, className = "btn sm" }: { label: React.ReactNode; accept: string; onFile: (f: File) => void; className?: string }) {
  return (
    <label className={`${className} upload`}>
      {label}
      <input type="file" className="sr-only" accept={accept} onChange={(e) => { const f = e.target.files?.[0]; e.target.value = ""; if (f) onFile(f); }} />
    </label>
  );
}

// The saved files, and adding to them. `changed` lets the preview load a replaced file again.
export function useSavedFiles(changed: () => void) {
  const { t } = useStore();
  const toast = useToast();
  const [saved, setSaved] = useState<MenuFiles>({ files: [], gameFonts: [] });
  const load = useCallback(() => t.request<MenuFiles>("menu.files").then(setSaved).catch(() => {}), [t]);
  useEffect(() => { load(); }, [load]);
  const fail = (title: string) => (e: unknown) => toast("error", title, e instanceof Error ? e.message : String(e));
  return {
    ...saved,
    add: async (file: File, use: keyof typeof PICTURE | "font", then: (name: string) => void) => {
      try {
        then(await addFile((op, args) => t.request(op, args), file, use));
        changed();
        await load();
      } catch (e) { fail("Could not add the file")(e); }
    },
    remove: (name: string) => t.request("menu.file.remove", { name }).then(() => { changed(); return load(); }).catch(fail("Could not delete the file")),
  };
}
export type SavedFiles = ReturnType<typeof useSavedFiles>;

function Group({ title, help, children }: { title: string; help?: string; children: ReactNode }) {
  return (
    <details className="look-group" open>
      <summary>{title}</summary>
      <div className="look-fields">
        {help && <p className="look-help">{help}</p>}
        {children}
      </div>
    </details>
  );
}

function Range({ label, value, min, max, step = 1, unit = "", onChange, help }: {
  label: string; value: number; min: number; max: number; step?: number; unit?: string; onChange: (v: number) => void; help?: string;
}) {
  return (
    <div className="field">
      <span>{label}: {value}{unit}</span>
      <Slider value={value} min={min} max={max} step={step} label={label} valueText={`${value}${unit}`} onChange={onChange} />
      {help && <small>{help}</small>}
    </div>
  );
}

function Color({ label, value, onChange }: { label: string; value: string; onChange: (v: string) => void }) {
  return (
    <label className="look-color">
      <input type="color" value={value.toLowerCase()} onChange={(e) => onChange(e.target.value.toUpperCase())} />
      <span>{label}</span>
    </label>
  );
}

function Choose<T extends string>({ label, value, options, onChange }: { label: string; value: T; options: [T, string][]; onChange: (v: T) => void }) {
  return (
    <div className="field">
      <span>{label}</span>
      <Seg label={label} value={value} onChange={onChange} options={options.map(([v, text]) => ({ value: v, label: text }))} />
    </div>
  );
}

// A saved picture: pick one, upload one, or delete it.
function Picture({ label, value, use, saved, onChange }: { label: string; value: string; use: "bg" | "logo"; saved: SavedFiles; onChange: (name: string) => void }) {
  const images = saved.files.filter((f) => f.kind === "image");
  return (
    <div className="field">
      <span>{label}</span>
      <div className="row wrap">
        <select className="select grow" aria-label={label} value={value} onChange={(e) => onChange(e.target.value)}>
          <option value="">None</option>
          {images.map((f) => <option key={f.name} value={f.name}>{f.name}</option>)}
          {value && !images.some((f) => f.name === value) && <option value={value}>{value} (missing)</option>}
        </select>
        <Upload label="Upload" accept="image/*" onFile={(f) => saved.add(f, use, onChange)} />
        {images.some((f) => f.name === value) && (
          <button type="button" className="btn sm" onClick={() => { if (confirm(`Delete ${value}? Menus that use it will lose the picture.`)) { onChange(""); saved.remove(value); } }}>Delete</button>
        )}
      </div>
    </div>
  );
}

// A tiny drawing of where a layout puts things.
function Sketch({ shape }: { shape: (typeof LAYOUTS)[number]["shape"] }) {
  return (
    <span className={`sketch sketch-${shape.pages}${shape.split ? " split" : ""}`} aria-hidden="true">
      <i className="s-title" />
      <span className="s-body">
        <i className="s-pages" />
        <span className={`s-rows${shape.columns === 2 ? " two" : ""}`}><i /><i /><i /><i /></span>
        {shape.details && <i className="s-details" />}
      </span>
    </span>
  );
}

export function MenuLookEditor({ menu, accent, saved, edit }: { menu: MenuLayout; accent: string; saved: SavedFiles; edit: (fn: (l: MenuLayout) => MenuLayout) => void }) {
  const look = fillLook(menu.look), { layout, colors, background: bg, font } = look;
  const set = (patch: Partial<MenuLook>) => edit((l) => ({ ...l, look: { ...fillLook(l.look), ...patch } }));
  const setLayout = (patch: Partial<MenuLook["layout"]>) => edit((l) => { const x = fillLook(l.look); return { ...l, look: { ...x, layout: { ...x.layout, ...patch } } }; });
  const setColor = (patch: Partial<MenuLook["colors"]>) => edit((l) => { const x = fillLook(l.look); return { ...l, look: { ...x, colors: { ...x.colors, ...patch } } }; });
  const setBg = (patch: Partial<MenuLook["background"]>) => edit((l) => { const x = fillLook(l.look); return { ...l, look: { ...x, background: { ...x.background, ...patch } } }; });
  const setFont = (patch: Partial<MenuLook["font"]>) => edit((l) => { const x = fillLook(l.look); return { ...l, look: { ...x, font: { ...x.font, ...patch } } }; });

  const hardToRead = Math.min(readability(look), readability(look, colors.dim)) < 4.5;
  const faintAccent = bg.kind !== "image" && contrast(accent, bg.color) < 3;
  const fonts = saved.files.filter((f) => f.kind === "font");
  const preset = look.preset || "compact", theme = look.theme;

  return (
    <section className="card look-editor" aria-label="Look">
      <div className="card-body">
        <h3 id="look-layouts">Layout</h3>
        <p className="look-help">Where things go. Your colors and font stay as they are.</p>
        <div className="look-cards" role="group" aria-labelledby="look-layouts">
          {LAYOUTS.map((p) => (
            <button key={p.id} type="button" className="look-card" aria-pressed={preset === p.id} onClick={() => edit((l) => applyLayout(l, p.id))}>
              <Sketch shape={p.shape} />
              <strong>{p.name}</strong>
              <small>{p.tip}</small>
            </button>
          ))}
        </div>
        <h3 id="look-themes">Theme</h3>
        <p className="look-help">Colors, corners and font in one click. Change anything below afterwards.</p>
        <div className="look-cards themes" role="group" aria-labelledby="look-themes">
          {THEMES.map((t) => (
            <button key={t.id} type="button" className="look-card" aria-pressed={theme === t.id} onClick={() => edit((l) => applyTheme(l, t.id))}>
              <span className="swatch" aria-hidden="true" style={{ background: `linear-gradient(${t.skin.background.angle}deg, ${t.skin.background.color}, ${t.skin.background.kind === "gradient" ? t.skin.background.color2 : t.skin.background.color})`, borderRadius: t.skin.corners / 2 }}>
                <i style={{ background: t.accent }} /><i style={{ background: t.skin.colors.text }} /><i style={{ background: t.skin.colors.dim }} />
              </span>
              <strong>{t.name}</strong>
            </button>
          ))}
        </div>

        <Group title="Arrangement">
          <Choose label="Page list" value={layout.pages} onChange={(pages) => setLayout({ pages })} options={[["left", "Left"], ["right", "Right"], ["top", "Top"], ["bottom", "Bottom"]]} />
          <Choose label="Columns" value={String(layout.columns) as "1" | "2"} onChange={(v) => setLayout({ columns: v === "2" ? 2 : 1 })} options={[["1", "One"], ["2", "Two"]]} />
          <div className="look-switch"><Switch label="Details panel" checked={layout.details} onChange={(details) => setLayout({ details })} /><span>Details panel: shows help for the row you point at</span></div>
          <div className="look-switch"><Switch label="Separate panels" checked={layout.split} onChange={(split) => setLayout({ split })} /><span>Separate panels, with gaps between them</span></div>
          <Range label="Width" value={menu.width} min={300} max={1200} step={10} unit=" px" onChange={(width) => edit((l) => ({ ...l, width }))} />
          <div className="look-switch"><Switch label="As tall as its rows" checked={!layout.height} onChange={(auto) => setLayout({ height: auto ? 0 : 500 })} /><span>As tall as its rows</span></div>
          {!!layout.height && <Range label="Height" value={layout.height} min={200} max={1400} step={10} unit=" px" onChange={(height) => setLayout({ height })} help="Rows scroll when they do not fit." />}
          <Range label="Space between rows" value={layout.spacing} min={0} max={20} unit=" px" onChange={(spacing) => setLayout({ spacing })} />
        </Group>

        <Group title="Background">
          <Choose label="Fill" value={bg.kind} onChange={(kind) => setBg({ kind })} options={[["color", "Color"], ["gradient", "Gradient"], ["image", "Picture"]]} />
          <div className="row wrap">
            <Color label={bg.kind === "gradient" ? "From" : "Color"} value={bg.color} onChange={(color) => setBg({ color })} />
            {bg.kind === "gradient" && <Color label="To" value={bg.color2} onChange={(color2) => setBg({ color2 })} />}
          </div>
          {bg.kind === "gradient" && <Range label="Angle" value={bg.angle} min={0} max={359} unit={"\u00B0"} onChange={(angle) => setBg({ angle })} />}
          {bg.kind === "image" && (
            <>
              <Picture label="Background picture" value={bg.image} use="bg" saved={saved} onChange={(image) => setBg({ image })} />
              <Choose label="Fit" value={bg.fit} onChange={(fit) => setBg({ fit })} options={[["fill", "Fill"], ["stretch", "Stretch"], ["tile", "Tile"]]} />
            </>
          )}
          <Choose label="Texture" value={bg.texture} onChange={(texture) => setBg({ texture })} options={[["none", "None"], ["stripes", "Stripes"], ["dots", "Dots"], ["grid", "Grid"]]} />
          {bg.texture !== "none" && <Range label="Texture strength" value={bg.strength} min={0} max={100} unit="%" onChange={(strength) => setBg({ strength })} />}
          <Range label="Opacity" value={bg.opacity} min={0} max={100} unit="%" onChange={(opacity) => setBg({ opacity })} help="Lower lets the game show through. Text and buttons stay solid." />
        </Group>

        <Group title="Colors and shape">
          <div className="look-colors">
            <Color label="Accent" value={accent} onChange={(v) => edit((l) => ({ ...l, accent: v }))} />
            <Color label="Text" value={colors.text} onChange={(text) => setColor({ text })} />
            <Color label="Dim text" value={colors.dim} onChange={(dim) => setColor({ dim })} />
            <Color label="Row" value={colors.row} onChange={(row) => setColor({ row })} />
            <Color label="Field" value={colors.field} onChange={(field) => setColor({ field })} />
            <Color label="Line" value={colors.line} onChange={(line) => setColor({ line })} />
          </div>
          {hardToRead && <p className="look-warn" role="status">Text is hard to read on this background. Make the text much lighter or much darker.</p>}
          {faintAccent && <p className="look-warn" role="status">The accent color is faint on this background.</p>}
          <Range label="Corners" value={look.corners} min={0} max={24} unit=" px" onChange={(corners) => set({ corners })} />
          <Range label="Border" value={look.border} min={0} max={4} unit=" px" onChange={(border) => set({ border })} />
          <Range label="Row strength" value={look.row_opacity} min={0} max={100} unit="%" onChange={(row_opacity) => set({ row_opacity })} help="How much the row color shows." />
        </Group>

        <Group title="Font">
          <Choose label="Source" value={font.kind} options={[["system", "Windows"], ["file", "My file"], ["game", "The game"]]}
            onChange={(kind) => setFont({ kind, name: kind === "system" ? SYSTEM_FONTS[0] : (kind === "file" ? fonts[0]?.name : saved.gameFonts[0]) ?? "" })} />
          {font.kind === "system" && (
            <select className="select" aria-label="Font" value={font.name} onChange={(e) => setFont({ name: e.target.value })}>
              {SYSTEM_FONTS.map((n) => <option key={n}>{n}</option>)}
              {!SYSTEM_FONTS.includes(font.name) && <option>{font.name}</option>}
            </select>
          )}
          {font.kind === "file" && (
            <>
              <div className="row wrap">
                <select className="select grow" aria-label="Font file" value={font.name} onChange={(e) => setFont({ name: e.target.value })}>
                  <option value="">Pick a font</option>
                  {fonts.map((f) => <option key={f.name}>{f.name}</option>)}
                </select>
                <Upload label="Upload a font" accept=".ttf,.otf" onFile={(f) => saved.add(f, "font", (name) => setFont({ kind: "file", name }))} />
                {fonts.some((f) => f.name === font.name) && (
                  <button type="button" className="btn sm" onClick={() => { if (confirm(`Delete ${font.name}?`)) { setFont({ kind: "system", name: SYSTEM_FONTS[0] }); saved.remove(font.name); } }}>Delete</button>
                )}
              </div>
              <p className="look-help">A font file goes into your exported menu. Check that its license lets you share it.</p>
            </>
          )}
          {font.kind === "game" && (
            saved.gameFonts.length ? (
              <>
                <select className="select" aria-label="Game font" value={font.name} onChange={(e) => setFont({ name: e.target.value })}>
                  {!saved.gameFonts.includes(font.name) && <option value={font.name}>{font.name || "Pick a font"}</option>}
                  {saved.gameFonts.map((n) => <option key={n}>{n}</option>)}
                </select>
                <p className="look-help">Read from the player's own game, never copied into your menu. The preview shows Segoe UI instead.</p>
              </>
            ) : <p className="look-help">No font files found in this game's folder.</p>
          )}
          <Range label="Text size" value={font.size} min={12} max={28} unit=" px" onChange={(size) => setFont({ size })} />
        </Group>

        <Group title="Logo">
          <Picture label="Logo" value={look.logo} use="logo" saved={saved} onChange={(logo) => set({ logo })} />
          <p className="look-help">Shown next to the title. A wide picture with a clear background works best.</p>
        </Group>
      </div>
    </section>
  );
}
