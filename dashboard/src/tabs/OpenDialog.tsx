// Open a menu: read someone's menu file or exported DLL, show what is in it, and
// only change anything after the player says so.
import { useEffect, useRef, useState } from "react";
import type { FeatureView, MenuLayout, MenuPack, OpenCheck, OpenMode, OpenResult } from "../protocol";
import { packScripts } from "../lib/scripts";
import { count, fromBase64, kindWords, openedIds, packFileNames, plainBuild, planFiles, readPack, readyText, reviewState } from "../lib/menuShare";
import { sendFile } from "../lib/menuFiles";
import { useStore } from "../lib/store";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";

interface Props {
  file: File | null; dirty: boolean; tabs: MenuLayout["tabs"];
  onSave: () => Promise<boolean>; onOpened: (r: OpenResult, mode: OpenMode) => void; onClose: () => void;
}
interface Review { pack: MenuPack; files: Record<string, string>; check: OpenCheck }

const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));
// Text a stranger wrote: plain, wrapped, and kept from reordering the words around it.
const Theirs = ({ children }: { children: string }) => <bdi className="theirs">{children}</bdi>;

export function OpenDialog({ file, dirty, tabs, onSave, onOpened, onClose }: Props) {
  const { t } = useStore();
  const [review, setReview] = useState<Review | null>(null);
  const [error, setError] = useState("");
  const [mode, setMode] = useState<OpenMode>("add");
  const [lookChoice, setLookChoice] = useState<boolean | null>(null);   // null: whatever suits the mode
  const [done, setDone] = useState<{ result: OpenResult; ids: string[] } | null>(null);
  const [ready, setReady] = useState<number | null>(null);
  const [busy, setBusy] = useState(false);
  const running = useRef(false);
  const latest = useRef(file);
  latest.current = file;
  const pages = useRef(tabs);
  pages.current = tabs;

  useEffect(() => {
    if (!file) return;
    let stale = false;
    setReview(null); setError(""); setDone(null); setReady(null); setLookChoice(null);
    (async () => {
      const read = await readPack(file);
      const check = await t.request<OpenCheck>("menu.open.check", { pack: read.pack });
      if (stale) return;
      setMode(reviewState(check, pages.current).mode);
      setReview({ ...read, check });
    })().catch((e) => { if (!stale) setError(errText(e)); });
    return () => { stale = true; };
  }, [file, t]);

  // A moment after opening, so the game has had time to look for what the features change.
  useEffect(() => {
    if (!done?.ids.length) return;
    const id = setTimeout(() => {
      t.request<{ features: FeatureView[] }>("features.list").then((r) => setReady(r.features.filter((f) => done.ids.includes(f.id) && f.available).length)).catch(() => {});
    }, 1500);
    return () => clearTimeout(id);
  }, [done, t]);

  const state = review && reviewState(review.check, tabs);
  const look = !!review?.check.hasLook && (mode === "look" || (lookChoice ?? mode === "replace"));

  async function run() {
    if (!review || running.current) return;
    running.current = true;
    setBusy(true);
    const added: string[] = [];
    let opened = false;
    try {
      if (dirty && !(await onSave())) return;
      const saved = await t.request<{ files: { name: string }[] }>("menu.files");
      const plan = await planFiles(packFileNames(review.pack, look, mode !== "look"), review.files, saved.files.map((f) => f.name),
        async (name) => (await t.request<{ data: string }>("menu.file.get", { name })).data);
      const uploads = plan.upload.map((u) => ({ name: u.name, bytes: fromBase64(u.data) }));
      for (const u of uploads) {
        added.push(u.name);
        await sendFile((op, args) => t.request(op, args), u.name, u.bytes);
      }
      const before = tabs.length;
      const result = await t.request<OpenResult>("menu.open", { pack: review.pack, mode, look, files: plan.map, added });
      opened = true;
      onOpened(result, mode);
      if (latest.current === file) setDone({ result, ids: openedIds(result, mode, before) });
    } catch (e) {
      if (!opened) for (const name of added) await t.request("menu.file.remove", { name }).catch(() => {});
      if (latest.current === file) setError(errText(e));
    } finally {
      running.current = false;
      setBusy(false);
    }
  }

  const c = review?.check;
  const scripts = review && !state!.onlyLook ? c!.scripts ?? packScripts(review.pack.menu) : [];
  const files = review ? packFileNames(review.pack, !!c?.hasLook, !state?.onlyLook) : [];
  const usable = c?.features.filter((f) => !f.problem) ?? [];
  const confirmText = mode === "look" ? "Use its look" : mode === "replace" ? "Replace my menu" : "Add to my menu";

  return (
    <Dialog
      open={!!file}
      onClose={onClose}
      wide
      title={<span className="row"><Icon name="upload" size={18} /> {done ? "Menu opened" : "Open a menu"}</span>}
      footer={
        done || error || !review ? <button key="end" className="btn primary" autoFocus={!!done} onClick={onClose}>{done ? "Done" : "Close"}</button> : (
          <>
            <button className="btn" onClick={onClose}>Cancel</button>
            <button className="btn primary" disabled={busy || !state!.canOpen} onClick={run}>{dirty ? `Save mine, then ${confirmText.toLowerCase()}` : confirmText}</button>
          </>
        )
      }
    >
      {error ? (
        <div className="banner-inline risk theirs" role="alert"><Icon name="alert" size={15} /> <span>{error}</span></div>
      ) : done ? (
        <div role="status" className="open-result">
          {mode === "look" ? <p>Your menu now has its look. Nothing else changed.</p> : (
            <p>Added {count(done.result.ids.length, "feature")}{done.result.reused ? ` and reused ${done.result.reused} you already had` : ""}. New features start turned off.</p>
          )}
          {done.ids.length > 0 && <p>{ready === null ? "Checking how many work right now..." : readyText(ready, done.ids.length)}</p>}
          {done.result.clearedHotkeys.length > 0 && (
            <>
              <h3>Hotkeys cleared, because the key was already used</h3>
              <ul className="export-list">{done.result.clearedHotkeys.map((h, i) => <li key={i}><Theirs>{h.name}</Theirs> (was <Theirs>{h.hotkey}</Theirs>)</li>)}</ul>
            </>
          )}
          {done.result.skipped.length > 0 && (
            <>
              <h3>Left out</h3>
              <ul className="export-list">{done.result.skipped.map((s, i) => <li key={i}><Theirs>{s.name}</Theirs>: <Theirs>{s.why}</Theirs></li>)}</ul>
            </>
          )}
          <p className="muted">Press Send to game to show the change in game. Undo is at the top of Menu Builder.</p>
        </div>
      ) : !c ? (
        <p className="muted" style={{ margin: 0 }} role="status">Reading the file...</p>
      ) : (
        <>
          <dl className="open-about">
            <dt>Menu</dt><dd><strong><Theirs>{c.title || "Untitled menu"}</Theirs></strong></dd>
            <dt>Made by</dt><dd>{c.by ? <><Theirs>{c.by}</Theirs> <span className="muted">(not checked, anyone can type any name)</span></> : <span className="muted">No name given</span>}</dd>
            {c.note && <><dt>Note</dt><dd className="open-note"><Theirs>{c.note}</Theirs></dd></>}
            {c.from.length > 0 && <><dt>Based on</dt><dd>{c.from.map((f, i) => <div key={i}><Theirs>{f.title}</Theirs>{f.by && <> by <Theirs>{f.by}</Theirs></>}</div>)}</dd></>}
            <dt>Made for</dt><dd><Theirs>{c.game.display || "An unnamed game"}</Theirs>{plainBuild(c.game.build) && <> <span className="muted">version <Theirs>{plainBuild(c.game.build)}</Theirs></span></>}</dd>
            <dt>This game</dt><dd>{c.thisGame}{plainBuild(c.thisBuild) && <> <span className="muted">version {plainBuild(c.thisBuild)}</span></>}</dd>
          </dl>

          {state!.onlyLook ? (
            <div className="banner-inline risk" role="note"><Icon name="alert" size={15} /> <span>This menu was made for another game, so only its look can be used. Its features and pages stay out.{c.hasLook ? "" : " It has no look of its own, so there is nothing to open here."}</span></div>
          ) : !c.sameBuild && (
            <div className="banner-inline risk" role="note"><Icon name="alert" size={15} /> <span>It was made for a different version of this game. Some features may not work.</span></div>
          )}
          {state!.code && (
            <div className="banner-inline risk" role="note"><Icon name="alert" size={15} /> <span>Some of these features change the game's code or run its functions. Only open menus from people you trust.</span></div>
          )}
          {c.problems.map((p, i) => <div key={i} className="banner-inline risk theirs" role="note"><Icon name="alert" size={15} /> <span>{p}</span></div>)}

          {scripts.length > 0 && (
            <section className="share-scripts" aria-label="Scripts in this menu">
              <h3>{count(scripts.length, "script")}</h3>
              <p className="banner-inline risk" role="note"><Icon name="alert" size={15} /> <span>A script can call the game's functions. Seer blocks file, internet and program access, but it cannot promise a script is harmless. Read each one first. Scripts arrive turned off.</span></p>
              {scripts.map((x, i) => (
                <figure key={i}>
                  <figcaption className="theirs">{x.title}</figcaption>
                  <pre className="theirs" tabIndex={0}>{x.text}</pre>
                </figure>
              ))}
            </section>
          )}
          {!state!.onlyLook && (
            <>
              <h3>{count(c.features.length, "feature")}{usable.length < c.features.length && `, ${c.features.length - usable.length} cannot be opened`}</h3>
              <ul className="open-features">
                {c.features.map((f, i) => (
                  <li key={i}>
                    <div><Theirs>{f.name}</Theirs>{f.group && <span className="faint"> in <Theirs>{f.group}</Theirs></span>}</div>
                    <div className="row wrap">
                      <span className={`badge ${f.code ? "pending" : ""}`}>{kindWords(f.kind)}</span>
                      {f.have && <span className="badge ok">you already have it</span>}
                      {f.hotkey && !f.have && <span className="muted">Hotkey <Theirs>{f.hotkey}</Theirs>{f.hotkeyTaken ? ": already used here, so it will be cleared" : ""}</span>}
                    </div>
                    {f.problem && <div className="open-problem">Cannot be opened: <Theirs>{f.problem}</Theirs></div>}
                  </li>
                ))}
              </ul>
              <p style={{ margin: 0 }}><strong>Pages:</strong> {c.pages.length ? c.pages.map((p, i) => <span key={i}>{i > 0 && ", "}<Theirs>{p}</Theirs></span>) : "none"}</p>
            </>
          )}
          <p style={{ margin: 0 }}><strong>Pictures and fonts:</strong> {files.length ? files.map((n, i) => <span key={n}>{i > 0 && ", "}<Theirs>{n}</Theirs></span>) : "none"}</p>

          {!state!.onlyLook && (
            <>
              <fieldset className="choice-cards">
                <legend className="sr-only">What to do with it</legend>
                <label className="choice-card">
                  <input type="radio" name="open-mode" checked={mode === "add"} disabled={!!state!.addBlocked} onChange={() => setMode("add")} />
                  <span><strong>Add its pages to my menu</strong><span className="muted">{state!.addBlocked || "Your pages stay, and these come after them."}</span></span>
                </label>
                <label className="choice-card">
                  <input type="radio" name="open-mode" checked={mode === "replace"} onChange={() => setMode("replace")} />
                  <span><strong>Replace my menu</strong><span className="muted">Only the menu pages change. Your features stay in Features.</span></span>
                </label>
              </fieldset>
              {c.hasLook && <label className="item-check"><input type="checkbox" checked={look} onChange={(e) => setLookChoice(e.target.checked)} /> Use its look too (colors, layout, pictures and font)</label>}
            </>
          )}
          {dirty && <p className="muted" style={{ margin: 0 }}>You have changes that are not saved yet. They are saved first.</p>}
        </>
      )}
    </Dialog>
  );
}
