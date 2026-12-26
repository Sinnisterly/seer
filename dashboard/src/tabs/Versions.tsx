// Compare two saved versions of the game: what a game update added, removed,
// moved or changed, with the things your features use first.
import { useEffect, useRef, useState } from "react";
import type { DumpChange, GameVersion, VersionChanges, VersionCompare } from "../protocol";
import { useLoad, useStore } from "../lib/store";
import { Icon } from "../ui/Icon";
import { Empty } from "../ui/controls";

const PAGE = 100;
const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));
const num = (n: number) => n.toLocaleString("en-US");
export type What = "all" | "yours" | DumpChange["what"];
const whatText: Record<What, string> = { all: "All", yours: "Yours", added: "Added", removed: "Removed", moved: "Moved", changed: "Changed" };
const colour: Record<DumpChange["what"], string> = { added: "diff-added", removed: "diff-removed", moved: "diff-moved", changed: "diff-broken" };

export const versionName = (v: GameVersion) => `${v.label}${v.when ? `, ${new Date(v.when).toLocaleDateString("en-CA")}` : ""}${v.current ? " (current)" : ""}${v.damaged ? " (damaged)" : ""}`;

// Previous to current. Null when there are not two versions that can be read.
export function defaultPick(versions: GameVersion[]): { from: string; to: string } | null {
  const ok = versions.filter((v) => !v.damaged);
  if (ok.length < 2) return null;
  const to = ok.find((v) => v.current) ?? ok[0];
  // Newest first, so the one after "to" is the one before it in time.
  const from = ok[ok.indexOf(to) + 1] ?? ok.find((v) => v !== to)!;
  return { from: from.id, to: to.id };
}

export const changesArgs = (key: string, what: What, query: string, offset: number) =>
  ({ key, ...(what === "all" ? {} : { what }), ...(query.trim() ? { query: query.trim() } : {}), offset, limit: PAGE });

export function ChangeRows({ items }: { items: DumpChange[] }) {
  return (
    <ul className="version-list">
      {items.map((c, i) => (
        <li key={i}>
          <span className="mono">{c.member ? `${c.type}.${c.member}` : c.type}</span>
          <strong className={colour[c.what]}>{whatText[c.what]}</strong>
          {(c.from || c.to) && <span className="muted">{c.from && c.to ? `from ${c.from} to ${c.to}` : c.to ?? c.from}</span>}
          {c.yours && <span className="badge accent">Yours: {c.yours}</span>}
        </li>
      ))}
    </ul>
  );
}

function Results({ found }: { found: VersionCompare }) {
  const { t } = useStore();
  const [what, setWhat] = useState<What>("all");
  const [query, setQuery] = useState("");
  const [offset, setOffset] = useState(0);
  const [page, setPage] = useState<VersionChanges | null>(null);
  const [error, setError] = useState("");
  const [yours, setYours] = useState<number | null>(null);

  useEffect(() => {
    let alive = true;
    t.request<VersionChanges>("versions.changes", { key: found.key, what: "yours", offset: 0, limit: 1 })
      .then((r) => { if (alive) setYours(r.total); }).catch(() => {});
    return () => { alive = false; };
  }, [t, found]);
  useEffect(() => {
    let alive = true;
    const id = setTimeout(() => {
      t.request<VersionChanges>("versions.changes", changesArgs(found.key, what, query, offset))
        .then((r) => { if (alive) { setPage(r); setError(""); } })
        .catch((e) => { if (alive) { setPage(null); setError(errText(e)); } });
    }, 200);
    return () => { alive = false; clearTimeout(id); };
  }, [t, found, what, query, offset]);

  const counts: Record<What, number | null> = { all: found.total, yours, ...found.counts };
  if (found.total === 0) return <div className="card"><Empty icon="check" title="No changes">{`Nothing that Seer reads differs between ${found.since} and ${found.until}.`}</Empty></div>;
  return (
    <div className="card">
      <div className="card-head wrap">
        <h2 className="grow">{found.since} to {found.until}</h2>
        <div className="row wrap" style={{ gap: 6 }} role="group" aria-label="Show">
          {(Object.keys(whatText) as What[]).map((w) => (
            <button key={w} className={`chip ${what === w ? "on" : ""}`} aria-pressed={what === w} onClick={() => { setWhat(w); setOffset(0); }}>
              {what === w && <Icon name="check" size={11} />} {whatText[w]}{counts[w] === null ? "" : ` ${num(counts[w]!)}`}
            </button>
          ))}
        </div>
      </div>
      <div style={{ padding: "10px 14px" }}>
        <label className="search">
          <Icon name="search" size={14} />
          <span className="sr-only">Search the changes</span>
          <input className="input" placeholder="Search the changes: health, player..." value={query} onChange={(e) => { setQuery(e.target.value); setOffset(0); }} />
        </label>
      </div>
      {error ? <div role="alert"><Empty icon="alert" title="Could not read the changes">{error}</Empty></div> : !page ? <div className="skeleton" style={{ height: 120 }} /> : (
        <>
          {page.items.length === 0 ? (
            <Empty icon="search" title="Nothing here">{what === "yours" && !query.trim() ? "Nothing your features use changed." : "No change matches. Try another filter or word."}</Empty>
          ) : <ChangeRows items={page.items} />}
          <div className="row wrap" style={{ padding: "10px 14px" }}>
            <span className="faint grow" role="status">{page.total ? `Showing ${num(offset + 1)} to ${num(offset + page.items.length)} of ${num(page.total)}.` : "0 changes."}</span>
            {page.total > PAGE && (
              <>
                <button className="btn sm" disabled={offset === 0} onClick={() => setOffset(Math.max(0, offset - PAGE))}>Previous</button>
                <button className="btn sm" disabled={offset + PAGE >= page.total} onClick={() => setOffset(offset + PAGE)}>Next</button>
              </>
            )}
          </div>
        </>
      )}
    </div>
  );
}

export function VersionPickers({ versions, from, to, busy, onPick, onCompare }: {
  versions: GameVersion[]; from: string; to: string; busy: boolean; onPick: (p: { from: string; to: string }) => void; onCompare: () => void;
}) {
  const pick = (label: string, value: string, set: (id: string) => void) => (
    <label className="field" style={{ flex: "1 1 220px", minWidth: 0 }}>
      <span>{label}</span>
      <select className="select" value={value} onChange={(e) => set(e.target.value)}>
        {versions.map((v) => <option key={v.id} value={v.id} disabled={v.damaged}>{versionName(v)}</option>)}
      </select>
    </label>
  );
  const damaged = versions.filter((v) => v.damaged).length;
  return (
    <div className="card" style={{ padding: 14, marginBottom: 14 }}>
      <div className="row wrap" style={{ gap: 12, alignItems: "flex-end" }}>
        {pick("Older version", from, (id) => onPick({ from: id, to }))}
        {pick("Newer version", to, (id) => onPick({ from, to: id }))}
        <button className="btn primary" disabled={busy || from === to} onClick={onCompare}>{busy ? "Comparing..." : "Compare"}</button>
      </div>
      {from === to && <p className="faint" style={{ marginBottom: 0 }}>Pick two different versions.</p>}
      {damaged > 0 && <p className="faint" style={{ marginBottom: 0 }}>{damaged === 1 ? "One saved version is damaged and cannot be compared." : `${damaged} saved versions are damaged and cannot be compared.`}</p>}
    </div>
  );
}

export function NothingToCompare({ versions }: { versions: GameVersion[] }) {
  const damaged = versions.some((v) => v.damaged);
  return (
    <div className="card">
      <Empty icon="diff" title="Nothing to compare yet">
        Search the game or dump it once now, and again after the game updates. Then this page shows what changed.
        {damaged && " A saved version is damaged and cannot be read."}
      </Empty>
    </div>
  );
}

export function Versions() {
  const { t } = useStore();
  const [versions, setVersions] = useState<GameVersion[] | null>(null);
  const [picked, setPicked] = useState<{ from: string; to: string } | null>(null);
  const [found, setFound] = useState<VersionCompare | null>(null);
  const [error, setError] = useState("");
  const [busy, setBusy] = useState(false);
  // Only the reply to the latest Compare counts.
  const asked = useRef(0);

  useLoad(() => {
    t.request<{ versions: GameVersion[] }>("versions.list")
      .then((r) => { setVersions(r.versions); setError(""); })
      .catch((e) => setError(errText(e)));
  }, [t]);

  if (error && !versions) return <div role="alert"><Empty icon="alert" title="Could not read the saved versions">{error}</Empty></div>;
  if (!versions) return <div className="skeleton" style={{ height: 160 }} />;
  const now = picked ?? defaultPick(versions);
  if (!now) return <NothingToCompare versions={versions} />;

  const pick = (p: { from: string; to: string }) => { asked.current++; setPicked(p); setFound(null); setError(""); setBusy(false); };
  const compare = async () => {
    const n = ++asked.current;
    setBusy(true);
    setFound(null);
    setError("");
    try {
      const r = await t.request<VersionCompare>("versions.compare", now);
      if (n === asked.current) setFound(r);
    } catch (e) {
      if (n === asked.current) setError(errText(e));
    }
    if (n === asked.current) setBusy(false);
  };

  return (
    <>
      <VersionPickers versions={versions} from={now.from} to={now.to} busy={busy} onPick={pick} onCompare={compare} />
      {error && <div className="banner error" role="alert" style={{ margin: "0 0 14px" }}><Icon name="alert" size={15} />{error}</div>}
      {found && <Results key={found.key} found={found} />}
    </>
  );
}
