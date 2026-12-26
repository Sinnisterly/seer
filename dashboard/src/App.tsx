// App shell: side rail, top bar with the game, unsaved-repairs banner, settings.
import { useCallback, useEffect, useRef, useState } from "react";
import type { EngineId, TargetList } from "./protocol";
import { applyTheme, useEvent, useLoad, useStore } from "./lib/store";
import { Credits } from "./tabs/Credits";
import { Discover } from "./tabs/Discover";
import { Dumper } from "./tabs/Dumper";
import { Home } from "./tabs/Home";
import { MenuBuilder } from "./tabs/MenuBuilder";
import { Scanner } from "./tabs/Scanner";
import type { FieldLimit } from "./tabs/Fields";
import { Explorer, type Jump } from "./tabs/Explorer";
import { Features } from "./tabs/Features";
import { Health } from "./tabs/Health";
import { PatchDiff } from "./tabs/PatchDiff";
import { Dialog } from "./ui/Dialog";
import { Icon } from "./ui/Icon";
import { Kbd, Switch } from "./ui/controls";
import { Tip } from "./ui/Tooltip";
import { useToast } from "./ui/Toast";

type Tab = "home" | "discover" | "scanner" | "explorer" | "features" | "menu" | "health" | "dump" | "diff" | "credits";
const tabs: { id: Tab; label: string; icon: string; tip: string; group: string }[] = [
  { id: "home", label: "Start here", icon: "info", tip: "What this game is and what to do first", group: "Start" },
  { id: "discover", label: "Discover", icon: "bolt", tip: "Likely cheats found by name: health, money, speed, debug", group: "Find" },
  { id: "scanner", label: "Find a value", icon: "scan", tip: "Search memory for a number you can see in game", group: "Find" },
  { id: "explorer", label: "Explorer", icon: "explorer", tip: "Browse and search everything in the game", group: "Find" },
  { id: "features", label: "Features", icon: "features", tip: "The cheats and tweaks you saved", group: "Build" },
  { id: "menu", label: "Menu Builder", icon: "layers", tip: "Put your features in an in-game menu", group: "Build" },
  { id: "health", label: "Offsets & Log", icon: "health", tip: "Saved offsets, repairs after updates, watches, hooks and the log", group: "Advanced" },
  { id: "dump", label: "Dumper", icon: "download", tip: "Save classes, offsets and strings to the dump folder", group: "Advanced" },
  { id: "diff", label: "Patch Diff", icon: "diff", tip: "Compare offsets between two game versions and export code", group: "Advanced" },
  { id: "credits", label: "Credits", icon: "credits", tip: "About, links and licenses", group: "Advanced" },
];
const BRAND = "#FE0F24";
const fromHash = (): Tab => {
  const h = location.hash.slice(1) as Tab;
  return tabs.some((t) => t.id === h) ? h : "home";
};

function SettingsDialog({ open, onClose }: { open: boolean; onClose: () => void }) {
  const { settings, setSettings, hello } = useStore();
  const toast = useToast();
  const [hex, setHex] = useState(settings?.accent ?? BRAND);
  useEffect(() => { if (open) setHex(settings?.accent ?? BRAND); }, [open, settings?.accent]);
  const valid = /^#[0-9a-f]{6}$/i.test(hex);
  // Show the color at once, save it once the user stops dragging (each save writes seer.ini).
  const timer = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  const apply = (v: string) => {
    if (!/^#[0-9a-f]{6}$/i.test(v)) return;
    applyTheme(settings?.theme ?? "dark", v);
    clearTimeout(timer.current);
    timer.current = setTimeout(() => {
      setSettings({ accent: v.toUpperCase() }).catch((e) => toast("error", "Could not save the accent", e instanceof Error ? e.message : String(e)));
    }, 300);
  };
  return (
    <Dialog open={open} onClose={onClose} title={<span className="row"><Icon name="settings" size={18} /> Settings</span>} footer={<button className="btn primary" onClick={onClose}>Done</button>}>
      <div className="field">
        <span>Accent color</span>
        <div className="row">
          <Tip content="Pick a color">
            <input type="color" value={valid ? hex : BRAND} onChange={(e) => { setHex(e.target.value); apply(e.target.value); }} aria-label="Accent color picker" style={{ width: 40, height: 34, padding: 2, border: "1px solid var(--line-2)", borderRadius: 8, background: "var(--panel-2)" }} />
          </Tip>
          <input className="input mono grow" value={hex} maxLength={7} aria-label="Accent hex code" aria-invalid={!valid} onChange={(e) => { setHex(e.target.value); if (/^#[0-9a-f]{6}$/i.test(e.target.value)) apply(e.target.value); }} />
          <Tip content="Back to the brand red">
            <button className="btn" onClick={() => { setHex(BRAND); apply(BRAND); }} disabled={settings?.accent?.toUpperCase() === BRAND}>Reset</button>
          </Tip>
        </div>
        <small>{valid ? "Saved to seer.ini. Light mode uses a darker shade of it so text stays readable." : "Use a hex code like #FE0F24."}</small>
      </div>
      <div className="field">
        <span>Text in the game</span>
        <Switch checked={settings?.hint ?? true} onChange={(v) => setSettings({ hint: v }).catch((e) => toast("error", "Could not change it", e instanceof Error ? e.message : String(e)))} label="Show the status text in the top left of the game" />
        <small>The line that says how to open this dashboard. <Kbd>{settings?.keyHint ?? "Ctrl+F7"}</Kbd> also hides or shows it in game.</small>
      </div>
      <div className="row" style={{ gap: 8 }}>
        <button className="btn primary sm">Primary</button>
        <span className="badge accent">Badge</span>
        <span className="switch" role="presentation" aria-checked="true" />
        <input type="range" className="slider" defaultValue={60} aria-label="Preview slider" style={{ width: 120, ["--fill" as string]: "60%" }} />
      </div>
      {hello && (
        <table className="table" style={{ fontSize: 12.5 }}>
          <tbody>
            <tr><td className="muted">Open dashboard</td><td><Kbd>{settings?.keyDashboard ?? "Ctrl+F8"}</Kbd></td></tr>
            <tr><td className="muted">Stops after</td><td>{settings?.idleMinutes ?? 10} minutes with no dashboard and no change in game</td></tr>
            <tr><td className="muted">Port</td><td className="num">{settings?.port}</td></tr>
            <tr><td className="muted">Files</td><td className="num" style={{ wordBreak: "break-all" }}>{hello.dataDir}</td></tr>
          </tbody>
        </table>
      )}
    </Dialog>
  );
}

function Screen({ icon, title, children }: { icon: string; title: string; children: React.ReactNode }) {
  return (
    <div className="center">
      <div className="card connect">
        <div className="screen-icon"><Icon name={icon} size={22} /></div>
        <h2 style={{ margin: 0 }}>{title}</h2>
        <div className="muted">{children}</div>
      </div>
    </div>
  );
}

export function App() {
  const { t, hello, conn, settings, setSettings, refreshAll } = useStore();
  const toast = useToast();
  const [tab, setTab] = useState<Tab>(fromHash);
  const [unsaved, setUnsaved] = useState(false);
  const [problems, setProblems] = useState(0);
  const [featCount, setFeatCount] = useState(0);
  const [settingsOpen, setSettingsOpen] = useState(false);
  const [jump, setJump] = useState<Jump | null>(null);
  const [searchSignal, setSearchSignal] = useState(0);
  const [limit, setLimit] = useState<FieldLimit | null>(null);
  const findValue = useCallback(async (l: FieldLimit) => {
    // An earlier search was over other objects. One still running is left to finish.
    await t.request("fields.reset", { engine: l.engine }).catch(() => {});
    setLimit(l);
    setTab("scanner");
    history.replaceState(null, "", `${location.pathname}${location.search}#scanner`);
  }, [t]);
  const used = useCallback((which: "jump" | "search") => { if (which === "jump") setJump(null); else setSearchSignal(0); }, []);
  const openInExplorer = useCallback((engine: EngineId, id: string, name: string, member?: string) => {
    setJump({ engine, id, name, member, n: Date.now() });
    setTab("explorer");
    history.replaceState(null, "", `${location.pathname}${location.search}#explorer`);
  }, []);

  const go = useCallback((id: Tab) => {
    setTab(id);
    history.replaceState(null, "", `${location.pathname}${location.search}#${id}`);
  }, []);

  useEffect(() => {
    const onHash = () => setTab(fromHash());
    addEventListener("hashchange", onHash);
    const onKey = (e: KeyboardEvent) => {
      // Ctrl+K searches from any page.
      if (e.key.toLowerCase() === "k" && (e.ctrlKey || e.metaKey) && !e.altKey) { e.preventDefault(); go("explorer"); setSearchSignal(Date.now()); return; }
      if (!e.altKey || e.ctrlKey || e.metaKey) return;
      const i = Number(e.key) - 1;
      if (i >= 0 && i < Math.min(9, tabs.length)) { e.preventDefault(); go(tabs[i].id); }
    };
    addEventListener("keydown", onKey);
    return () => { removeEventListener("hashchange", onHash); removeEventListener("keydown", onKey); };
  }, [go]);

  useEffect(() => { if (hello) setUnsaved(hello.unsaved); }, [hello]);
  const loadCounts = useCallback(() => {
    t.request<TargetList>("targets.list").then((r) => { setUnsaved(r.unsaved); setProblems(r.targets.filter((x) => x.status === "broken" || x.status === "pending").length); }).catch(() => {});
    t.request<{ features: unknown[] }>("features.list").then((r) => setFeatCount(r.features.length)).catch(() => {});
  }, [t]);
  useLoad(loadCounts, [loadCounts]);
  useEvent<{ unsaved: boolean }>("targets", (d) => { setUnsaved(d.unsaved); loadCounts(); });
  useEvent("features", loadCounts);

  const save = async () => {
    try {
      const r = await t.request<{ path: string }>("targets.save");
      setUnsaved(false);
      toast("success", "Saved mod_offsets.json", `${r.path}. The old copy is kept as .bak.`);
    } catch (e) {
      toast("error", "Could not save", e instanceof Error ? e.message : String(e));
    }
  };

  if (conn === "denied") {
    return (
      <Screen icon="lock" title="This link is out of date">
        The dashboard was restarted with a new key. Open it again from the game with <Kbd>{settings?.keyDashboard ?? "Ctrl+F8"}</Kbd>.
      </Screen>
    );
  }
  if (!hello) {
    return conn === "closed" ? (
      <Screen icon="off" title="Can not reach the game">
        The game may have closed, or the dashboard stopped after being idle. Press <Kbd>Ctrl+F8</Kbd> in game to start it again. This page keeps trying.
      </Screen>
    ) : (
      <Screen icon="wifi" title="Connecting to the game">Waiting for the mod to answer...</Screen>
    );
  }

  const theme = settings?.theme ?? "dark";
  const game = hello.game?.display ?? hello.exe;
  const page = (
    <>
      {tab === "home" && <Home go={(id) => go(id as Tab)} featCount={featCount} problems={problems} />}
      {tab === "discover" && <Discover openInExplorer={openInExplorer} go={(id) => go(id as Tab)} />}
      {tab === "scanner" && <Scanner limit={limit} onAll={() => setLimit(null)} openInExplorer={openInExplorer} />}
      {tab === "explorer" && <Explorer initial={jump} searchSignal={searchSignal} onUsed={used} onFindValue={findValue} />}
      {tab === "features" && <Features goExplorer={() => go("discover")} />}
      {tab === "menu" && <MenuBuilder goFeatures={() => go("discover")} />}
      {tab === "health" && <Health onSave={save} unsaved={unsaved} />}
      {tab === "dump" && <Dumper />}
      {tab === "diff" && <PatchDiff />}
      {tab === "credits" && <Credits />}
    </>
  );

  return (
    <div className="shell">
      <nav className="rail" aria-label="Sections">
        <div className="brand">
          <div className="wordmark">Seer</div>
          <div className="brand-sub">Game modding, made plain</div>
        </div>
        {tabs.map((x, i) => (
          <div key={x.id} className="nav-item">
          {(i === 0 || tabs[i - 1].group !== x.group) && <div className="nav-group">{x.group}</div>}
          <Tip side="right" content={<>{x.tip}{i < 9 && <> <kbd>Alt+{i + 1}</kbd></>}</>}>
            <button className="nav-btn" aria-current={tab === x.id ? "page" : undefined} onClick={() => go(x.id)}>
              <Icon name={x.icon} size={17} />
              {x.label}
              {x.id === "health" && problems > 0 && <span className="nav-count alert">{problems}</span>}
              {x.id === "features" && featCount > 0 && <span className="nav-count">{featCount}</span>}
            </button>
          </Tip>
          </div>
        ))}
        <div className="rail-foot">
          <Tip side="right" content={hello.mock ? "Demo data from the built-in mock game. Open the dashboard from a game to go live." : "Connected to the running game"}>
            <span className={`badge ${hello.mock ? "pending" : "ok live"}`} tabIndex={0} style={{ alignSelf: "flex-start" }}><span className="dot" />{hello.mock ? "Mock" : "Live"}</span>
          </Tip>
          <span>SDK {hello.sdk} / {hello.hooks}</span>
          <button className="val-link" style={{ fontFamily: "inherit", fontSize: 12, padding: 0, textAlign: "left" }} onClick={() => go("credits")}>by loathe</button>
        </div>
      </nav>
      <header className="topbar">
        <Tip side="bottom" content={<>{game}<br /><span className="mono">{hello.exe} / {hello.build} / {hello.arch} / pid {hello.pid}</span></>}>
          <div className="grow" style={{ minWidth: 0 }} tabIndex={0}>
            <div className="game-title ellipsis">{game}</div>
            <div className="game-meta ellipsis mono">{hello.exe} / {hello.build} / {hello.arch} / pid {hello.pid}</div>
          </div>
        </Tip>
        <select className="select sm mobile-nav" value={tab} onChange={(e) => go(e.target.value as Tab)} aria-label="Section">
          {[...new Set(tabs.map((x) => x.group))].map((g) => (
            <optgroup key={g} label={g}>{tabs.filter((x) => x.group === g).map((x) => <option key={x.id} value={x.id}>{x.label}</option>)}</optgroup>
          ))}
        </select>
        <Tip content={<>Search the whole game for a word <kbd>Ctrl K</kbd></>}>
          <button className="btn topbar-search" aria-label="Search the game" onClick={() => { go("explorer"); setSearchSignal(Date.now()); }}>
            <Icon name="search" size={15} /><span>Search</span>
          </button>
        </Tip>
        {conn !== "open" && <Tip content="Lost the connection. Retrying on its own."><span className="badge broken" tabIndex={0}><span className="dot" />Reconnecting</span></Tip>}
        <Tip content={theme === "dark" ? "Light mode" : "Dark mode"}>
          <button className="btn ghost icon" aria-label={theme === "dark" ? "Switch to light mode" : "Switch to dark mode"} onClick={() => setSettings({ theme: theme === "dark" ? "light" : "dark" }).catch(() => {})}>
            <Icon name={theme === "dark" ? "sun" : "moon"} size={17} />
          </button>
        </Tip>
        <Tip content="Accent color, in-game text and info">
          <button className="btn ghost icon" aria-label="Settings" onClick={() => setSettingsOpen(true)}><Icon name="settings" size={17} /></button>
        </Tip>
        <Tip content="Read everything again from the game">
          <button className="btn ghost icon" aria-label="Refresh" onClick={refreshAll}><Icon name="refresh" size={16} /></button>
        </Tip>
      </header>
      <main className="main">
        {conn !== "open" && (
          <div className="banner error" role="alert">
            <Icon name="off" size={16} />
            <span className="grow">Not connected to the game, so changes are not being sent. This page keeps trying. If the game is still running, press <Kbd>{settings?.keyDashboard ?? "Ctrl+F8"}</Kbd> in game to open the dashboard again.</span>
          </div>
        )}
        {unsaved && (
          <div className="banner" role="status">
            <Icon name="alert" size={16} />
            <span className="grow">Repairs and pins are live for this session only. Press <strong>Save</strong> to keep them in mod_offsets.json, or they are lost when the game closes.</span>
            <button className="btn sm primary" onClick={save}><Icon name="save" size={13} /> Save</button>
          </div>
        )}
        {page}
      </main>
      <SettingsDialog open={settingsOpen} onClose={() => setSettingsOpen(false)} />
    </div>
  );
}
