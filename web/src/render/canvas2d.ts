import { Kind } from "../api/types.ts";
import { span } from "../app/spans.ts";
import { mixOklab } from "../colors/oklch.ts";
import { mixHex, type MapTheme, type Palette } from "../colors/palette.ts";
import { nameAt, nameTargets, type NameTarget } from "../hit/focus.ts";
import { glowFolder } from "../model/regions.ts";
import { paintSeams } from "./seams.ts";
import type { TreemapLayout } from "../model/layout.ts";
import type { RemovalView } from "../model/removal.ts";
import { SetMark } from "../model/setmarks.ts";
import { labelBoxes } from "./hovertabs.ts";
import { placeLabels, type LabelPlan, type MapLabel, type Measure, type RegionLabel } from "./labels.ts";
import { buildPlan, type DrawPlan } from "./plan.ts";
import { plateFit, plainLine, PLATE, type PlateLine, type RemovalPlate } from "../model/removal.ts";
import {
  ERASED_NAME_ALPHA,
  erasedBoxes,
  inRemoved,
  nextTweens,
  paintGonePicture,
  paintRemoval,
  removalAt,
  tweenAt,
  tweenDone,
  type Box,
  type Tween,
} from "./removal.ts";
import { paintFeather } from "./named.ts";
import { NO_HIGHLIGHT, type DrawOptions, type DrawStats, type Highlight, type TreemapRenderer } from "./renderer.ts";

/** Step of the set hatch in CSS pixels. */
const SET_HATCH_STEP = 4;

/** The paper over the blocks outside the delete set on sheet II. */
export const SET_VEIL_ALPHA = 0.8;

/** Layout pixels to surface pixels: the stretch of a layout made for another size. */
export interface Stretch {
  sx: number;
  sy: number;
  ratio: number;
}

/** The opacity of the paper plate under a label on a hatched block: the hatch must not show through the type. */
export const PLATE_ALPHA = 0.95;

/** The ink of a size figure on a plate: darker than on a plain block, for 4.5:1 on the plate. */
function plateFigureInk(theme: MapTheme): string {
  return theme.ink(theme.scheme === "dark" ? 0.86 : 0.74);
}

/** The part of a 2D context that label drawing needs (a fake in tests). */
export interface LabelContext {
  font: string;
  fillStyle: string | CanvasGradient | CanvasPattern;
  textAlign: CanvasTextAlign;
  textBaseline: CanvasTextBaseline;
  globalAlpha: number;
  setTransform(a: number, b: number, c: number, d: number, e: number, f: number): void;
  fillText(text: string, x: number, y: number): void;
  fillRect(x: number, y: number, w: number, h: number): void;
  measureText(text: string): { width: number };
}

/**
 * The halo of a region name, in CSS pixels: a tight paper stroke around the
 * glyphs, or with no stroke a soft shadow of the glyphs themselves.
 */
export interface NameHalo {
  /** Width of the stroke, half of it outside the glyph; 0 for none. */
  stroke: number;
  /** Shadow blur, and its growth with the size of the name. */
  blur: number;
  grow: number;
  alpha: number;
}

/** Day: a thin knock-out with a slightly soft edge, so the blocks stay visible up to the letters. Night: light type with a soft shadow. */
export const NAME_HALO: Record<MapTheme["scheme"], NameHalo> = {
  light: { stroke: 3, blur: 2, grow: 0, alpha: 0.95 },
  dark: { stroke: 0, blur: 3, grow: 0.12, alpha: 0.75 },
};

/** The part of a 2D context that a region name needs (a fake in tests). */
export interface NameContext {
  fillRect(x: number, y: number, w: number, h: number): void;
  font: string;
  fillStyle: string | CanvasGradient | CanvasPattern;
  strokeStyle: string | CanvasGradient | CanvasPattern;
  textAlign: CanvasTextAlign;
  lineWidth: number;
  lineJoin: CanvasLineJoin;
  shadowBlur: number;
  shadowColor: string;
  fillText(text: string, x: number, y: number): void;
  strokeText(text: string, x: number, y: number): void;
  save?(): void;
  restore?(): void;
  beginPath?(): void;
  rect?(x: number, y: number, w: number, h: number): void;
  clip?(): void;
}

/** A rect in surface pixels. */
export interface SurfaceRect {
  x: number;
  y: number;
  w: number;
  h: number;
}

/** A label box (layout pixels) lies over one of the hatched blocks. */
export function overHatch(layout: TreemapLayout, inSet: readonly number[], box: { x: number; y: number; w: number; h: number }): boolean {
  return inSet.some(
    (i) => layout.x[i]! < box.x + box.w && box.x < layout.x[i]! + layout.w[i]! && layout.y[i]! < box.y + box.h && box.y < layout.y[i]! + layout.h[i]!,
  );
}

/** The hatched blocks that meet a rect of the surface, in surface pixels. */
export function hatchUnder(layout: TreemapLayout, inSet: readonly number[], r: SurfaceRect, s: { sx: number; sy: number }): SurfaceRect[] {
  const out: SurfaceRect[] = [];
  for (const i of inSet) {
    const x = layout.x[i]! * s.sx;
    const y = layout.y[i]! * s.sy;
    const w = layout.w[i]! * s.sx;
    const h = layout.h[i]! * s.sy;
    if (x < r.x + r.w && r.x < x + w && y < r.y + r.h && r.y < y + h) out.push({ x, y, w, h });
  }
  return out;
}

/** How far the plate of a region name reaches outside its box; within the halo reach, so the name canvas holds it. */
const PLATE_MARGIN = 3;

/** How far the halo of a name reaches outside its box. */
export function haloReach(halo: NameHalo, size: number): number {
  return Math.ceil(halo.stroke / 2 + 1.5 * Math.max(halo.blur, halo.grow * size) + 2);
}

/**
 * A region name and its size figure, centred on cx; dy moves them with a stretched layout.
 * Over a hatched block of the delete set (onHatch) they lie on a paper plate, as the file labels there do.
 * Given the hatched rects (surface pixels), the plate covers only them: over the veil of sheet II a
 * whole plate would stand out as a box.
 */
export function paintName(
  g: NameContext,
  l: RegionLabel,
  cx: number,
  dy: number,
  theme: MapTheme,
  ratio: number,
  onHatch: boolean | readonly SurfaceRect[] = false,
  age = false,
): void {
  if (onHatch !== false && (onHatch === true || onHatch.length > 0)) {
    const m = PLATE_MARGIN;
    const clip = onHatch !== true;
    if (clip) {
      g.save?.();
      g.beginPath?.();
      for (const r of onHatch) g.rect?.(r.x, r.y, r.w, r.h);
      g.clip?.();
    }
    g.fillStyle = theme.paperAlpha(PLATE_ALPHA);
    g.fillRect(cx - l.box.w / 2 - m, l.box.y + dy - m, l.box.w + 2 * m, l.box.h + 2 * m);
    if (clip) g.restore?.();
  }
  g.textAlign = "center";
  g.lineJoin = "round";
  const snap = (n: number) => Math.round(n * ratio) / ratio;
  const write = (text: string, face: string, dx: number, y: number) => {
    g.font = face;
    if (age) {
      g.lineWidth = 2.2;
      g.strokeStyle = theme.paperAlpha(0.78);
      g.strokeText(text, snap(cx + dx), snap(y + dy));
    }
    g.fillStyle = theme.inkHex;
    g.fillText(text, snap(cx + dx), snap(y + dy));
  };
  write(l.text, l.font, l.nameOffset ?? 0, l.y);
  write(l.fig, l.figFont, l.figureOffset ?? 0, l.figY);
}

/**
 * Draws the tabs, file names and size figures (not the region names, which
 * have their own layer). Text is drawn at the device scale only, so it stays
 * sharp and undistorted when the layout is stretched; positions follow the stretch.
 */
export function paintLabels(
  ctx: LabelContext,
  layout: TreemapLayout,
  labels: readonly MapLabel[],
  palette: Palette,
  plan: Pick<DrawPlan, "main" | "colouring" | "inSet">,
  scale: Stretch,
  layer: LabelLayer | null = null,
): number {
  const theme = palette.map;
  const dark = theme.scheme === "dark";
  const { sx, sy, ratio } = scale;
  const px = 1 / ratio;
  // Whole device pixels, as for the blocks (see draw).
  const snap = (v: number) => Math.round(v * ratio) / ratio;
  const hatched = new Set(plan.inSet);
  const fileInk = (slot: number) => plan.colouring.ink(plan.colouring.classOf(layout, slot));
  // On a block of the delete set, a plate of paper under the name and the size keeps them readable over the hatch.
  const plate = (slot: number, x: number, y: number, w: number, h: number) => {
    if (!hatched.has(slot)) return;
    ctx.fillStyle = theme.paperAlpha(PLATE_ALPHA);
    ctx.fillRect(snap(x), snap(y), snap(w), snap(h));
  };
  ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
  ctx.textBaseline = "alphabetic";
  let drawn = 0;
  for (const l of labels) {
    if (layer && (l.type === "tab") !== (layer.part === "over")) continue;
    if (l.type === "tab") {
      const b = { x: snap(l.box.x * sx), y: snap(l.box.y * sy), w: snap(l.box.w), h: snap(l.box.h) };
      const fill = plan.colouring.mode === "age" ? theme.paper : plan.colouring.ink(plan.main[l.slot]!).fill;
      const veiled = layer?.veiled(l.slot) ?? false;
      const mix = dark ? 0.64 : 0.55;
      ctx.fillStyle = mixOklab(fill, theme.paper, veiled ? mix + (1 - mix) * SET_VEIL_ALPHA : mix);
      ctx.fillRect(b.x, b.y, b.w, b.h);
      ctx.fillStyle = theme.ink(dark ? 0.45 : 0.6);
      ctx.fillRect(l.edge === "right" ? b.x : b.x + b.w - px, b.y, px, b.h);
      ctx.fillRect(b.x, b.y + b.h - px, b.w, px);
      if (l.edge === "low") ctx.fillRect(b.x, b.y, b.w, px);
      const pad = l.pad ?? 5;
      ctx.textAlign = "left";
      ctx.font = l.font;
      ctx.fillStyle = theme.inkHex;
      (l.lines ?? [l.text]).forEach((line, i) => ctx.fillText(line, snap(b.x + pad), snap(b.y + 13 + 14 * i)));
      if (l.fig) {
        ctx.font = l.figFont;
        ctx.textAlign = "right";
        ctx.fillStyle = theme.ink(0.85);
        ctx.fillText(l.fig, snap(b.x + b.w - pad), snap(b.y + 13));
      }
      drawn++;
    } else if (l.type === "file") {
      const cx = snap(l.x * sx);
      const top = snap(l.top + (l.box.y + l.box.h / 2) * (sy - 1));
      if (hatched.has(l.slot)) {
        ctx.font = l.figFont;
        const w = Math.max(l.box.w, l.fig ? ctx.measureText(l.fig).width + 8 : 0);
        plate(l.slot, cx - w / 2, top - 2, w, l.box.h);
      }
      if (l.entity && !hatched.has(l.slot)) {
        // A named place across its block: on a plate of paper, as a name on a printed map stands clear of the ground.
        ctx.fillStyle = theme.paperAlpha(dark ? 0.72 : 0.8);
        ctx.fillRect(snap(cx - l.box.w / 2), snap(top - 2), snap(l.box.w), snap(l.box.h));
      }
      ctx.textAlign = "center";
      ctx.font = l.font;
      ctx.fillStyle = hatched.has(l.slot) || l.entity ? theme.ink(dark ? 0.97 : 0.9) : fileInk(l.slot).name;
      l.lines.forEach((s, i) => ctx.fillText(s, cx, snap(top + l.lineHeight * (i + 1) - 4)));
      if (l.fig) {
        ctx.font = l.figFont;
        ctx.fillStyle = hatched.has(l.slot) ? plateFigureInk(theme) : l.entity ? theme.ink(dark ? 0.8 : 0.62) : fileInk(l.slot).figure;
        ctx.fillText(l.fig, cx, snap(top + l.lines.length * l.lineHeight + 10));
      }
      drawn++;
    } else if (l.type === "figure") {
      const y = snap(l.y + (l.box.y + l.box.h / 2) * (sy - 1));
      plate(l.slot, l.x * sx - l.box.w / 2, y - 12, l.box.w, l.box.h);
      ctx.textAlign = "center";
      ctx.font = l.font;
      ctx.fillStyle = hatched.has(l.slot) ? plateFigureInk(theme) : fileInk(l.slot).figure;
      ctx.fillText(l.text, snap(l.x * sx), y);
      drawn++;
    }
  }
  ctx.textAlign = "left";
  return drawn;
}

/** Sheet II draws the labels in two parts: file names and figures under the veil, tabs over it. */
export interface LabelLayer {
  part: "under" | "over";
  /** The block of the folder of a tab lies under the veil. */
  veiled(slot: number): boolean;
}

/**
 * The veil of sheet II in one even-odd path: the whole map, cut at each
 * block where the set starts and filled again where a kept item starts inside
 * it, so each place is one rect whatever lies inside it.
 */
export function setVeilPath(path: { rect(x: number, y: number, w: number, h: number): void }, layout: TreemapLayout, box: Boxes, marks: Uint8Array | null, width: number, height: number): number {
  path.rect(0, 0, width, height);
  let cuts = 0;
  if (!marks) return cuts;
  for (let i = 0; i < layout.count; i++) {
    const inSet = marks[i] === SetMark.In;
    const above = i > 0 && marks[layout.parent[i]!] === SetMark.In;
    if (inSet === above) continue;
    path.rect(box.x[i]!, box.y[i]!, box.w[i]!, box.h[i]!);
    cuts++;
  }
  return cuts;
}

export interface Sides {
  top: boolean;
  right: boolean;
  bottom: boolean;
  left: boolean;
}

/** The sides of a kept block that get a dash: those that do not lie on the edge of the map (within `tol` device pixels). */
export function keptSides(b: SurfaceRect, map: SurfaceRect, tol: number): Sides {
  return {
    top: b.y - map.y > tol,
    right: map.x + map.w - (b.x + b.w) > tol,
    bottom: map.y + map.h - (b.y + b.h) > tol,
    left: b.x - map.x > tol,
  };
}

/**
 * The outline of a kept block, `inset` inside it, as paths: a whole rect when all four sides are
 * drawn (the dash pattern as it was), otherwise each run of drawn sides as one line, clockwise.
 */
export function keptOutline(path: Pick<Path2D, "rect" | "moveTo" | "lineTo">, b: SurfaceRect, inset: number, sides: Sides): void {
  const x0 = b.x + inset;
  const y0 = b.y + inset;
  const x1 = b.x + b.w - inset;
  const y1 = b.y + b.h - inset;
  if (x1 <= x0 || y1 <= y0) return;
  const on = [sides.top, sides.right, sides.bottom, sides.left];
  if (on.every(Boolean)) {
    path.rect(x0, y0, x1 - x0, y1 - y0);
    return;
  }
  const corner = [
    [x0, y0],
    [x1, y0],
    [x1, y1],
    [x0, y1],
  ] as const;
  for (let k = 0; k < 4; k++) {
    if (!on[k] || on[(k + 3) % 4]) continue;
    path.moveTo(...corner[k]!);
    for (let j = k; on[j % 4]; j++) path.lineTo(...corner[(j + 1) % 4]!);
  }
}

interface NameCanvas {
  slot: number;
  el: HTMLCanvasElement;
  box: Box;
}

function overlapsName(a: Box, b: Box): boolean {
  return a.x < b.x + b.w + 2 && b.x < a.x + a.w + 2 && a.y < b.y + b.h + 2 && b.y < a.y + a.h + 2;
}

/** An outline crossing a title hides the title. A frame outside it leaves it intact. */
export function cutsName(frame: Box | null, title: Box): boolean {
  if (!frame || !overlapsName(frame, title)) return false;
  return frame.x + 2 > title.x || frame.y + 2 > title.y ||
    frame.x + frame.w - 2 < title.x + title.w || frame.y + frame.h - 2 < title.y + title.h;
}

/** Hover and removal use separate layers so moving the pointer never redraws the map. */
export class Canvas2DRenderer implements TreemapRenderer {
  readonly element: HTMLElement;
  private readonly base: HTMLCanvasElement;
  private readonly overlay: HTMLCanvasElement;
  private readonly removalLayer: HTMLCanvasElement;
  private readonly plate: HTMLElement;
  private readonly plateName: HTMLElement;
  private readonly plateLines: HTMLElement;
  private readonly plateFill: HTMLElement;
  private plateKey = "";
  private plateFonts: { title: string; detail: string } | null = null;
  /** The erased look of each place in work, by slot and size; dropped with the layout, the size or the palette. */
  private gonePictures = new Map<string, HTMLCanvasElement>();
  private readonly seams: HTMLCanvasElement;
  /** A copy of the map (names included) before a change of the colour mode or of the folder, fading out on top of the new one. */
  private readonly crossfade: HTMLCanvasElement;
  private readonly names: HTMLElement;
  private readonly baseCtx: CanvasRenderingContext2D;
  private readonly overlayCtx: CanvasRenderingContext2D;
  private readonly removalCtx: CanvasRenderingContext2D;
  private removalView: RemovalView | null = null;
  private tweens = new Map<number, Tween>();
  private wipeFrame = 0;
  private box: Boxes | null = null;
  private targets: NameTarget[] = [];
  private drawnLabels: ReturnType<typeof labelBoxes> = [];
  private indexLabels: readonly MapLabel[] = [];
  private folders = new Set<number>();
  private width = 0;
  private height = 0;
  private ratio = 1;
  private layout: TreemapLayout | null = null;
  private plan: DrawPlan | null = null;
  private marks: Highlight = NO_HIGHLIGHT;
  private palette: Palette | null = null;
  private nameCanvases: NameCanvas[] = [];
  private readonly obstacles: Record<"plate" | "preview", Box | null> = { plate: null, preview: null };
  // A transient hover may obscure a title, never decide the next hit at the same point.
  private readonly blockedNames = new Set<number>();
  private readonly widths = new Map<string, number>();
  private readonly hatches = new Map<string, CanvasPattern | null>();
  private readonly placements = new WeakMap<TreemapLayout, { fonts: string; plan: LabelPlan }>();
  private colour: DrawOptions["colour"] = "place";
  private look: DrawOptions["look"] = null;
  private focusBatches: { plan: DrawPlan; focus: number; batches: { color: string; slots: number[] }[] } | null = null;
  private readonly band: HTMLCanvasElement;
  private bandKey = "";
  /** Time of the last band paint, for ?debug=1 (window.maiorRenderer.bandMs). */
  bandMs = 0;
  /** Draws of the whole map so far, for ?debug=1: a hover must not add one. */
  drawCount = 0;

  constructor(private readonly doc: Document = document) {
    this.element = doc.createElement("div");
    this.element.className = "map-surface";
    this.base = doc.createElement("canvas");
    this.names = doc.createElement("div");
    this.names.className = "map-names";
    this.overlay = doc.createElement("canvas");
    this.overlay.className = "map-overlay";
    this.seams = doc.createElement("canvas");
    this.seams.className = "map-seams";
    this.crossfade = doc.createElement("canvas");
    this.crossfade.className = "map-fade";
    this.removalLayer = doc.createElement("canvas");
    this.removalLayer.className = "map-removal";
    this.plate = doc.createElement("div");
    this.plate.className = "map-plate";
    this.plate.hidden = true;
    this.plateName = doc.createElement("span");
    this.plateName.className = "map-plate-name";
    this.plateLines = doc.createElement("span");
    this.plateLines.className = "map-plate-detail";
    const rule = doc.createElement("span");
    rule.className = "map-plate-rule";
    this.plateFill = doc.createElement("span");
    this.plateFill.className = "map-plate-fill";
    rule.append(this.plateFill);
    this.plate.append(this.plateName, this.plateLines, rule);
    this.band = doc.createElement("canvas");
    this.band.className = "map-band";
    this.element.append(this.base, this.removalLayer, this.band, this.names, this.crossfade, this.overlay, this.plate);
    this.baseCtx = context(this.base);
    this.overlayCtx = context(this.overlay);
    this.removalCtx = context(this.removalLayer);
  }

  resize(width: number, height: number, pixelRatio: number): void {
    this.width = width;
    this.height = height;
    this.ratio = pixelRatio;
    this.gonePictures.clear();
    // A picture that fades out keeps fading, scaled to the new size.
    const fading = this.crossfade.classList.contains("is-held") || this.crossfade.classList.contains("is-fading");
    let held: HTMLCanvasElement | null = null;
    if (fading && this.crossfade.width > 1) {
      held = this.doc.createElement("canvas");
      held.width = this.crossfade.width;
      held.height = this.crossfade.height;
      held.getContext("2d")?.drawImage(this.crossfade, 0, 0);
    }
    this.bandKey = "";
    for (const canvas of [this.base, this.removalLayer, this.overlay, this.seams, this.crossfade, this.band]) {
      canvas.width = Math.max(1, Math.round(width * pixelRatio));
      canvas.height = Math.max(1, Math.round(height * pixelRatio));
      canvas.style.width = `${canvas.width / pixelRatio}px`;
      canvas.style.height = `${canvas.height / pixelRatio}px`;
    }
    if (held) this.crossfade.getContext("2d")?.drawImage(held, 0, 0, this.crossfade.width, this.crossfade.height);
  }

  /** Text widths, cached by font and text; names repeat between draws. */
  readonly measure: Measure = (font, text) => {
    const key = `${font}\n${text}`;
    let w = this.widths.get(key);
    if (w === undefined) {
      if (this.widths.size > 50000) this.widths.clear();
      this.baseCtx.font = font;
      w = this.baseCtx.measureText(text).width;
      this.widths.set(key, w);
    }
    return w;
  };

  /** The label placement of a layout, computed once per layout and font set. */
  labelPlan(layout: TreemapLayout, theme: MapTheme): { plan: LabelPlan; ms: number } {
    const fonts = `${theme.serif}|${theme.sans}`;
    const cached = this.placements.get(layout);
    if (cached && cached.fonts === fonts) return { plan: cached.plan, ms: 0 };
    const start = performance.now();
    const plan = placeLabels(layout, this.measure, { serif: theme.serif, sans: theme.sans });
    this.placements.set(layout, { fonts, plan });
    span("place", start);
    return { plan, ms: performance.now() - start };
  }

  draw(layout: TreemapLayout | null, palette: Palette, options: DrawOptions): DrawStats {
    const start = performance.now();
    if (palette !== this.palette) {
      this.hatches.clear();
      this.gonePictures.clear();
      this.plateFonts = null;
    }
    if (
      layout &&
      this.layout &&
      (options.colour !== this.colour ||
        (options.look ?? null) !== this.look ||
        (layout !== this.layout && (layout.rootId !== this.layout.rootId || layout.scanId !== this.layout.scanId)))
    ) {
      this.holdForFade();
    }
    // The delete marks name slots of the drawn layout; the map view gives them again for a new one.
    if (layout !== this.layout) this.dropRemoval();
    this.colour = options.colour;
    this.look = options.look ?? null;
    this.drawCount++;
    this.indexLabels = [];
    this.folders.clear();
    this.box = null;
    this.layout = layout;
    this.palette = palette;
    this.plan = null;
    this.focusBatches = null;
    this.targets = [];
    this.drawnLabels = [];
    const ctx = this.baseCtx;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.clearRect(0, 0, this.base.width, this.base.height);
    let labels = 0;
    let placeMs = 0;
    const regions: RegionLabel[] = [];
    if (layout && layout.count > 0) {
      const marks = options.setMarks ?? null;
      // A map of only the set is the set all over: no hatch.
      const plan = buildPlan(layout, palette, options.colour, this.look === "only" ? null : marks);
      this.plan = plan;
      const s = this.stretch(layout);
      // Whole device pixels only: a partly covered pixel comes out differently on the GPU and the
      // CPU path of the browser, and the browser picks one at run time.
      const box = deviceBoxes(layout, s.ratio * s.sx, s.ratio * s.sy);
      this.box = box;
      ctx.fillStyle = palette.map.paper;
      ctx.fillRect(0, 0, this.base.width, this.base.height);
      for (const batch of [...plan.grounds, ...plan.blocks]) {
        ctx.fillStyle = batch.color;
        fillSlots(ctx, box, batch.slots);
      }
      for (const batch of plan.leaves) {
        ctx.fillStyle = batch.ink.fill;
        fillSlots(ctx, box, batch.slots);
      }
      for (const batch of plan.small) {
        ctx.fillStyle = batch.color;
        fillSlots(ctx, box, batch.slots);
      }
      const placement = this.labelPlan(layout, palette.map);
      placeMs = placement.ms;
      this.indexLabels = placement.plan.labels;
      for (const l of this.indexLabels) if (l.type === "region" || l.type === "tab") this.folders.add(l.slot);
      const placed = options.labels ? placement : null;
      const setHatch = plan.inSet.length > 0 ? this.hatch(palette.map.setHatch) : null;
      if (setHatch) {
        ctx.fillStyle = setHatch;
        fillSlots(ctx, box, plan.inSet);
      }
      paintSeams(context(this.seams), this.base.width, this.base.height, layout, box, palette.map, s, placed?.plan.labels ?? []);
      ctx.drawImage(this.seams, 0, 0);
      const veil = this.look === "disk";
      let layer: LabelLayer | null = null;
      if (veil) {
        if (placed) {
          layer = { part: "under", veiled: (slot) => marks?.[slot] !== SetMark.In };
          labels += paintLabels(ctx, layout, placed.plan.labels, palette, plan, s, layer);
          layer = { ...layer, part: "over" };
        }
        ctx.setTransform(1, 0, 0, 1, 0, 0);
        ctx.fillStyle = palette.map.paperAlpha(SET_VEIL_ALPHA);
        ctx.beginPath();
        setVeilPath(ctx, layout, box, marks, this.base.width, this.base.height);
        ctx.fill("evenodd");
      }
      if (plan.kept.length > 0) {
        // A kept item of the set: no hatch, a dashed hairline of ink inside its block, clear of the folder line on
        // its edge (ink on ink would hide it); over the veil of sheet II.
        const d = Math.max(1, Math.round(s.ratio));
        const inset = 2 * d + d / 2;
        ctx.save();
        ctx.strokeStyle = palette.map.ink(0.9);
        ctx.lineWidth = d;
        ctx.setLineDash([3 * d, 2 * d]);
        ctx.beginPath();
        const mapEdge = { x: box.x[0]!, y: box.y[0]!, w: box.w[0]!, h: box.h[0]! };
        for (const i of plan.kept) {
          const own = { x: box.x[i]!, y: box.y[i]!, w: box.w[i]!, h: box.h[i]! };
          keptOutline(ctx, own, inset, keptSides(own, mapEdge, 1.5));
        }
        ctx.stroke();
        ctx.restore();
      }
      if (placed) {
        labels += paintLabels(ctx, layout, placed.plan.labels, palette, plan, s, layer);
        for (const l of placed.plan.labels) if (l.type === "region") regions.push(l);
        this.targets = nameTargets(placed.plan.labels, s);
        this.drawnLabels = labelBoxes(placed.plan.labels, s);
      }
    }
    this.paintNames(regions, palette);
    labels += regions.length;
    this.paintRemovalLayer(performance.now());
    this.bandKey = "";
    this.paintBands();
    this.drawMarks();
    this.startFade();
    span("draw", start);
    return { ms: performance.now() - start, placeMs, labels };
  }

  highlight(marks: Highlight): void {
    const prev = this.marks;
    this.marks = marks;
    // Only the pointer or the tooltip moved: the marks and the tabs stay.
    if (marks.hover === prev.hover && marks.selected === prev.selected && marks.focus === prev.focus) return;
    this.paintBands();
    this.drawMarks();
  }

  removal(view: RemovalView | null): void {
    const now = performance.now();
    const reduced = this.doc.defaultView?.matchMedia?.("(prefers-reduced-motion: reduce)").matches ?? false;
    this.tweens = nextTweens(this.tweens, view?.places ?? [], now, reduced);
    this.removalView = view;
    this.paintRemovalLayer(now);
    // The marks keep out of the erased parts, which grow with each progress.
    if (this.marks.hover > 0 || this.marks.selected > 0) this.drawMarks();
    if ([...this.tweens.values()].some((t) => !tweenDone(t, now)) && this.wipeFrame === 0) {
      const step = () => {
        const at = performance.now();
        this.paintRemovalLayer(at);
        const moving = [...this.tweens.values()].some((t) => !tweenDone(t, at));
        this.wipeFrame = moving ? requestAnimationFrame(step) : 0;
      };
      this.wipeFrame = requestAnimationFrame(step);
    }
  }

  labelBoxes(): readonly { slot: number; type?: string; box: { x: number; y: number; w: number; h: number }; full?: boolean }[] {
    return this.drawnLabels;
  }

  removalAt(x: number, y: number): "erased" | "working" | null {
    const { layout, removalView } = this;
    if (!layout || !removalView || removalView.places.length === 0) return null;
    const s = this.stretch(layout);
    return removalAt(layout, removalView.places, x / s.sx, y / s.sy);
  }

  nameAt(x: number, y: number): number {
    const slot = nameAt(this.targets, x, y);
    return this.blockedNames.has(slot) ? -1 : slot;
  }

  obstruction(layer: "plate" | "preview", box: Box | null): void {
    this.obstacles[layer] = box;
    this.updateNames();
  }

  private updateNames(): void {
    const { box, ratio, marks, obstacles } = this;
    if (!box || !this.nameCanvases.length) return;
    const frame = (i: number) => i <= 0 || i >= box.x.length ? null : {
      x: box.x[i]! / ratio, y: box.y[i]! / ratio, w: box.w[i]! / ratio, h: box.h[i]! / ratio,
    };
    const hot = frame(marks.hover);
    const pick = frame(marks.selected);
    for (const n of this.nameCanvases) {
      const blocked = cutsName(pick, n.box) || cutsName(obstacles.preview, n.box) ||
        (obstacles.plate !== null && overlapsName(obstacles.plate, n.box));
      if (blocked) this.blockedNames.add(n.slot);
      else this.blockedNames.delete(n.slot);
      const aimed = marks.hover === n.slot;
      n.el.classList.toggle("is-aimed", aimed && !blocked);
      n.el.classList.toggle("is-faded", blocked || (!aimed && cutsName(hot, n.box)));
    }
  }

  mapLabels(): readonly MapLabel[] {
    return this.indexLabels;
  }

  destroy(): void {
    cancelAnimationFrame(this.wipeFrame);
    this.element.remove();
  }

  private dropRemoval(): void {
    this.removalView = null;
    this.tweens = new Map();
    this.gonePictures.clear();
  }

  /** The erased look of a place in device pixels, drawn once per place and size. */
  private gonePicture(slot: number, box: Box): HTMLCanvasElement | null {
    const { layout, palette } = this;
    if (!layout || !palette) return null;
    const key = `${slot}|${box.x},${box.y},${box.w},${box.h}`;
    let c = this.gonePictures.get(key);
    if (!c) {
      c = this.doc.createElement("canvas");
      c.width = Math.max(1, box.w);
      c.height = Math.max(1, box.h);
      const g = c.getContext("2d");
      if (!g) return null;
      const s = this.stretch(layout);
      paintGonePicture(g, layout, slot, box, palette.map, { kx: s.ratio * s.sx, ky: s.ratio * s.sy });
      this.gonePictures.set(key, c);
    }
    return c;
  }

  /** The delete layer, the faint names of removed places and the plate, for the drawn layout. */
  private paintRemovalLayer(now: number): void {
    const ctx = this.removalCtx;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.clearRect(0, 0, this.removalLayer.width, this.removalLayer.height);
    const { layout, palette } = this;
    const view = layout && palette ? this.removalView : null;
    const erased = view ? inRemoved(layout!, view.places, this.nameCanvases.map((n) => n.slot)) : new Set<number>();
    for (const n of this.nameCanvases) n.el.classList.toggle("is-erased", erased.has(n.slot));
    if (!view || !layout || !palette) {
      this.plate.hidden = true;
      return;
    }
    const s = this.stretch(layout);
    if (view.places.length > 0) {
      const share = (p: { slot: number; share: number }) => {
        const t = this.tweens.get(p.slot);
        return t ? tweenAt(t, now) : p.share;
      };
      const scale = { kx: s.ratio * s.sx, ky: s.ratio * s.sy, ratio: s.ratio };
      paintRemoval(ctx, layout, view.places, share, palette.map, scale, (slot, box) => this.gonePicture(slot, box));
    }
    this.placePlate(view.plate, layout, s);
  }

  /**
   * The plate of the item in work at the corner where its erased part starts:
   * lower left on a wide block (the wipe runs from the left), upper left on a
   * tall one (from the top). Its width is set from the totals, so it keeps
   * its size while the numbers grow; it is rebuilt only when a text changes.
   */
  private placePlate(plate: RemovalPlate | null, layout: TreemapLayout, s: Stretch): void {
    const box = plate ? { x: layout.x[plate.slot]! * s.sx, y: layout.y[plate.slot]! * s.sy, w: layout.w[plate.slot]! * s.sx, h: layout.h[plate.slot]! * s.sy } : null;
    const fonts = plate ? this.plateFontsNow() : null;
    const measure = (text: string) => (fonts ? this.measure(fonts.detail, text.replace(/\d/g, "0")) + 0.5 : text.length * 7);
    const fit = plate && box ? plateFit(plate, box, measure) : null;
    this.plate.hidden = fit === null;
    if (!plate || !box || !fit) return;
    const title = `Deleting ${plate.name}`;
    let inner = 0;
    for (const line of fit.lines) inner = Math.max(inner, lineSpanWidths(line, measure).reduce((a, b) => a + b, 0));
    if (fonts) inner = Math.max(inner, this.measure(fonts.title, title));
    inner = Math.ceil(Math.min(fit.width, inner)) + 1;
    const key = `${title}|${inner}|${fit.lines.map(plainLine).join("/")}`;
    if (key !== this.plateKey) {
      this.plateKey = key;
      this.plateName.textContent = title;
      const rows = fit.lines.map((line) => {
        const row = this.doc.createElement("span");
        row.className = "map-plate-line";
        const widths = lineSpanWidths(line, measure);
        line.forEach((span, k) => {
          const el = this.doc.createElement("span");
          el.textContent = span.text;
          // A figure keeps its width so the text after it stays still; at the start of a line nothing needs it.
          if (span.reserve && k > 0) {
            el.className = "map-plate-figure";
            el.style.width = `${Math.ceil(widths[k]!)}px`;
          }
          row.append(el);
        });
        return row;
      });
      this.plateLines.replaceChildren(...rows);
      this.plate.style.width = `${inner + 2 * PLATE.padX}px`;
    }
    this.plateFill.style.transform = `scaleX(${Math.min(1, Math.max(0, plate.share))})`;
    const wide = box.w >= box.h;
    this.plate.classList.toggle("is-top", !wide);
    this.plate.style.left = `${box.x + PLATE.margin}px`;
    this.plate.style.top = `${wide ? box.y + box.h - PLATE.margin : box.y + PLATE.margin}px`;
  }

  /** The fonts of the plate as the page styles them, read once per palette. */
  private plateFontsNow(): { title: string; detail: string } | null {
    if (this.plateFonts) return this.plateFonts;
    const view = this.doc.defaultView;
    if (!view?.getComputedStyle || !this.plate.isConnected) return null;
    const font = (el: Element) => {
      const c = view.getComputedStyle(el);
      return c.fontFamily ? `${c.fontWeight || "400"} ${c.fontSize || "12px"} ${c.fontFamily}` : "";
    };
    const hidden = this.plate.hidden;
    this.plate.hidden = false;
    const fonts = { title: font(this.plateName), detail: font(this.plateLines) };
    this.plate.hidden = hidden;
    if (!fonts.title || !fonts.detail) return null;
    this.plateFonts = fonts;
    return fonts;
  }

  /** Copies the map as it is, names included, to fade it out over the next draw: never a frame without a whole picture. */
  private holdForFade(): void {
    const g = this.crossfade.getContext("2d");
    if (!g) return;
    g.setTransform(1, 0, 0, 1, 0, 0);
    g.clearRect(0, 0, this.crossfade.width, this.crossfade.height);
    g.drawImage(this.base, 0, 0);
    g.drawImage(this.removalLayer, 0, 0);
    for (const n of this.nameCanvases) {
      if (n.el.classList.contains("is-faded")) continue;
      const r = this.ratio;
      g.globalAlpha = n.el.classList.contains("is-erased") ? ERASED_NAME_ALPHA : 1;
      g.drawImage(n.el, parseFloat(n.el.style.left) * r, parseFloat(n.el.style.top) * r, n.el.width, n.el.height);
    }
    g.globalAlpha = 1;
    this.crossfade.classList.remove("is-fading");
    this.crossfade.classList.add("is-held");
  }

  private startFade(): void {
    if (!this.crossfade.classList.contains("is-held")) return;
    // A style read between the two classes makes the browser start the transition from full opacity.
    void this.crossfade.getBoundingClientRect();
    this.crossfade.classList.replace("is-held", "is-fading");
  }

  private stretch(layout: TreemapLayout): Stretch {
    return {
      sx: layout.width > 0 ? this.width / layout.width : 1,
      sy: layout.height > 0 ? this.height / layout.height : 1,
      ratio: this.ratio,
    };
  }

  /** Per-name layers stay legible through removal and map transitions. */
  private paintNames(regions: readonly RegionLabel[], palette: Palette): void {
    const layout = this.layout;
    this.nameCanvases = [];
    this.blockedNames.clear();
    if (!layout || regions.length === 0) {
      this.names.replaceChildren();
      return;
    }
    const theme = palette.map;
    const s = this.stretch(layout);
    const dpr = s.ratio;
    const out: HTMLCanvasElement[] = [];
    for (const l of regions) {
      const pad = haloReach(NAME_HALO[theme.scheme], l.size);
      const cx = l.x * s.sx;
      const dy = (l.box.y + l.box.h / 2) * (s.sy - 1);
      // Fractional display scales otherwise resample the small name canvases.
      const box = { x: cx - l.box.w / 2, y: l.box.y + dy, w: l.box.w, h: l.box.h };
      const X = Math.floor((box.x - pad) * dpr) / dpr;
      const Y = Math.floor((box.y - pad) * dpr) / dpr;
      const w = Math.ceil((box.w + 2 * pad) * dpr) / dpr;
      const h = Math.ceil((box.h + 2 * pad) * dpr) / dpr;
      const c = this.doc.createElement("canvas");
      c.className = "map-name";
      c.width = Math.max(1, Math.round(w * dpr));
      c.height = Math.max(1, Math.round(h * dpr));
      c.style.left = `${X}px`;
      c.style.top = `${Y}px`;
      c.style.width = `${w}px`;
      c.style.height = `${h}px`;
      const g = c.getContext("2d");
      if (g) {
        g.setTransform(dpr, 0, 0, dpr, -X * dpr, -Y * dpr);
        const inSet = this.plan?.inSet ?? [];
        const onHatch = this.look === "disk" ? hatchUnder(layout, inSet, { x: X, y: Y, w, h }, s) : overHatch(layout, inSet, l.box);
        paintName(g, l, cx, dy, theme, dpr, onHatch, this.colour === "age");
      }
      out.push(c);
      this.nameCanvases.push({ slot: l.slot, el: c, box });
    }
    this.names.replaceChildren(...out);
  }

  /** The diagonal hatch of the delete set, in device pixels: a line with a thin halo on one side; null where patterns fail. */
  private hatch(ink: { line: string; halo: string }): CanvasPattern | null {
    const key = `${ink.line}/${ink.halo}/${this.ratio}`;
    if (this.hatches.has(key)) return this.hatches.get(key)!;
    const s = Math.round(SET_HATCH_STEP * this.ratio);
    const tile = this.doc.createElement("canvas");
    tile.width = tile.height = s;
    const t = tile.getContext("2d");
    let pattern: CanvasPattern | null = null;
    if (t) {
      const stroke = (color: string, width: number, shift: number) => {
        t.strokeStyle = color;
        t.lineWidth = width;
        t.lineCap = "square";
        t.beginPath();
        for (const o of [-s, 0, s]) {
          t.moveTo(o - 1 + shift, s + 1 + shift);
          t.lineTo(o + s + 1 + shift, -1 + shift);
        }
        t.stroke();
      };
      const line = Math.max(1, 1.3 * this.ratio);
      stroke(ink.halo, Math.max(1, 0.7 * this.ratio), line);
      stroke(ink.line, line, 0);
      pattern = this.baseCtx.createPattern(tile, "repeat");
    }
    this.hatches.set(key, pattern);
    return pattern;
  }

  private paintBands(): void {
    const { layout, palette, marks } = this;
    if (!layout || !palette) {
      this.band.classList.remove("is-on");
      return;
    }
    const slot = glowFolder(layout, this.folders, marks.hover);
    const slots = slot > 0 && Math.min(layout.w[slot]!, layout.h[slot]!) >= 24 ? [slot] : [];
    const key = slots.join();
    this.band.classList.toggle("is-on", slots.length > 0);
    if (!slots.length || this.bandKey === key) return;
    this.bandKey = key;
    const start = performance.now();
    const g = context(this.band);
    const s = this.stretch(layout);
    g.setTransform(1, 0, 0, 1, 0, 0);
    g.clearRect(0, 0, this.band.width, this.band.height);
    g.setTransform(s.ratio, 0, 0, s.ratio, 0, 0);
    const rects = slots.map((i) => ({ x: layout.x[i]! * s.sx, y: layout.y[i]! * s.sy, w: layout.w[i]! * s.sx, h: layout.h[i]! * s.sy }));
    // Tags have opaque paper. Region names are already above this layer:
    // clipping out their bounds cuts a rectangular notch into the glow.
    const holes = this.drawnLabels.filter((l) => l.type === "tab").map((l) => l.box);
    const theme = palette.map;
    paintFeather(g, { wash: theme.scheme === "dark" ? theme.ink(0.35) : theme.paperAlpha(0.68) }, rects, holes, s.ratio);
    this.bandMs = performance.now() - start;
  }

  private drawMarks(): void {
    this.updateNames();
    const ctx = this.overlayCtx;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.clearRect(0, 0, this.overlay.width, this.overlay.height);
    const { layout, palette, plan } = this;
    if (!layout || !palette || !plan || !this.box) return;
    const theme = palette.map;
    const s = this.stretch(layout);
    const { hover, selected, focus } = this.marks;
    // Nothing is marked on what a running delete has erased.
    const erased = this.removalView ? erasedBoxes(layout, this.removalView.places) : [];
    ctx.save();
    if (erased.length > 0) {
      ctx.setTransform(s.ratio * s.sx, 0, 0, s.ratio * s.sy, 0, 0);
      ctx.beginPath();
      ctx.rect(0, 0, layout.width, layout.height);
      for (const e of erased) {
        ctx.rect(e.box.x, e.box.y, e.box.w, e.box.h);
        for (const k of e.kept) ctx.rect(k.x, k.y, k.w, k.h);
      }
      ctx.clip("evenodd");
    }
    if (focus !== null) {
      ctx.setTransform(s.ratio * s.sx, 0, 0, s.ratio * s.sy, 0, 0);
      this.drawFocus(ctx, layout, plan, palette, focus);
    }
    ctx.setTransform(s.ratio, 0, 0, s.ratio, 0, 0);
    const box = this.box;
    const outline = (slot: number, pick: boolean) => {
      if (slot <= 0 || slot >= layout.count || !layout.w[slot] || !layout.h[slot]) return;
      const x = box.x[slot]!, y = box.y[slot]!;
      const w = Math.max(1, box.w[slot]!), h = Math.max(1, box.h[slot]!);
      const stroke = pick && Math.min(w, h) > 6 ? Math.round(2 * s.ratio) : 1;
      const ink = pick ? theme.overprint : theme.inkHex;
      ctx.setTransform(1, 0, 0, 1, 0, 0);
      // Corner tags are opaque and remain clickable. Keep another item's
      // outline behind them, including the paper stroke around the ink.
      const bounds = { x: x / s.ratio, y: y / s.ratio, w: w / s.ratio, h: h / s.ratio };
      let clipped = false;
      for (const tag of this.drawnLabels) {
        if (tag.type !== "tab" || tag.slot === slot || !cutsName(bounds, tag.box)) continue;
        if (!clipped) {
          ctx.save();
          ctx.beginPath();
          ctx.rect(0, 0, this.overlay.width, this.overlay.height);
          clipped = true;
        }
        const b = tag.box;
        ctx.rect(Math.round(b.x * s.ratio), Math.round(b.y * s.ratio), Math.round(b.w * s.ratio), Math.round(b.h * s.ratio));
      }
      if (clipped) ctx.clip("evenodd");
      if (Math.min(w, h) <= stroke) {
        ctx.fillStyle = ink;
        ctx.fillRect(x, y, w, h);
      } else {
        const frame: [number, number, number, number] = [x + stroke / 2, y + stroke / 2, w - stroke, h - stroke];
        ctx.strokeStyle = theme.paperAlpha(0.9);
        ctx.lineWidth = stroke + 2;
        strokeBox(ctx, frame);
        ctx.strokeStyle = ink;
        ctx.lineWidth = stroke;
        strokeBox(ctx, frame);
      }
      if (clipped) ctx.restore();
    };
    outline(hover, false);
    outline(selected, true);
    ctx.restore();
  }

  /** Dims the map and paints the blocks of one class again on top, at full colour. */
  private drawFocus(ctx: CanvasRenderingContext2D, layout: TreemapLayout, plan: DrawPlan, palette: Palette, focus: number): void {
    ctx.fillStyle = palette.map.paperAlpha(0.78);
    ctx.fillRect(0, 0, layout.width, layout.height);
    if (this.focusBatches?.plan !== plan || this.focusBatches.focus !== focus) {
      const { colouring } = plan;
      const slots: number[] = [];
      for (let i = 1; i < layout.count; i++) {
        const leaf = layout.kind[i] !== Kind.Dir || layout.firstChild[i] === -1;
        if (leaf && colouring.classOf(layout, i) === focus) slots.push(i);
      }
      const batches = slots.length > 0 ? [{ color: colouring.ink(focus).fill, slots }] : [];
      this.focusBatches = { plan, focus, batches };
    }
    for (const batch of this.focusBatches.batches) {
      ctx.fillStyle = batch.color;
      fillSlots(ctx, layout, batch.slots);
    }
  }
}

/** Rects as x, y, w, h arrays: a layout, or its device boxes. */
export interface Boxes {
  x: ArrayLike<number>;
  y: ArrayLike<number>;
  w: ArrayLike<number>;
  h: ArrayLike<number>;
}

/**
 * The rects of a layout in whole device pixels for a scale of `kx`, `ky`
 * device pixels per layout pixel. Edges round from tenths of a layout
 * pixel, the unit of the server, so two rects that share an edge in the
 * layout share it here too: no gap and no overlap.
 */
export function deviceBoxes(layout: TreemapLayout, kx: number, ky: number): Boxes {
  const n = layout.count;
  const box = { x: new Int32Array(n), y: new Int32Array(n), w: new Int32Array(n), h: new Int32Array(n) };
  const edge = (v: number, k: number) => Math.round((Math.round(v * 10) * k) / 10);
  for (let i = 0; i < n; i++) {
    const x = layout.x[i]!;
    const y = layout.y[i]!;
    box.x[i] = edge(x, kx);
    box.y[i] = edge(y, ky);
    box.w[i] = edge(x + layout.w[i]!, kx) - box.x[i]!;
    box.h[i] = edge(y + layout.h[i]!, ky) - box.y[i]!;
  }
  return box;
}

/** The width of each span of a plate line: its text, or its reserve when wider. */
function lineSpanWidths(line: PlateLine, measure: (text: string) => number): number[] {
  return line.map((s) => Math.max(measure(s.text), s.reserve ? measure(s.reserve) : 0));
}

function fillSlots(ctx: CanvasRenderingContext2D, box: Boxes, slots: readonly number[]): void {
  ctx.beginPath();
  for (const i of slots) ctx.rect(box.x[i]!, box.y[i]!, box.w[i]!, box.h[i]!);
  ctx.fill();
}

function strokeBox(ctx: CanvasRenderingContext2D, [x, y, w, h]: [number, number, number, number]): void {
  if (w > 0 && h > 0) ctx.strokeRect(x, y, w, h);
}

function context(canvas: HTMLCanvasElement): CanvasRenderingContext2D {
  const ctx = canvas.getContext("2d");
  if (!ctx) throw new Error("Canvas 2D is not available");
  return ctx;
}
