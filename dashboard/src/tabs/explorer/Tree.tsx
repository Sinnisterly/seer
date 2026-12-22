// Lazy, virtualized object tree. Children load when a node opens. The search box
// filters what is loaded and keeps the parents of every match visible.
import { useVirtualizer } from "@tanstack/react-virtual";
import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import type { EngineId, TreeNode } from "../../protocol";
import { useStore } from "../../lib/store";
import { Icon } from "../../ui/Icon";
import { Tip } from "../../ui/Tooltip";
import { Empty } from "../../ui/controls";

const cssId = (s: string) => s.replace(/[^A-Za-z0-9_-]/g, "_");

interface Row { node: TreeNode; depth: number; open: boolean; loading: boolean }

const kindIcon: Record<string, string> = { scene: "layers", folder: "layers", package: "layers", module: "memory", struct: "cube", class: "code", assembly: "layers", namespace: "layers", world: "layers" };

export function Tree({ engine, selected, onSelect, reloadKey }: { engine: EngineId; selected: string; onSelect: (id: string, name: string) => void; reloadKey: number }) {
  const { t } = useStore();
  const [kids, setKids] = useState<Map<string, TreeNode[]>>(new Map());
  const [open, setOpen] = useState<Set<string>>(new Set());
  const [loading, setLoading] = useState<Set<string>>(new Set());
  const [error, setError] = useState<string | null>(null);
  const [filter, setFilter] = useState("");
  const scroller = useRef<HTMLDivElement>(null);

  const load = useCallback(async (parent: string) => {
    setLoading((s) => new Set(s).add(parent));
    try {
      const r = await t.request<{ nodes: TreeNode[] }>("explorer.tree", { engine, parent });
      setKids((m) => new Map(m).set(parent, r.nodes));
      setError(null);
    } catch (e) {
      if (!parent) setError(e instanceof Error ? e.message : String(e));
    } finally {
      setLoading((s) => {
        const n = new Set(s);
        n.delete(parent);
        return n;
      });
    }
  }, [t, engine]);

  // New engine or refresh: drop everything and reload the open branches.
  useEffect(() => {
    setKids(new Map());
    load("");
    open.forEach((id) => load(id));
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [engine, reloadKey]);
  useEffect(() => setOpen(new Set()), [engine]);

  const toggle = (id: string) => {
    setOpen((s) => {
      const n = new Set(s);
      if (n.has(id)) n.delete(id);
      else {
        n.add(id);
        if (!kids.has(id)) load(id);
      }
      return n;
    });
  };

  const rows = useMemo(() => {
    const out: Row[] = [];
    const f = filter.trim().toLowerCase();
    // Which loaded nodes match or have a matching child.
    const keep = new Set<string>();
    if (f) {
      const walk = (parent: string): boolean => {
        let any = false;
        for (const n of kids.get(parent) ?? []) {
          const hit = n.name.toLowerCase().includes(f);
          const below = walk(n.id);
          if (hit || below) {
            keep.add(n.id);
            any = true;
          }
        }
        return any;
      };
      walk("");
    }
    const visit = (parent: string, depth: number) => {
      for (const n of kids.get(parent) ?? []) {
        if (f && !keep.has(n.id)) continue;
        const isOpen = open.has(n.id) || (!!f && kids.has(n.id) && [...(kids.get(n.id) ?? [])].some((c) => keep.has(c.id)));
        out.push({ node: n, depth, open: isOpen, loading: loading.has(n.id) });
        if (isOpen) visit(n.id, depth + 1);
      }
    };
    visit("", 0);
    return out;
  }, [kids, open, loading, filter]);

  const v = useVirtualizer({ count: rows.length, getScrollElement: () => scroller.current, estimateSize: () => 28, overscan: 12 });

  const onKey = (e: React.KeyboardEvent) => {
    const i = rows.findIndex((r) => r.node.id === selected);
    const go = (j: number) => {
      const r = rows[Math.max(0, Math.min(rows.length - 1, j))];
      if (!r) return;
      onSelect(r.node.id, r.node.name);
      v.scrollToIndex(rows.indexOf(r), { align: "auto" });
    };
    if (e.key === "ArrowDown") go(i + 1);
    else if (e.key === "ArrowUp") go(i - 1);
    else if (e.key === "ArrowRight" && i >= 0 && rows[i].node.children > 0 && !rows[i].open) toggle(rows[i].node.id);
    else if (e.key === "ArrowLeft" && i >= 0 && rows[i].open) toggle(rows[i].node.id);
    else return;
    e.preventDefault();
  };

  return (
    <div className="pane card" style={{ overflow: "hidden" }}>
      <div className="card-head">
        <label className="search grow">
          <Icon name="search" size={14} />
          <span className="sr-only">Filter the tree</span>
          <input className="input sm" placeholder="Filter loaded nodes" value={filter} onChange={(e) => setFilter(e.target.value)} />
        </label>
      </div>
      {error ? (
        <Empty icon="alert" title="Could not load the tree">{error}</Empty>
      ) : !kids.has("") ? (
        <div className="col" style={{ padding: 12, gap: 8 }}>{Array.from({ length: 9 }, (_, i) => <div key={i} className="skeleton" style={{ height: 18, width: `${50 + ((i * 37) % 45)}%` }} />)}</div>
      ) : rows.length === 0 ? (
        <Empty icon="search" title={filter ? "No loaded node matches" : "Nothing here yet"}>{filter ? "This filter only checks branches you opened. Use Search at the top to look through the whole game." : "The game has not created anything to show."}</Empty>
      ) : (
        <div ref={scroller} className="tree" role="tree" aria-label="Objects" tabIndex={0} onKeyDown={onKey} aria-activedescendant={selected && rows.some((r) => r.node.id === selected) ? `tn-${cssId(selected)}` : undefined}>
          <div style={{ height: v.getTotalSize(), position: "relative" }}>
            {v.getVirtualItems().map((it) => {
              const r = rows[it.index];
              const n = r.node;
              return (
                <div
                  key={n.id}
                  id={`tn-${cssId(n.id)}`}
                  role="treeitem"
                  aria-selected={n.id === selected}
                  aria-expanded={n.children > 0 ? r.open : undefined}
                  aria-level={r.depth + 1}
                  className={`tree-row ${n.active === false ? "inactive" : ""}`}
                  style={{ top: it.start, paddingLeft: 4 + r.depth * 14 }}
                  onClick={() => { onSelect(n.id, n.name); if (n.children > 0 && !r.open) toggle(n.id); }}
                >
                  {n.children > 0 ? (
                    <button className="twisty" aria-expanded={r.open} aria-label={r.open ? "Collapse" : "Expand"} tabIndex={-1} onClick={(e) => { e.stopPropagation(); toggle(n.id); }}>
                      {r.loading ? <Icon name="refresh" size={12} className="spin" /> : <Icon name="chevron" size={13} />}
                    </button>
                  ) : (
                    <span style={{ width: 18, flex: "none" }} />
                  )}
                  <Icon name={kindIcon[n.kind.split(":")[0]] ?? "cube"} size={13} />
                  <Tip content={n.name}><span className="tree-name">{n.name}</span></Tip>
                  <span className="tree-kind">{n.note || (n.children > 0 ? n.children : "")}</span>
                </div>
              );
            })}
          </div>
        </div>
      )}
    </div>
  );
}
