import type { EntityRef } from "../api/rules.ts";
import type { TreemapLayout } from "./layout.ts";

/** Minimum share for the size check on a named folder. */
export const MIN_MAP_SHARE = 0.005;

/** The named place that a rect stands for: its own node, else the outermost named member of its chain. */
export function entityOfSlot(layout: TreemapLayout, slot: number): EntityRef | undefined {
  if (slot <= 0 || slot >= layout.count || layout.entities.size === 0) return undefined;
  const id = layout.id[slot]!;
  const own = layout.entities.get(id);
  if (own) return own;
  for (const m of layout.chains.get(id) ?? []) {
    const e = layout.entities.get(m);
    if (e) return e;
  }
  return undefined;
}

/** The slot of the nearest named place at or above a slot, below the shown folder; -1 for none. */
export function namedSlot(layout: TreemapLayout, slot: number): number {
  if (layout.entities.size === 0) return -1;
  for (let s = slot; s > 0 && s < layout.count; s = layout.parent[s]!) if (entityOfSlot(layout, s)) return s;
  return -1;
}

/** The slots of all named places on the map, outer before inner (paint order). */
export function namedSlots(layout: TreemapLayout): number[] {
  const out: number[] = [];
  if (layout.entities.size === 0) return out;
  for (let i = 1; i < layout.count; i++) if (entityOfSlot(layout, i)) out.push(i);
  return out;
}

/** The rect matters at this scale (see MIN_MAP_SHARE). */
export function bigEnough(layout: TreemapLayout, slot: number): boolean {
  return layout.w[slot]! * layout.h[slot]! >= MIN_MAP_SHARE * layout.width * layout.height;
}
