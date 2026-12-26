// Home: what game this is, what Seer found by itself, and where to start.
import { useEffect, useState, type ReactNode } from "react";
import type { GameHistory, GameInfo, Hint, MenuStatus, TargetList } from "../protocol";
import { useEvent, useRequest, useStore } from "../lib/store";
import { Icon } from "../ui/Icon";
import { Kbd, Switch } from "../ui/controls";
import { Dialog } from "../ui/Dialog";
import { useToast } from "../ui/Toast";
import { Term } from "../ui/Term";
import { Tip } from "../ui/Tooltip";

export type Go = (tab: string) => void;

function Fact({ label, value, tip }: { label: string; value: ReactNode; tip?: string }) {
  const body = (
    <div className="fact" tabIndex={tip ? 0 : undefined}>
      <span className="fact-label">{label}</span>
      <span className="fact-value">{value || <span className="faint">Unknown</span>}</span>
    </div>
  );
  return tip ? <Tip content={tip}>{body}</Tip> : body;
}

function Action({ icon, title, text, onClick, primary }: { icon: string; title: string; text: string; onClick: () => void; primary?: boolean }) {
  return (
    <button className={`action-card ${primary ? "primary" : ""}`} onClick={onClick}>
      <span className="action-icon"><Icon name={icon} size={20} /></span>
      <span className="action-title">{title}</span>
      <span className="action-text">{text}</span>
    </button>
  );
}

function Step({ n, done, title, children, action }: { n: number; done: boolean; title: string; children: ReactNode; action?: ReactNode }) {
  return (
    <li className={`step ${done ? "done" : ""}`}>
      <span className="step-n" aria-hidden="true">{done ? <Icon name="check" size={14} /> : n}</span>
      <div className="grow">
        <div className="step-title">{title}{done && <span className="sr-only"> (done)</span>}</div>
        <div className="muted">{children}</div>
      </div>
      {action}
    </li>
  );
}

// What Seer remembers about this game from earlier launches.
export function HistoryNote({ history: h, game, engine, offsets, onOffsets, onForget, onDump }: {
  history: GameHistory; game: string; engine: string; offsets: { total: number; moved: number; broken: number }; onOffsets: () => void; onForget: () => void; onDump: () => void;
}) {
  const first = new Date(h.firstSeen).toLocaleDateString("en-US", { month: "long", day: "numeric", year: "numeric" });
  const files = h.changes.filter((c) => c.what === "file").map((c) => c.label);
  const lines = h.changes.filter((c) => c.what !== "file").map((c) => `${c.label} ${[c.from, c.to].filter(Boolean).join(" to ")}.`);
  if (files.length) lines.push(`Game code changed: ${files.slice(0, 5).join(", ")}${files.length > 5 ? ` and ${files.length - 5} more` : ""}.`);
  const { total, moved, broken } = offsets;
  return (
    <section className="card history-card" aria-label="What Seer remembers about this game">
      <div className="card-body col" style={{ gap: 6 }} role="status">
        {h.state === "waiting" && <div>Checking whether Seer has seen this game before...</div>}
        {h.state === "new" && <div>New game. Seer will remember it from now on.</div>}
        {(h.state === "same" || h.state === "changed") && <div>Seer has seen this game before. {game}, {engine}, first seen {first}, {h.launches} {h.launches === 1 ? "launch" : "launches"}.</div>}
        {h.state === "same" && <div className="muted">Nothing changed since last time.</div>}
        {h.state === "changed" && (
          <>
            <strong>The game was updated since last time.</strong>
            {lines.map((l) => <div key={l}>{l}</div>)}
            <div>To see which classes and fields changed, <button className="link" onClick={onDump}>dump the game in the Dumper</button>.</div>
            {total > 0 && (
              <div>
                {moved} of {total} saved offsets moved and were repaired.{broken > 0 && ` ${broken} ${broken === 1 ? "needs" : "need"} a look.`}{" "}
                <button className="link" onClick={onOffsets}>Open Offsets &amp; Log</button>
              </div>
            )}
          </>
        )}
        {h.state !== "waiting" && <button className="btn sm ghost" style={{ alignSelf: "flex-start" }} onClick={onForget}>Forget this game</button>}
      </div>
    </section>
  );
}

export function Home({ go, featCount, problems }: { go: Go; featCount: number; problems: number }) {
  const { settings, setSettings, hello, t } = useStore();
  const info = useRequest<GameInfo>("game.info", {});
  const menu = useRequest<{ status: MenuStatus; hint: Hint }>("menu.status", {});
  const targets = useRequest<TargetList>("targets.list", {});
  useEvent("menu", () => menu.reload());
  const g = info.data;
  const traced = g?.trace_crash ?? [];
  const toast = useToast();
  const [forgetting, setForgetting] = useState(false);
  const forget = async () => {
    setForgetting(false);
    try {
      await t.request("game.forget");
      toast("success", "Forgotten", "Seer deleted what it remembered about this game.");
      info.reload();
    } catch (e) {
      toast("error", "Could not forget this game", e instanceof Error ? e.message : String(e));
    }
  };
  const saved = targets.data?.targets ?? [];
  // The game's own version and graphics API come from inside the game once it has loaded. Ask again until then.
  const settled = !!g && g.graphicsConfirmed && !!g.version && g.history?.state !== "waiting";
  useEffect(() => {
    if (settled) return;
    const id = setInterval(() => info.reload(), 4000);
    return () => clearInterval(id);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [settled]);
  const st = menu.data?.status;
  const hint = menu.data?.hint;
  const hasNames = (hello?.engines ?? []).some((e) => e.id !== "native");
  const anyFound = (targets.data?.targets.length ?? 0) > 0;

  return (
    <div className="page">
      {traced.length > 0 && (
        <div className="banner-inline risk" role="alert" style={{ marginBottom: 14 }}>
          <Icon name="alert" size={15} />
          <span>The game closed while Seer was watching these functions: <span className="mono">{traced.join(", ")}</span>. One of them may be why. Try again with fewer, or leave that one out.</span>
        </div>
      )}
      <div className="page-head">
        <div className="grow">
          <h1>Start here</h1>
          <p>Seer looks inside the running game so you can find values, change them, and turn them into features for your mod menu.</p>
        </div>
      </div>

      {g && g.anticheat?.length > 0 && (
        <div className="banner-inline" role="note" style={{ marginBottom: 14 }}>
          This game comes with {g.anticheat.join(" and ")}, which watches for cheating. Playing online with Seer can get your account banned.
          It is your choice: Seer does not block anything and never touches the anti-cheat.
        </div>
      )}

      {g?.history && (
        <HistoryNote
          history={g.history} game={g.product || g.display} engine={g.engineName}
          offsets={{ total: saved.length, moved: saved.filter((x) => x.status === "healed").length, broken: problems }}
          onOffsets={() => go("health")} onDump={() => go("dump")} onForget={() => setForgetting(true)}
        />
      )}
      <Dialog
        open={forgetting}
        onClose={() => setForgetting(false)}
        title="Forget this game?"
        footer={<><button className="btn" onClick={() => setForgetting(false)}>Cancel</button><button className="btn primary" onClick={forget}>Forget this game</button></>}
      >
        <p>Seer will delete what it remembers about this game and treat it as new. Your saved features and offsets stay.</p>
      </Dialog>

      <section className="card game-card" aria-labelledby="game-h">
        <div className="card-body">
          <div className="row" style={{ alignItems: "flex-start", gap: 14 }}>
            <div className="game-icon" aria-hidden="true"><Icon name="target" size={22} /></div>
            <div className="grow" style={{ minWidth: 0 }}>
              <h2 id="game-h" className="game-name">{g?.product || g?.display || hello?.game?.display || hello?.exe}</h2>
              <div className="muted">
                {g ? (g.listed ? "This game has a profile in your mod." : "Seer did not know this game, so it worked everything out by itself.") : "Reading the game..."}
              </div>
            </div>
            {g && !g.listed && <span className="badge accent">Found by itself</span>}
          </div>
          <div className="facts">
            <Fact label="Engine" value={g ? `${g.engineName}${g.engineVersion ? " " + g.engineVersion : ""}` : ""} tip="Worked out from the game's files. Unity, Unreal and Godot games show objects by name." />
            <Fact label="Code" value={g?.scripting || (g ? "Native code" : "")} tip="How the game's own code is built. C# games are the easiest to explore." />
            <Fact label="Graphics" value={g ? `${g.graphicsName}${g.graphics && !g.graphicsConfirmed ? " (guess)" : ""}` : ""}
              tip={g?.graphicsConfirmed ? "Confirmed by the game. Decides which in-game menu can be drawn." : "A guess from the files the game loaded. Confirmed once the game has started drawing."} />
            <Fact label="Game version" value={g?.version || (g ? <span className="faint">Not found yet</span> : "")}
              tip={g?.version ? `Read from ${g.versionFrom || "the game"}. Seer re-checks your offsets when the game build changes.` : "Many games only report their version once the main menu has loaded."} />
            <Fact label="Exe" value={g ? <span className="mono">{g.exe} ({g.arch})</span> : ""} tip={g ? `Build ${g.build}` : undefined} />
            <Fact label="Made by" value={g?.company || (g ? <span className="faint">Not listed</span> : "")} />
          </div>
        </div>
      </section>

      <h2 className="section-title">What do you want to do?</h2>
      <div className="action-grid">
        {hasNames && <Action primary icon="bolt" title="Find common cheats" text="Seer looks for health, money, speed and debug switches by name." onClick={() => go("discover")} />}
        <Action primary={!hasNames} icon="scan" title="Find a value you can see" text="Type a number from the screen, like your gold, then narrow it down." onClick={() => go("scanner")} />
        <Action icon="explorer" title="Browse the game" text="Look through every object and class, or search for a word." onClick={() => go("explorer")} />
        <Action icon="layers" title="Build an in-game menu" text="Put your features in a menu and send it to the game." onClick={() => go("menu")} />
        <Action icon="download" title="Dump the game" text="Write classes, offsets and strings to a dump folder for other tools." onClick={() => go("dump")} />
      </div>

      <div className="grid2" style={{ marginTop: 18 }}>
        <section className="card" aria-labelledby="how-h">
          <div className="card-head"><h3 id="how-h">How it works</h3></div>
          <ol className="steps">
            <Step n={1} done={featCount > 0} title="Find a value">
              Use <button className="link" onClick={() => go(hasNames ? "discover" : "scanner")}>{hasNames ? "Find common cheats" : "Find a value"}</button>, or search in the Explorer.
            </Step>
            <Step n={2} done={featCount > 0} title="Try it">Change the number in the dashboard and check the game. Nothing is saved until you say so.</Step>
            <Step n={3} done={featCount > 0} title="Save it as a feature">
              A <Term k="feature" /> can <Term k="freeze">freeze</Term>, set or scale the value, with a hotkey.
            </Step>
            <Step n={4} done={!!st?.enabled} title="Put it in your menu" action={<button className="btn sm" onClick={() => go("menu")}>Menu Builder</button>}>
              Arrange features, preview the menu, then send it to the game.
            </Step>
          </ol>
        </section>

        <section className="card" aria-labelledby="ingame-h">
          <div className="card-head"><h3 id="ingame-h">In the game</h3></div>
          <div className="card-body col" style={{ gap: 12 }}>
            <div className="row">
              <span className="grow">Open this dashboard from the game</span>
              <Kbd>{settings?.keyDashboard ?? "Ctrl+F8"}</Kbd>
            </div>
            <div className="row">
              <span className="grow">
                Status text in the game's top left
                <span className="muted block">{hint?.text ?? "Ctrl+F8 opens the web dashboard - Ready"}. <Kbd>{settings?.keyHint ?? "Ctrl+F7"}</Kbd> also hides it.</span>
              </span>
              <Switch checked={settings?.hint ?? true} onChange={(v) => setSettings({ hint: v }).catch(() => {})} label="Show the status text in game" />
            </div>
            <div className="row">
              <span className="grow">
                In-game menu
                <span className="muted block">
                  {st ? (st.available ? `${st.rendererName}. ${st.enabled ? `${st.hotkey} shows it.` : "Not sent yet."}` : `Not possible here: ${st.reason}.`) : "Checking..."}
                </span>
              </span>
              <span className={`badge ${st?.available ? "ok" : "pending"}`}><span className="dot" />{st?.available ? "Can draw" : "Pop-out only"}</span>
            </div>
            {problems > 0 && (
              <div className="row banner-inline">
                <Icon name="alert" size={15} />
                <span className="grow">{problems} saved {problems === 1 ? "offset needs" : "offsets need"} a look after a game update.</span>
                <Tip content="Open Offsets & Log to see what moved"><button className="btn sm" onClick={() => go("health")}>Check</button></Tip>
              </div>
            )}
            {!anyFound && !problems && <div className="faint">No saved offsets yet. That is normal for a new game.</div>}
          </div>
        </section>
      </div>
    </div>
  );
}
