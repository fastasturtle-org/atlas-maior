import { Kind } from "../api/types.ts";
import type { Palette } from "../colors/palette.ts";
import { safeText } from "../format/names.ts";
import type { TreemapLayout } from "../model/layout.ts";

/** Grid letters and numbers of the sheet frame, as in a printed atlas: a quiet frame, not a reference system. */
export interface SheetGrid {
  /** Column edges from 0 to the width, and their letters. */
  columns: number[];
  letters: string[];
  rows: number[];
  numbers: string[];
}

const LETTERS = "ABCDEFGH";

/** Up to 8 columns (A-H) and 6 rows, cells about 140 px wide. */
export function sheetGrid(width: number, height: number): SheetGrid {
  const cols = Math.max(2, Math.min(8, Math.round(width / 140)));
  const rows = Math.max(2, Math.min(6, Math.round(height / 140)));
  const edges = (n: number, size: number) => Array.from({ length: n + 1 }, (_, i) => (size * i) / n);
  return {
    columns: edges(cols, width),
    letters: [...LETTERS.slice(0, cols)],
    rows: edges(rows, height),
    numbers: Array.from({ length: rows }, (_, i) => String(i + 1)),
  };
}

/** The cell of the grid that holds a surface point, as letter and number ("B4"), or null outside the grid. */
export function gridCell(grid: SheetGrid, x: number, y: number): string | null {
  const find = (edges: readonly number[], v: number) => {
    if (!(v >= edges[0]!) || !(v <= edges[edges.length - 1]!)) return -1;
    for (let i = 1; i < edges.length; i++) if (v < edges[i]!) return i - 1;
    return edges.length - 2;
  };
  const c = find(grid.columns, x);
  const r = find(grid.rows, y);
  return c < 0 || r < 0 ? null : `${grid.letters[c]}${grid.numbers[r]}`;
}

/** No block on the shown map: a gone place, or no map yet. */
export const NO_REFERENCE = "\u2013";

const folderSlots = new WeakMap<TreemapLayout, Map<string, number>>();

/**
 * The slot of each named folder of a layout by its path below the layout
 * root ("" for the root), chain members included. A folder whose block is too
 * small for a name has none; its folders have none either.
 */
function slotsByPath(layout: TreemapLayout): Map<string, number> {
  let slots = folderSlots.get(layout);
  if (slots) return slots;
  slots = new Map([["", 0]]);
  const inner: (string | undefined)[] = [""];
  for (let i = 1; i < layout.count; i++) {
    const above = inner[layout.parent[i]!];
    const id = layout.id[i]!;
    if (above === undefined || layout.kind[i] !== Kind.Dir) continue;
    let rel = above;
    for (const member of [id, ...(layout.chains.get(id) ?? [])]) {
      const name = layout.labels.get(member);
      if (name === undefined) break;
      rel = rel ? `${rel}/${name}` : name;
      slots.set(rel, i);
    }
    inner[i] = rel === above ? undefined : rel;
  }
  folderSlots.set(layout, slots);
  return slots;
}

/**
 * The slot of the nearest drawn block that holds a node with no block of its
 * own: the "small items" block of its nearest named folder, else that folder.
 * `rel` is the path of the node below the layout root, by segments.
 */
export function holderSlot(layout: TreemapLayout, rel: readonly string[]): number {
  const slots = slotsByPath(layout);
  let slot = 0;
  for (let n = rel.length - 1; n > 0; n--) {
    const s = slots.get(rel.slice(0, n).map(safeText).join("/"));
    if (s !== undefined) {
      slot = s;
      break;
    }
  }
  for (let c = layout.firstChild[slot]!; c >= 0; c = layout.nextSibling[c]!) if (layout.kind[c] === Kind.Other) return c;
  return slot;
}

/**
 * The map reference of a node: the grid cell of the centre of its block on
 * the shown map (a block of a chain serves its members), from the grid of the
 * frame. A place too small to draw takes the block that holds it (see
 * holderSlot); `rel` is its path below the layout root.
 */
export function mapReference(
  layout: TreemapLayout | null, id: number, surface: { width: number; height: number },
  rel: readonly string[] = [], grid?: SheetGrid,
): string {
  if (!layout || surface.width <= 0 || surface.height <= 0) return NO_REFERENCE;
  let slot = layout.slotOf.get(id);
  if (slot === undefined || slot <= 0) slot = holderSlot(layout, rel);
  const e = slot > 0 ? extentOf(layout, slot, surface) : { x0: 0, x1: surface.width, y0: 0, y1: surface.height };
  if (!e) return NO_REFERENCE;
  return gridCell(grid ?? sheetGrid(surface.width, surface.height), (e.x0 + e.x1) / 2, (e.y0 + e.y1) / 2) ?? NO_REFERENCE;
}

/** The extent of a slot on the surface, in surface pixels, or null. */
export function extentOf(
  layout: TreemapLayout | null,
  slot: number,
  surface: { width: number; height: number },
): { x0: number; x1: number; y0: number; y1: number } | null {
  if (!layout || slot <= 0 || slot >= layout.count || !layout.w[slot] || !layout.h[slot]) return null;
  const sx = layout.width > 0 ? surface.width / layout.width : 1;
  const sy = layout.height > 0 ? surface.height / layout.height : 1;
  return {
    x0: layout.x[slot]! * sx,
    x1: (layout.x[slot]! + layout.w[slot]!) * sx,
    y0: layout.y[slot]! * sy,
    y1: (layout.y[slot]! + layout.h[slot]!) * sy,
  };
}

export interface FrameState {
  /** Map size in CSS pixels and the frame width around it. */
  width: number;
  height: number;
  frame: number;
  ratio: number;
  /** Grid letters only on frames wide enough. */
  letters: boolean;
  selection: { x0: number; x1: number; y0: number; y1: number } | null;
  pointer: { x: number; y: number } | null;
}

/** Draws the neat line, the grid ticks and letters, the selection extent in the overprint red and the pointer marks. */
export function drawFrame(canvas: HTMLCanvasElement, f: FrameState, palette: Palette): void {
  const W = f.width + 2 * f.frame;
  const H = f.height + 2 * f.frame;
  const dw = Math.max(1, Math.round(W * f.ratio));
  const dh = Math.max(1, Math.round(H * f.ratio));
  if (canvas.width !== dw || canvas.height !== dh) {
    canvas.width = dw;
    canvas.height = dh;
  }
  canvas.style.width = `${W}px`;
  canvas.style.height = `${H}px`;
  const g = canvas.getContext("2d");
  if (!g) return;
  const theme = palette.map;
  const m = f.frame;
  g.setTransform(f.ratio, 0, 0, f.ratio, 0, 0);
  g.clearRect(0, 0, W, H);
  const px = 1 / f.ratio;
  // The outer hairline of the frame and the neat line on the edge of the map.
  g.fillStyle = theme.ink(0.38);
  if (m > 0) {
    g.fillRect(0, 0, W, px);
    g.fillRect(0, H - px, W, px);
    g.fillRect(0, 0, px, H);
    g.fillRect(W - px, 0, px, H);
  }
  const t = Math.max(1, Math.round(1.5 * f.ratio)) / f.ratio;
  // The night sheet keeps its neat line quiet: no bright line around the dark map.
  g.fillStyle = theme.ink(theme.scheme === "dark" ? 0.3 : 0.92);
  g.fillRect(m - t, m - t, f.width + 2 * t, t);
  g.fillRect(m - t, m + f.height, f.width + 2 * t, t);
  g.fillRect(m - t, m - t, t, f.height + 2 * t);
  g.fillRect(m + f.width, m - t, t, f.height + 2 * t);
  if (m <= 0) return;

  const grid = sheetGrid(f.width, f.height);
  g.fillStyle = theme.ink(0.3);
  const tick = Math.min(4, m / 3);
  for (const x of grid.columns.slice(1, -1)) {
    g.fillRect(m + x - px / 2, 0, px, tick);
    g.fillRect(m + x - px / 2, H - tick, px, tick);
  }
  for (const y of grid.rows.slice(1, -1)) {
    g.fillRect(0, m + y - px / 2, tick, px);
    g.fillRect(W - tick, m + y - px / 2, tick, px);
  }
  if (f.letters) {
    g.font = `400 10.5px ${theme.sans}`;
    g.fillStyle = theme.ink(0.5);
    g.textAlign = "center";
    g.textBaseline = "middle";
    grid.letters.forEach((c, i) => {
      const x = m + (grid.columns[i]! + grid.columns[i + 1]!) / 2;
      g.fillText(c, x, m / 2 + 0.5);
      g.fillText(c, x, H - m / 2 + 0.5);
    });
    grid.numbers.forEach((c, i) => {
      const y = m + (grid.rows[i]! + grid.rows[i + 1]!) / 2;
      g.fillText(c, m / 2, y + 0.5);
      g.fillText(c, W - m / 2, y + 0.5);
    });
  }
  const sel = f.selection;
  if (sel) {
    // The extent of the selection, marked on all four sides of the frame.
    const s = Math.max(1, Math.round(2 * f.ratio)) / f.ratio;
    g.fillStyle = theme.overprint;
    const x0 = m + Math.max(0, sel.x0);
    const x1 = m + Math.min(f.width, sel.x1);
    const y0 = m + Math.max(0, sel.y0);
    const y1 = m + Math.min(f.height, sel.y1);
    g.fillRect(x0, m - t - s - 1, x1 - x0, s);
    g.fillRect(x0, m + f.height + t + 1, x1 - x0, s);
    g.fillRect(m - t - s - 1, y0, s, y1 - y0);
    g.fillRect(m + f.width + t + 1, y0, s, y1 - y0);
  }
  const p = f.pointer;
  if (p) {
    // Small marks of the pointer position on the frame, as on a map sheet.
    g.fillStyle = theme.ink(0.8);
    const a = Math.min(4, m / 3);
    const tri = (x: number, y: number, dx: number, dy: number) => {
      g.beginPath();
      g.moveTo(x, y);
      g.lineTo(x - a * dy - a * dx, y - a * dx - a * dy);
      g.lineTo(x + a * dy - a * dx, y + a * dx - a * dy);
      g.closePath();
      g.fill();
    };
    tri(m + p.x, m - t, 0, 1);
    tri(m + p.x, m + f.height + t, 0, -1);
    tri(m - t, m + p.y, 1, 0);
    tri(m + f.width + t, m + p.y, -1, 0);
  }
}
