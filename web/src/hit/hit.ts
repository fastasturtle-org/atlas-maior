import type { TreemapLayout } from "../model/layout.ts";

function contains(layout: TreemapLayout, slot: number, px: number, py: number): boolean {
  const x = layout.x[slot]!;
  const y = layout.y[slot]!;
  return px >= x && py >= y && px < x + layout.w[slot]! && py < y + layout.h[slot]!;
}

/**
 * The deepest rect under a point, or -1. Children lie inside their parent and
 * do not overlap, so a walk down from the root looks only at the children of
 * one rect per level.
 */
export function hitTest(layout: TreemapLayout, px: number, py: number): number {
  if (layout.count === 0 || !contains(layout, 0, px, py)) return -1;
  let slot = 0;
  for (;;) {
    let next = -1;
    for (let c = layout.firstChild[slot]!; c !== -1; c = layout.nextSibling[c]!) {
      if (contains(layout, c, px, py)) {
        next = c;
        break;
      }
    }
    if (next === -1) return slot;
    slot = next;
  }
}
