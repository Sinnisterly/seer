// Share: for players, the game's DLL with this menu and its features packed inside
// (the runtime builds it at /export); for menu makers, a menu file to open in Seer.
import { useEffect, useRef, useState } from "react";
import type { MenuLayout, MenuPack } from "../protocol";
import { MAX_PACK, menuFileName } from "../lib/menuShare";
import { useStore } from "../lib/store";
import { encodeWire } from "../lib/num";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";
import { download, Kbd } from "../ui/controls";
import { useToast } from "../ui/Toast";

interface ExportInfo { leftOut?: string[]; file: string; game: string; exe: string; features: number; title: string; hotkey: string; renderer: string; credit: string }

type SavePicker = (o: { suggestedName: string; types?: { description: string; accept: Record<string, string[]> }[] }) => Promise<{
  name: string;
  createWritable: () => Promise<{ write: (b: Blob) => Promise<void>; close: () => Promise<void> }>;
}>;

const exportUrl = () => {
  const u = new URL("/export", location.href);
  u.searchParams.set("t", new URL(location.href).searchParams.get("t") ?? "");
  return u.toString();
};

export async function fetchExport(): Promise<Blob> {
  const r = await fetch(exportUrl(), { cache: "no-store" });
  if (!r.ok) throw new Error((await r.text()) || `the game answered ${r.status}`);
  const blob = await r.blob();
  // A dev server answers any address with its page. Only a DLL (MZ header) is saved.
  if ((await blob.slice(0, 2).text()) !== "MZ") throw new Error("That was not a DLL. Export from the dashboard that the game opens.");
  return blob;
}

// Asks where to save first, since the browser only shows that dialog right after a click.
// Gives the saved name, or null if the player cancelled. Without a save dialog it downloads.
async function saveAs(name: string, type: { description: string; accept: Record<string, string[]> }, make: () => Promise<Blob>) {
  const picker = (window as unknown as { showSaveFilePicker?: SavePicker }).showSaveFilePicker;
  if (!picker) {
    download(name, await make(), "application/octet-stream");
    return { name, downloaded: true };
  }
  let handle;
  try {
    handle = await picker({ suggestedName: name, types: [type] });
  } catch {
    return null;  // cancelled
  }
  const blob = await make();
  const w = await handle.createWritable();
  await w.write(blob);
  await w.close();
  return { name: handle.name, downloaded: false };
}

interface Props {
  open: boolean; dirty: boolean; layout: MenuLayout; onSave: () => Promise<boolean>;
  onShared: (by: string, note: string) => void; onClose: () => void;
}

export function ShareDialog({ open, dirty, layout, onSave, onShared, onClose }: Props) {
  const { t } = useStore();
  const toast = useToast();
  const [info, setInfo] = useState<ExportInfo | null>(null);
  const [busy, setBusy] = useState(false);
  const running = useRef(false);   // the button only turns off at the next render
  const [kind, setKind] = useState<"players" | "makers">("players");
  const [by, setBy] = useState("");
  const [note, setNote] = useState("");

  useEffect(() => {
    if (!open) return;
    setInfo(null);
    setBy(layout.by ?? "");
    setNote(layout.note ?? "");
    t.request<ExportInfo>("export.info").then(setInfo).catch((e) => toast("error", "Could not prepare the export", e instanceof Error ? e.message : String(e)));
    // Only when it opens: saving while it is open must not wipe what is being typed.
  }, [open, t, toast]);

  const exportDll = async (dll: ExportInfo) => {
    const saved = await saveAs(dll.file, { description: "Game DLL", accept: { "application/octet-stream": [".dll"] } }, fetchExport);
    if (!saved) return false;
    if (saved.downloaded) toast("success", `Downloading ${dll.file}`, `It goes to your downloads folder. Put it next to ${dll.exe}.`);
    else toast("success", `Saved ${saved.name}`, `Put it next to ${dll.exe}. Keep the name ${dll.file}.`);
    return true;
  };

  const menuFile = async () => {
    const saved = await saveAs(menuFileName(layout.title), { description: "Seer menu", accept: { "application/json": [".seermenu"] } }, async () => {
      const r = await t.request<{ pack: MenuPack; files: string[] }>("share.get", { by: by.trim(), note: note.trim() });
      onShared(by.trim(), note.trim());
      const files: [string, string][] = [];
      for (const name of r.files) {
        try { files.push([name, (await t.request<{ data: string }>("menu.file.get", { name })).data]); }
        catch { toast("warn", "A file was left out", `${name} is not saved here anymore.`); }
      }
      const blob = new Blob([encodeWire({ ...r.pack, files: Object.fromEntries(files) })], { type: "application/json" });
      if (blob.size > MAX_PACK) throw new Error("The menu is over 32 MB, mostly pictures and fonts. Use smaller ones.");
      return blob;
    });
    if (!saved) return false;
    toast("success", saved.downloaded ? `Downloading ${saved.name}` : `Saved ${saved.name}`, "Send that file to another menu maker. They press Open a menu in Menu Builder.");
    return true;
  };

  async function run() {
    if (running.current) return;
    running.current = true;
    setBusy(true);
    try {
      if (dirty && !(await onSave())) return;
      if (kind === "makers" ? await menuFile() : info && await exportDll(info)) onClose();
    } catch (e) {
      toast("error", kind === "makers" ? "Could not save the menu file" : "Could not export", e instanceof Error ? e.message : String(e));
    } finally {
      running.current = false;
      setBusy(false);
    }
  }

  const none = info?.features === 0;
  const players = kind === "players";
  const choice = (value: typeof kind, title: string, about: string) => (
    <label className="choice-card">
      <input type="radio" name="share-kind" checked={kind === value} onChange={() => setKind(value)} />
      <span><strong>{title}</strong><span className="muted">{about}</span></span>
    </label>
  );
  return (
    <Dialog
      open={open}
      onClose={onClose}
      title={<span className="row"><Icon name="download" size={18} /> Share this menu</span>}
      footer={
        <>
          <button className="btn" onClick={onClose}>Cancel</button>
          <button className="btn primary" disabled={busy || (players && (!info || none))} onClick={run}>
            <Icon name="download" size={14} /> {players ? `${dirty ? "Save and export" : "Export"} ${info?.file ?? ""}` : dirty ? "Save and make the menu file" : "Save the menu file"}
          </button>
        </>
      }
    >
      <fieldset className="choice-cards">
        <legend className="sr-only">Who is it for?</legend>
        {choice("players", "For players", "A DLL that opens the menu in the game. They do not need Seer.")}
        {choice("makers", "For menu makers", "A menu file to open in Seer, use and change.")}
      </fieldset>
      {!!info?.leftOut?.length && (
        <div className="banner-inline risk" role="note">
          <Icon name="alert" size={15} />
          <span className="theirs">Left out: {info.leftOut.join(", ")}. {info.leftOut.length === 1 ? "It uses a memory address" : "They use memory addresses"} that only {info.leftOut.length === 1 ? "works" : "work"} on this PC until the game closes. To share {info.leftOut.length === 1 ? "it" : "them"}, find the value in the Explorer and make the feature there.</span>
        </div>
      )}
      {!players ? (
        <>
          <label className="field"><span>Your name (optional)</span><input className="input" value={by} maxLength={40} onChange={(e) => setBy(e.target.value)} /></label>
          <label className="field"><span>Note (optional)</span><textarea className="input" rows={3} value={note} maxLength={300} placeholder="What the menu does, or how to use it" onChange={(e) => setNote(e.target.value)} /></label>
          <ul className="export-list">
            <li>You get one file, <span className="mono theirs">{menuFileName(layout.title)}</span>, with your pages, look, pictures, fonts and the features on your pages.</li>
            <li>Names of people are not checked. Anyone can type any name.</li>
            <li>The file holds no choices, folders or account names from this PC.</li>
          </ul>
        </>
      ) : !info ? (
        <p className="muted" style={{ margin: 0 }}>Getting the menu ready...</p>
      ) : (
        <>
          <div className="export-sum">
            <div><span className="muted">Menu</span><strong>{info.title}</strong></div>
            <div><span className="muted">Features</span><strong>{info.features}</strong></div>
            <div><span className="muted">Game</span><strong>{info.game || info.exe}</strong></div>
            <div><span className="muted">File</span><strong className="mono">{info.file}</strong></div>
          </div>
          {none && <div className="banner-inline risk" role="note"><Icon name="alert" size={15} /><span>{info.leftOut?.length ? "None of your features would work on another PC, so there is nothing to export." : "Make at least one feature first. An empty menu has nothing to export."}</span></div>}
          <ul className="export-list">
            <li>One file with your menu and features inside. Players drop it next to <span className="mono">{info.exe}</span> and press <Kbd>{info.hotkey}</Kbd> in game.</li>
            <li>It only runs in <span className="mono">{info.exe}</span>. Any other program just loads the normal Windows {info.file}.</li>
            <li>No web dashboard, no Explorer and no editing. Players can turn features on and off, change values and set hotkeys. Their choices are kept in <span className="mono">seer_player.json</span>.</li>
            <li>Another menu maker can open the DLL in Seer and build on the menu inside.</li>
            <li>The menu and its status text say <em>{info.credit}</em>.</li>
            <li>Keep the file name <span className="mono">{info.file}</span>: the game loads it by that name.</li>
          </ul>
          <p className="muted">Seer is <a href="https://github.com/Sinnisterly/Seer/blob/main/LICENSE" target="_blank" rel="noreferrer">GPL-3.0</a>. If you share the exported DLL, offer its source under the GPL too and include the third-party notices.</p>
          <div className="banner-inline risk" role="note">
            <Icon name="alert" size={15} />
            <span>Features that use a class and member keep working after game updates. Ones that use a memory address may stop working until you export again. Changing game values can crash the game or break a save, so tell players to keep backups, and only share mods where the game allows them.</span>
          </div>
        </>
      )}
    </Dialog>
  );
}
