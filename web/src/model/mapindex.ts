import { Kind } from "../api/types.ts";
import type { MapLabel } from "../render/labels.ts";
import type { TreemapLayout } from "./layout.ts";

export interface IndexEntry {
  slot: number;
  id: number;
  name: string;
  allocated: number;
  isDir: boolean;
  inner: boolean;
}

/** One level under the outermost printed ancestor. Percentages always refer to the whole sheet. */
export function mapIndex(layout: TreemapLayout, labels: readonly MapLabel[]): IndexEntry[] {
  const entries = new Map<number, IndexEntry>();
  for (const l of labels) {
    if (l.type === "figure") continue;
    const slot = l.slot;
    const id = layout.id[slot]!;
    const allocated = layout.values.get(id);
    if (id < 0 || allocated === undefined) continue;
    const name = l.type === "file" ? l.lines.join("") : l.text;
    entries.set(slot, { slot, id, name, allocated, isDir: layout.kind[slot] === Kind.Dir, inner: false });
  }
  const roots: IndexEntry[] = [];
  const children = new Map<number, IndexEntry[]>();
  for (const entry of [...entries.values()].sort((a, b) => b.allocated - a.allocated || a.slot - b.slot)) {
    let owner = 0;
    for (let p = layout.parent[entry.slot]!; p > 0; p = layout.parent[p]!) if (entries.has(p)) owner = p;
    if (owner === 0) roots.push(entry);
    else {
      entry.inner = true;
      if (!children.has(owner)) children.set(owner, []);
      children.get(owner)!.push(entry);
    }
  }
  return roots.flatMap((entry) => [entry, ...(children.get(entry.slot) ?? [])]);
}

export function labelledAncestor(layout: TreemapLayout, slot: number, ids: ReadonlyMap<number, unknown>): number | null {
  for (let i = slot; i > 0; i = layout.parent[i]!) {
    const id = layout.id[i]!;
    if (ids.has(id)) return id;
  }
  return null;
}
