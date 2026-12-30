import type { MapTheme } from "../colors/palette.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { bigEnough, entityOfSlot } from "../model/namedlook.ts";
import { mixOklab } from "../colors/oklch.ts";
import { mixHex } from "../colors/palette.ts";
import type { LabelPlan, MapLabel, NamedSign } from "./labels.ts";

/** The corner sign of a named place: the ink of the folder lines over a paper halo; no colour of its own. */
export interface SignInk {
  line: string;
  halo: string;
}

export function signInk(theme: MapTheme): SignInk {
  return { line: theme.ink(theme.scheme === "dark" ? 0.8 : 0.72), halo: theme.paperAlpha(theme.scheme === "dark" ? 0.85 : 0.9) };
}

/**
 * The named places that the map marks: those that matter at this scale, or that hold their whole label.
 * Smaller ones are only in the list and the tooltip.
 */
export function markedSlots(layout: TreemapLayout, plan: LabelPlan | null): number[] {
  const labelled = new Set<number>();
  for (const l of plan?.labels ?? []) if (((l.type === "tab" || l.type === "file") && l.entity) || (l.type === "region" && entityOfSlot(layout, l.slot))) labelled.add(l.slot);
  const out: number[] = [];
  for (let i = 1; i < layout.count; i++) if (entityOfSlot(layout, i) && (labelled.has(i) || bigEnough(layout, i))) out.push(i);
  return out;
}

/** The nearest marked named place at or above a slot; -1 for none. */
export function markedAbove(layout: TreemapLayout, marked: ReadonlySet<number>, slot: number): number {
  for (let s = slot; s > 0 && s < layout.count; s = layout.parent[s]!) if (marked.has(s)) return s;
  return -1;
}

interface Ctx {
  strokeStyle: string | CanvasGradient | CanvasPattern;
  lineWidth: number;
  beginPath(): void;
  moveTo(x: number, y: number): void;
  lineTo(x: number, y: number): void;
  stroke(): void;
}

/** The sign of a named place whose label does not fit: a small corner, as a corner mark of a printed sheet. */
export function paintSigns(ctx: Ctx, ink: SignInk, signs: readonly NamedSign[], sx: number, sy: number): void {
  const arm = 6;
  for (const pass of [ink.halo, ink.line]) {
    ctx.strokeStyle = pass;
    ctx.lineWidth = pass === ink.halo ? 3.5 : 1.5;
    ctx.beginPath();
    for (const s of signs) {
      const x = s.x * sx + 1.75;
      const y = s.y * sy + 1.75;
      ctx.moveTo(x, y + arm);
      ctx.lineTo(x, y);
      ctx.lineTo(x + arm, y);
    }
    ctx.stroke();
  }
}

/** Strength of the glow at the border (`glow=2` of the mock): the alpha of the paper by day, of the light by night. */
const GLOW_DAY = 0.58;
const GLOW_NIGHT = 0.38;
/** By day on a pale fill the paper would not show: a faint warm-grey shade of the ink instead. */
const SHADE_DAY = 0.18;

/** A fill near the paper by day (relative luminance above 0.7, as "Other types"), where lightening does not show. */
export function paleFill(hex: string): boolean {
  const m = /^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})/i.exec(hex);
  if (!m) return false;
  const lin = (c: string) => {
    const v = parseInt(c, 16) / 255;
    return v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4;
  };
  return 0.2126 * lin(m[1]!) + 0.7152 * lin(m[2]!) + 0.0722 * lin(m[3]!) > 0.7;
}

/**
 * The colour of the glow: by day the paper tone, so the block's own colours wash toward the paper at the border;
 * by night a neutral light that the layer screens over the map (a glow, no cast).
 */
export function featherInk(theme: MapTheme): { wash: string; shade?: string } {
  return theme.scheme === "dark"
    ? { wash: `rgba(236, 232, 222, ${GLOW_NIGHT})` }
    : { wash: theme.paperAlpha(GLOW_DAY), shade: theme.ink(SHADE_DAY) };
}

/** The width of the band in CSS pixels: in proportion to the block, less on small ones. */
export function featherWidth(w: number, h: number): number {
  return Math.max(6, Math.min(14, Math.min(w, h) * 0.1));
}

export interface FeatherCtx {
  fillStyle: string | CanvasGradient | CanvasPattern;
  strokeStyle: string | CanvasGradient | CanvasPattern;
  shadowColor: string;
  shadowBlur: number;
  lineWidth: number;
  save(): void;
  restore(): void;
  beginPath(): void;
  rect(x: number, y: number, w: number, h: number): void;
  clip(rule?: CanvasFillRule): void;
  fill(rule?: CanvasFillRule): void;
  strokeRect(x: number, y: number, w: number, h: number): void;
}

/**
 * The band of the soft look, in CSS pixels on a context scaled by the pixel ratio: an inner glow of each rect,
 * strongest at the border and fading to nothing inside (the shadow of a ring around the rect, clipped to the
 * rect). The labels in `holes` stay clear. A shadow blur is in device pixels, hence the ratio.
 */
export function paintFeather(
  g: FeatherCtx,
  ink: { wash: string; shade?: string },
  rects: readonly { x: number; y: number; w: number; h: number; pale?: boolean }[],
  holes: readonly { x: number; y: number; w: number; h: number }[],
  ratio: number,
): void {
  for (const r of rects) {
    if (r.w < 2 || r.h < 2) continue;
    const width = featherWidth(r.w, r.h);
    g.save();
    g.beginPath();
    g.rect(r.x, r.y, r.w, r.h);
    // Each hole cut to the rect: a part outside it would add to the clip under the even-odd rule.
    for (const h of holes) {
      const x0 = Math.max(h.x, r.x);
      const y0 = Math.max(h.y, r.y);
      const x1 = Math.min(h.x + h.w, r.x + r.w);
      const y1 = Math.min(h.y + h.h, r.y + r.h);
      if (x1 > x0 && y1 > y0) g.rect(x0, y0, x1 - x0, y1 - y0);
    }
    g.clip("evenodd");
    const out = 4 * width + 20;
    g.beginPath();
    g.rect(r.x - out, r.y - out, r.w + 2 * out, r.h + 2 * out);
    g.rect(r.x, r.y, r.w, r.h);
    const colour = r.pale && ink.shade ? ink.shade : ink.wash;
    g.fillStyle = colour;
    g.shadowColor = colour;
    // A blur of b device pixels is a Gaussian of sigma b / 2: the wash fades out at about the band width.
    g.shadowBlur = 1.6 * width * ratio;
    // Three times: one shadow of a half plane is half strength at the border.
    for (let k = 0; k < 3; k++) g.fill("evenodd");
    g.shadowBlur = 0;
    g.shadowColor = "transparent";
    g.restore();
  }
}

/**
 * The folders above the hovered item: `hair` gives the plain folder that holds it one thin quiet line, `none`
 * nothing. The owner has not chosen yet (2026-12-13); `hair` is built.
 */
const PARENT_LINE: "hair" | "none" = "hair";

/**
 * The plain folder that gets the thin line on hover: the direct parent of the hovered item, unless it is the root
 * or a named place in its glow; -1 for none.
 */
export function softParent(layout: TreemapLayout, hover: number, glowing: ReadonlySet<number>): number {
  if (PARENT_LINE === "none" || hover <= 0 || hover >= layout.count) return -1;
  const p = layout.parent[hover]!;
  return p > 0 && !glowing.has(p) ? p : -1;
}

type BoxOf = (slot: number, inset: number) => [number, number, number, number];

interface FrameCtx {
  strokeStyle: string | CanvasGradient | CanvasPattern;
  lineWidth: number;
  strokeRect(x: number, y: number, w: number, h: number): void;
}

/** The soft look on hover: a thin quiet line on the parent (if any), the 2 px ink frame over a paper halo on the item. */
export function paintHoverFrames(ctx: FrameCtx, theme: MapTheme, rect: BoxOf, hover: number, parent: number): void {
  const stroke = (r: [number, number, number, number]) => r[2] > 0 && r[3] > 0 && ctx.strokeRect(...r);
  if (parent > 0) {
    ctx.strokeStyle = theme.ink(theme.scheme === "dark" ? 0.55 : 0.5);
    ctx.lineWidth = 1;
    stroke(rect(parent, 0.5));
  }
  ctx.strokeStyle = theme.paperAlpha(0.9);
  ctx.lineWidth = 4;
  stroke(rect(hover, 1));
  ctx.strokeStyle = theme.ink(0.95);
  ctx.lineWidth = 2;
  stroke(rect(hover, 1));
}

interface LabelCtx {
  font: string;
  fillStyle: string | CanvasGradient | CanvasPattern;
  textAlign: CanvasTextAlign;
  textBaseline: CanvasTextBaseline;
  fillRect(x: number, y: number, w: number, h: number): void;
  fillText(text: string, x: number, y: number): void;
}

/**
 * The label of a named place in its glow, drawn again a little denser over the map label in the same place and
 * size: the tab with a fuller ground and full ink, the name across the block on a fuller plate. Nothing moves.
 */
export function paintDenseLabel(ctx: LabelCtx, l: MapLabel | undefined, fill: string, theme: MapTheme, s: { sx: number; sy: number; ratio: number }): void {
  if (!l || (l.type !== "tab" && l.type !== "file")) return;
  const dark = theme.scheme === "dark";
  const snap = (v: number) => Math.round(v * s.ratio) / s.ratio;
  ctx.textBaseline = "alphabetic";
  if (l.type === "tab") {
    const b = { x: snap(l.box.x * s.sx), y: snap(l.box.y * s.sy), w: snap(l.box.w), h: snap(l.box.h) };
    ctx.fillStyle = dark ? mixOklab(fill, theme.paper, l.level === 1 ? 0.5 : 0.4) : mixHex(theme.paper, fill, 0.5);
    ctx.fillRect(b.x, b.y, b.w, b.h);
    if (!dark) {
      const px = 1 / s.ratio;
      ctx.fillStyle = theme.ink(0.9);
      ctx.fillRect(b.x + b.w - px, b.y, px, b.h);
      ctx.fillRect(b.x, b.y + b.h - px, b.w, px);
    }
    const base = snap(b.y + b.h - (l.level === 1 ? 4.6 : 3.8));
    ctx.textAlign = "left";
    ctx.font = l.font;
    ctx.fillStyle = theme.ink(1);
    ctx.fillText(l.text, snap(b.x + 5), base);
    if (l.fig) {
      ctx.font = l.figFont;
      ctx.textAlign = "right";
      ctx.fillStyle = theme.ink(dark ? 0.86 : 0.7);
      ctx.fillText(l.fig, snap(b.x + b.w - 5), base);
    }
  } else {
    const cx = snap(l.x * s.sx);
    const top = snap(l.top + (l.box.y + l.box.h / 2) * (s.sy - 1));
    ctx.fillStyle = theme.paperAlpha(dark ? 0.88 : 0.94);
    ctx.fillRect(snap(cx - l.box.w / 2), snap(top - 2), snap(l.box.w), snap(l.box.h));
    ctx.textAlign = "center";
    ctx.font = l.font;
    ctx.fillStyle = theme.ink(1);
    l.lines.forEach((t, i) => ctx.fillText(t, cx, snap(top + l.lineHeight * (i + 1) - 4)));
    if (l.fig) {
      ctx.font = l.figFont;
      ctx.fillStyle = theme.ink(dark ? 0.86 : 0.7);
      ctx.fillText(l.fig, cx, snap(top + l.lines.length * l.lineHeight + 10));
    }
  }
  ctx.textAlign = "left";
}
