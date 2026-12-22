// Export: the game's DLL with this menu and its features packed inside, for players.
// The runtime builds the file at /export; this dialog explains it and saves it.
import { useEffect, useRef, useState } from "react";
import { useStore } from "../lib/store";
import { Dialog } from "../ui/Dialog";
import { Icon } from "../ui/Icon";
import { download, Kbd } from "../ui/controls";
import { useToast } from "../ui/Toast";

interface ExportInfo { file: string; game: string; exe: string; features: number; title: string; hotkey: string; renderer: string; credit: string }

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

export function ExportDialog({ open, dirty, onSave, onClose }: { open: boolean; dirty: boolean; onSave: () => Promise<boolean>; onClose: () => void }) {
  const { t } = useStore();
  const toast = useToast();
  const [info, setInfo] = useState<ExportInfo | null>(null);
  const [busy, setBusy] = useState(false);
  const running = useRef(false);   // the button only turns off at the next render

  useEffect(() => {
    if (!open) return;
    setInfo(null);
    t.request<ExportInfo>("export.info").then(setInfo).catch((e) => toast("error", "Could not prepare the export", e instanceof Error ? e.message : String(e)));
  }, [open, t, toast]);

  async function run() {
    if (!info || running.current) return;
    running.current = true;
    setBusy(true);
    try {
      if (dirty && !(await onSave())) return;
      const picker = (window as unknown as { showSaveFilePicker?: SavePicker }).showSaveFilePicker;
      if (picker) {
        // Ask where first: the browser only shows the save dialog right after a click.
        let handle;
        try {
          handle = await picker({ suggestedName: info.file, types: [{ description: "Game DLL", accept: { "application/octet-stream": [".dll"] } }] });
        } catch {
          return;  // cancelled
        }
        const blob = await fetchExport();
        const w = await handle.createWritable();
        await w.write(blob);
        await w.close();
        toast("success", `Saved ${handle.name}`, `Put it next to ${info.exe}. Keep the name ${info.file}.`);
      } else {
        // Browsers without a save dialog download it to the usual downloads folder.
        download(info.file, await fetchExport(), "application/octet-stream");
        toast("success", `Downloading ${info.file}`, `It goes to your downloads folder. Put it next to ${info.exe}.`);
      }
      onClose();
    } catch (e) {
      toast("error", "Could not export", e instanceof Error ? e.message : String(e));
    } finally {
      running.current = false;
      setBusy(false);
    }
  }

  const none = info?.features === 0;
  return (
    <Dialog
      open={open}
      onClose={onClose}
      title={<span className="row"><Icon name="download" size={18} /> Export as a standalone mod</span>}
      footer={
        <>
          <button className="btn" onClick={onClose}>Cancel</button>
          <button className="btn primary" disabled={!info || busy || none} onClick={run}>
            <Icon name="download" size={14} /> {dirty ? "Save and export" : "Export"} {info?.file ?? ""}
          </button>
        </>
      }
    >
      {!info ? (
        <p className="muted" style={{ margin: 0 }}>Getting the menu ready...</p>
      ) : (
        <>
          <div className="export-sum">
            <div><span className="muted">Menu</span><strong>{info.title}</strong></div>
            <div><span className="muted">Features</span><strong>{info.features}</strong></div>
            <div><span className="muted">Game</span><strong>{info.game || info.exe}</strong></div>
            <div><span className="muted">File</span><strong className="mono">{info.file}</strong></div>
          </div>
          {none && <div className="banner-inline risk" role="note"><Icon name="alert" size={15} /><span>Make at least one feature first. An empty menu has nothing to export.</span></div>}
          <ul className="export-list">
            <li>One file with your menu and features inside. Players drop it next to <span className="mono">{info.exe}</span> and press <Kbd>{info.hotkey}</Kbd> in game.</li>
            <li>It only runs in <span className="mono">{info.exe}</span>. Any other program just loads the normal Windows {info.file}.</li>
            <li>No web dashboard, no Explorer and no editing. Players can turn features on and off, change values and set hotkeys. Their choices are kept in <span className="mono">seer_player.json</span>.</li>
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
