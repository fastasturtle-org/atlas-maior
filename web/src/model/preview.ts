import { Kind, type LiveFolderMap, type WireRect } from "../api/types.ts";
import type { FogCell } from "./fog.ts";
import { buildLayout, type TreemapLayout } from "./layout.ts";

export interface Preview {
  layout: TreemapLayout;
  ink: number[];
}

// Each scan/folder reply has a private id space. Attach its root to the live
// cell and give all descendants fresh slots, including unlabelled directories.
export function previewOf(
  cells: readonly FogCell[], details: ReadonlyMap<number, LiveFolderMap>, width: number, height: number,
): Preview {
  const rects: WireRect[] = [[0, -1, 0, Kind.Dir, -1, 0, 0, width, height]];
  const ink = [0];
  for (const cell of cells) {
    const { x, y, w, h } = cell.rect;
    const level = rects[cell.parent]![2] + 1;
    rects.push([rects.length, cell.parent, level, cell.kind, cell.group, x, y, w, h]);
    ink.push(cell.ink);
  }
  for (let i = 0; i < cells.length; i++) {
    const cell = cells[i]!;
    if (!cell.leaf || !cell.read) continue;
    const detail = details.get(cell.id);
    if (!detail?.rects.length || detail.w <= 0 || detail.h <= 0) continue;
    const parents = new Map([[detail.rects[0]![0], i + 1]]);
    const { x, y, w, h } = cell.rect;
    for (let k = 1; k < detail.rects.length; k++) {
      const [id, parentId, , kind, group, left, top, width, height] = detail.rects[k]!;
      const parent = parents.get(parentId);
      if (parent === undefined) continue;
      const slot = rects.length;
      if (kind === Kind.Dir) parents.set(id, slot);
      rects.push([slot, parent, rects[parent]![2] + 1, kind, group,
        x + left * w / detail.w, y + top * h / detail.h, width * w / detail.w, height * h / detail.h]);
      ink.push(cell.ink);
    }
  }
  return { layout: buildLayout({ width, height, scanId: 0, rootId: 0, rects, labels: {}, truncated: false }), ink };
}
