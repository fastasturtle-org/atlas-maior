import { Kind } from "../api/types.ts";
import { mixOklab } from "../colors/oklch.ts";
import { mixHex, type MapTheme } from "../colors/palette.ts";
import { formatFigure } from "../format/format.ts";
import { middleElide } from "../format/names.ts";
import { clearSlot } from "../hit/focus.ts";
import { entitySlot, tabText, type TabName } from "../model/entity.ts";
import { chainNames, type TreemapLayout } from "../model/layout.ts";
import { namedSlot } from "../model/namedlook.ts";
import { fitChain, type Box, type MapLabel, type TabLabel } from "./labels.ts";

/**
 * The tabs that show which folder holds the item under the pointer, drawn
 * on the overlay. The nearest entity folder goes first (see chooseHoverTab).
 * Walking up from the hovered item, the first folder that
 * shows a tab on the map gets that tab in the hover state; a folder where a
 * tab fits comfortably gets a hover tab at its top left corner, as a map
 * tab would have; else nothing. At most one hover tab at a time.
 */
export interface OverlayTab {
  slot: number;
  /** Surface pixels. */
  box: Box;
  text: string;
  fig: string | null;
  font: string;
  figFont: string;
  level: number;
  /** The map shows this tab already; the overlay only draws it in the hover state. */
  shown: boolean;
}

/** A hover tab takes at most this share of its folder's width and height. */
export const HOVER_TAB_MAX_W = 0.6;
export const HOVER_TAB_MAX_H = 0.35;
/** A shortened name keeps at least this many characters, and at least this share of the name. */
export const HOVER_TAB_MIN_CHARS = 6;
export const HOVER_TAB_MIN_SHARE = 0.6;
/** A shown tab at most this many levels above the folder of a shortened hover tab wins over it. */
export const HOVER_TAB_NEAR_LEVELS = 2;

function isFolder(layout: TreemapLayout, slot: number): boolean {
  return slot > 0 && slot < layout.count && layout.kind[slot] === Kind.Dir && layout.firstChild[slot] !== -1;
}

/** How a tab fits in a folder: with the whole name, with a shortened name, or not at all. */
export type Fit = "full" | "short" | null;

export type HoverChoice = { slot: number; shown: true } | { slot: number; shown: false; fit: "full" | "short" } | null;

/**
 * The folder whose tab marks a hovered slot. The nearest entity folder above
 * the slot (`entity`, -1 for none) goes first: its shown tab, else a hover tab
 * that fits, whole or shortened. Else the walk goes from the folder
 * that holds the slot (the slot itself when it is a folder with blocks
 * inside, as under its own name) up to the top-level folder: a folder that
 * shows a tab stops it; a folder where the tab fits with the whole name is
 * taken; the deepest folder with a shortened fit is taken when nothing
 * above fits whole, unless a shown tab comes first within
 * HOVER_TAB_NEAR_LEVELS levels above it.
 */
export function chooseHoverTab(
  layout: TreemapLayout,
  hover: number,
  shown: (slot: number) => boolean,
  fit: (slot: number) => Fit,
  entity = -1,
): HoverChoice {
  if (hover <= 0 || hover >= layout.count) return null;
  if (isFolder(layout, entity)) {
    if (shown(entity)) return { slot: entity, shown: true };
    const f = fit(entity);
    if (f) return { slot: entity, shown: false, fit: f };
  }
  let short = -1;
  for (let s = isFolder(layout, hover) ? hover : layout.parent[hover]!; isFolder(layout, s); s = layout.parent[s]!) {
    if (shown(s)) {
      if (short < 0 || layout.level[short]! - layout.level[s]! <= HOVER_TAB_NEAR_LEVELS) return { slot: s, shown: true };
      break;
    }
    const f = fit(s);
    if (f === "full") return { slot: s, shown: false, fit: f };
    if (f === "short" && short < 0) short = s;
  }
  return short >= 0 ? { slot: short, shown: false, fit: "short" } : null;
}

function overlaps(a: Box, b: Box): boolean {
  return Math.min(a.x + a.w, b.x + b.w) > Math.max(a.x, b.x) && Math.min(a.y + a.h, b.y + b.h) > Math.max(a.y, b.y);
}

export function contains(b: Box, p: { x: number; y: number }, pad = 0): boolean {
  return p.x >= b.x - pad && p.x < b.x + b.w + pad && p.y >= b.y - pad && p.y < b.y + b.h + pad;
}

/** The label shows the whole name of its block and its size. */
export function fullLabel(l: MapLabel): boolean {
  switch (l.type) {
    case "region":
      return true;
    case "tab":
      return l.fig !== null && !l.text.includes("\u2026");
    case "file":
      return l.fig !== null && !l.lines.some((t) => t.includes("\u2026"));
    case "figure":
      return false;
  }
}

/** The boxes of the labels on the surface; a tab keeps its top left corner under a stretch, other labels their centre. */
export function labelBoxes(labels: readonly MapLabel[], stretch: { sx: number; sy: number }): { slot: number; type: MapLabel["type"]; box: Box; full: boolean }[] {
  const { sx, sy } = stretch;
  return labels.map((l) => {
    const b = l.box;
    const box =
      l.type === "tab"
        ? { x: b.x * sx, y: b.y * sy, w: b.w, h: b.h }
        : { x: (b.x + b.w / 2) * sx - b.w / 2, y: (b.y + b.h / 2) * sy - b.h / 2, w: b.w, h: b.h };
    return { slot: l.slot, type: l.type, box, full: fullLabel(l) };
  });
}

export interface TabSpec {
  names: readonly TabName[];
  fig: string | null;
  font: string;
  figFont: string;
  h: number;
  inset: number;
}

/**
 * A hover tab in a folder: at its top left corner, on its border, as a map
 * tab. It fits when it lies inside the folder, takes at most
 * HOVER_TAB_MAX_W of its width and HOVER_TAB_MAX_H of its height, and
 * covers none of the labels in `taken`. The size is always there, whole; the name
 * may be shortened a little (the chain as on a map tab, else cut in the
 * middle; the tail of a lone name stays whole), keeping HOVER_TAB_MIN_CHARS
 * characters or HOVER_TAB_MIN_SHARE of the name, whichever is more.
 */
export function fitHoverTab(
  folder: Box,
  spec: TabSpec,
  measure: (font: string, text: string) => number,
  taken: readonly Box[],
): { text: string; box: Box; fit: "full" | "short" } | null {
  const { names, fig, font, h, inset } = spec;
  if (names.length === 0 || fig === null || h > folder.h * HOVER_TAB_MAX_H) return null;
  const figW = measure(spec.figFont, fig) + 7;
  const width = (t: string) => measure(font, t);
  const maxW = Math.min(folder.w * HOVER_TAB_MAX_W, folder.w - 2 * inset);
  const maxText = maxW - 11 - figW;
  const full = names.map(tabText).join(" / ");
  let text: string | null = full;
  if (names[0]!.entity && width(full) > maxText) return null;
  if (width(full) > maxText) {
    const n = Array.from(full).length;
    const keep = Math.max(HOVER_TAB_MIN_CHARS, Math.ceil(n * HOVER_TAB_MIN_SHARE));
    const kept = (t: string) => Array.from(t.replaceAll("…", "")).length;
    const lone = names.length === 1 ? names[0]! : null;
    const middle = lone ? middleElide(lone.name, maxText - width(lone.tail), width) + lone.tail : middleElide(full, maxText, width);
    text = null;
    for (const t of [fitChain(names, maxText, width, false), middle]) {
      if (t !== null && t !== full && kept(t) >= keep && width(t) <= maxText) {
        text = t;
        break;
      }
    }
  }
  if (text === null) return null;
  const box = { x: folder.x + inset, y: folder.y + inset, w: Math.ceil(width(text) + 11 + figW), h };
  if (box.w > maxW || box.y + box.h > folder.y + folder.h || box.x + box.w > folder.x + folder.w) return null;
  if (taken.some((t) => overlaps(t, box))) return null;
  return { text, box, fit: text === full ? "full" : "short" };
}

/**
 * The tabs on the overlay while a slot is hovered: the one chosen by
 * chooseHoverTab, and the tab of the folder the veil keeps clear when the
 * map shows it. Boxes are surface pixels; `drawn` are the labels of the map
 * on the surface (labelBoxes).
 */
export function overlayTabs(
  layout: TreemapLayout,
  hover: number,
  stretch: { sx: number; sy: number },
  tabOf: ReadonlyMap<number, TabLabel>,
  drawn: readonly { slot: number; type: MapLabel["type"]; box: Box }[],
  fonts: { tab1: string; tab2: string; fig: string; named1?: string; named2?: string },
  measure: (font: string, text: string) => number,
): OverlayTab[] {
  if (hover <= 0 || hover >= layout.count) return [];
  const { sx, sy } = stretch;
  const shownTab = (slot: number): OverlayTab => {
    const l = tabOf.get(slot)!;
    const box = { x: l.box.x * sx, y: l.box.y * sy, w: l.box.w, h: l.box.h };
    return { slot, box, text: l.text, fig: l.fig, font: l.font, figFont: l.figFont, level: l.level, shown: true };
  };
  // The large name of the region under the pointer fades, so a hover tab may lie on it.
  let region = hover;
  while (layout.level[region]! > 1) region = layout.parent[region]!;
  const taken = drawn.filter((l) => !(l.type === "region" && l.slot === region)).map((l) => l.box);
  const fits = new Map<number, OverlayTab>();
  const fit = (slot: number): Fit => {
    const value = layout.values.get(layout.id[slot]!);
    const level = layout.level[slot] === 1 ? 1 : 2;
    const names = chainNames(layout, slot);
    const named = names[0]?.entity === true;
    const spec = {
      names,
      fig: value === undefined ? null : formatFigure(value),
      font: named ? ((level === 1 ? fonts.named1 : fonts.named2) ?? fonts.tab2) : level === 1 ? fonts.tab1 : fonts.tab2,
      figFont: fonts.fig,
      h: level === 1 ? 16 : 14,
      inset: level === 1 ? 1 : 0,
    };
    const folder = { x: layout.x[slot]! * sx, y: layout.y[slot]! * sy, w: layout.w[slot]! * sx, h: layout.h[slot]! * sy };
    const f = fitHoverTab(folder, spec, measure, taken);
    if (f) fits.set(slot, { slot, box: f.box, text: f.text, fig: spec.fig, font: spec.font, figFont: spec.figFont, level, shown: false });
    return f?.fit ?? null;
  };
  const nearest = layout.entities.size > 0 ? namedSlot(layout, hover) : entitySlot(layout, hover);
  const choice = chooseHoverTab(layout, hover, (slot) => tabOf.has(slot), fit, nearest);
  const out: OverlayTab[] = [];
  if (choice) out.push(choice.shown ? shownTab(choice.slot) : fits.get(choice.slot)!);
  const focus = clearSlot(layout, hover);
  if (tabOf.has(focus) && !out.some((t) => t.slot === focus)) out.push(shownTab(focus));
  return out;
}

/** The part of a 2D context that a tab needs. */
export interface TabContext {
  font: string;
  fillStyle: string | CanvasGradient | CanvasPattern;
  strokeStyle: string | CanvasGradient | CanvasPattern;
  lineWidth: number;
  textAlign: CanvasTextAlign;
  textBaseline: CanvasTextBaseline;
  fillRect(x: number, y: number, w: number, h: number): void;
  strokeRect(x: number, y: number, w: number, h: number): void;
  fillText(text: string, x: number, y: number): void;
}

/**
 * A tab in the hover state: the ground of the map tab, opaque, with the ink
 * outline that the folders of the hover chain get, on whole device pixels.
 * `fill` is the main class colour of the folder.
 */
export function paintOverlayTab(ctx: TabContext, tab: OverlayTab, fill: string, theme: MapTheme, ratio: number): void {
  const snap = (v: number) => Math.round(v * ratio) / ratio;
  const b = { x: snap(tab.box.x), y: snap(tab.box.y), w: snap(tab.box.w), h: snap(tab.box.h) };
  const dark = theme.scheme === "dark";
  const top = tab.level === 1;
  ctx.fillStyle = dark ? mixOklab(fill, theme.paper, top ? 0.62 : 0.5) : mixHex(theme.paper, fill, 0.34);
  ctx.fillRect(b.x, b.y, b.w, b.h);
  const lw = top ? 2 : 1;
  const edge: [number, number, number, number] = [b.x + lw / 2, b.y + lw / 2, b.w - lw, b.h - lw];
  ctx.strokeStyle = theme.paperAlpha(0.9);
  ctx.lineWidth = lw + 2;
  ctx.strokeRect(...edge);
  ctx.strokeStyle = theme.ink(0.95);
  ctx.lineWidth = lw;
  ctx.strokeRect(...edge);
  const base = snap(b.y + b.h - (top ? 4.6 : 3.8));
  ctx.textBaseline = "alphabetic";
  ctx.textAlign = "left";
  ctx.font = tab.font;
  ctx.fillStyle = theme.ink(0.97);
  ctx.fillText(tab.text, snap(b.x + 5), base);
  if (tab.fig) {
    ctx.font = tab.figFont;
    ctx.textAlign = "right";
    ctx.fillStyle = theme.ink(dark ? 0.78 : 0.58);
    ctx.fillText(tab.fig, snap(b.x + b.w - 5), base);
    ctx.textAlign = "left";
  }
}
