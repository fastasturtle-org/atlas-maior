import { Kind } from "../api/types.ts";
import { entitySlot } from "../model/entity.ts";
import type { TreemapLayout } from "../model/layout.ts";
import type { Box, MapLabel } from "../render/labels.ts";

/** A folder name on the map (a tab or a large region name) and its box on the surface, in CSS pixels. */
export interface NameTarget {
  slot: number;
  box: Box;
}

/**
 * The boxes of the folder names on the surface. Positions follow the stretch
 * of a layout made for another size; the type keeps its size, so a tab keeps
 * its top left corner and a region name its centre.
 */
export function nameTargets(labels: readonly MapLabel[], stretch: { sx: number; sy: number }): NameTarget[] {
  const out: NameTarget[] = [];
  const { sx, sy } = stretch;
  for (const l of labels) {
    const b = l.box;
    if (l.type === "tab") {
      out.push({ slot: l.slot, box: { x: b.x * sx, y: b.y * sy, w: b.w, h: b.h } });
    } else if (l.type === "region") {
      out.push({
        slot: l.slot,
        box: { x: (b.x + b.w / 2) * sx - b.w / 2, y: (b.y + b.h / 2) * sy - b.h / 2, w: b.w, h: b.h },
      });
    }
  }
  return out;
}

/** The folder whose name lies under a surface point, or -1. Names do not overlap. */
export function nameAt(targets: readonly NameTarget[], x: number, y: number): number {
  for (const t of targets) {
    const b = t.box;
    if (x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h) return t.slot;
  }
  return -1;
}

/** The thing the pointer means: the folder of a name under it, else the deepest block. */
export function focusSlot(blockSlot: number, nameSlot: number): number {
  return nameSlot > 0 ? nameSlot : blockSlot;
}

/**
 * The area that stays clear while a slot is in focus: the nearest entity
 * folder at or above it on the map; else the folder at map level 2 that holds
 * it, or the slot itself when it is such a folder. Files of a top-level
 * folder keep that folder clear; a top-level block keeps itself. -1 for the
 * root and for slots outside the layout.
 */
export function clearSlot(layout: TreemapLayout, slot: number): number {
  if (slot <= 0 || slot >= layout.count) return -1;
  const entity = entitySlot(layout, slot);
  if (entity > 0) return entity;
  let s = slot;
  while (layout.level[s]! > 2) s = layout.parent[s]!;
  if (layout.level[s] === 2 && layout.kind[s] !== Kind.Dir) s = layout.parent[s]!;
  return s;
}
