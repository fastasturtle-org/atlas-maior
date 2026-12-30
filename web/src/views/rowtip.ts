import { linuxServer } from "../model/cross.ts";
import { entityName } from "../model/entity.ts";
import { placeOf } from "../model/layout.ts";
import type { AppState } from "../state/app-state.ts";
import { rowModel } from "./childlist.ts";

/** The tooltip of a row of the folder list: what the row cuts, in full. */
export interface RowTipModel {
  id: number;
  /** The whole name; a folder name ends with "/" as in the row. */
  title: string;
  /** "12.4 GB · 1,204 files", or the note of a folder that was not scanned. */
  size: string;
  /** The name associated with the item, when there is one. */
  rule: { title: string } | null;
}

/** Null until the details of the hovered row are here, so the keys line comes with the rest. */
export function rowTipModel(state: AppState): RowTipModel | null {
  const { hover, hoverInfo: info } = state;
  if (!hover || hover.source !== "list" || !hover.row || !info || info.id !== hover.id) return null;
  const item = state.children?.items.find((i) => i.id === hover.id);
  if (!item) return null;
  const row = rowModel(item, state.current?.allocated ?? 0, state.current?.path ?? "", linuxServer(state.status));
  const place = state.layout ? placeOf(state.layout, item.id) : undefined;
  const rule = place ? entityName(place) : "";
  return {
    id: item.id,
    title: row.isDir ? `${row.name}/` : row.name,
    size: row.note ?? `${row.size} · ${row.detail}`,
    rule: rule ? { title: rule } : null,
  };
}

export interface Box {
  x: number;
  y: number;
  width: number;
  height: number;
}

const GAP = 8;
const EDGE = 4;

/**
 * Where the tooltip of a row goes, so it never covers the row or its signs:
 * left of the side panel, its middle level with the row, when it fits there;
 * else above the row, else below it, from the left edge of the row. Always
 * inside the window.
 */
export function placeRowTip(row: Box, panel: Box, box: { width: number; height: number }, view: Box): { left: number; top: number; side: "left" | "above" | "below" } {
  const clamp = (v: number, low: number, high: number) => Math.max(low, Math.min(v, high));
  const left = panel.x - GAP - box.width;
  if (left >= view.x + EDGE) {
    const top = clamp(row.y + row.height / 2 - box.height / 2, view.y + EDGE, view.y + view.height - EDGE - box.height);
    return { left, top, side: "left" };
  }
  const x = clamp(row.x, view.x + EDGE, view.x + view.width - EDGE - box.width);
  const above = row.y - GAP - box.height;
  if (above >= view.y + EDGE) return { left: x, top: above, side: "above" };
  return { left: x, top: Math.max(view.y + EDGE, Math.min(row.y + row.height + GAP, view.y + view.height - EDGE - box.height)), side: "below" };
}

/** The boxes of the row of an item in `list` and of the side panel, in window pixels; null when the row is not drawn. */
export function rowAnchor(list: HTMLElement, panel: HTMLElement): (id: number) => { row: Box; panel: Box } | null {
  const box = (r: DOMRect): Box => ({ x: r.left, y: r.top, width: r.width, height: r.height });
  return (id) => {
    const row = list.querySelector<HTMLElement>(`li[data-id="${id}"]`);
    return row ? { row: box(row.getBoundingClientRect()), panel: box(panel.getBoundingClientRect()) } : null;
  };
}
