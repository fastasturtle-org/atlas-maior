import type { MapTheme } from "../colors/palette.ts";
import type { TreemapLayout } from "../model/layout.ts";
import type { RemovalPlace } from "../model/removal.ts";

/** Time for the erased part to reach a new share. */
export const WIPE_MS = 100;

/** Opacity of the region name of a removed place. */
export const ERASED_NAME_ALPHA = 0.3;

export interface Tween {
  from: number;
  to: number;
  t0: number;
}

/** The share of a tween at a time, eased out. */
export function tweenAt(t: Tween, now: number): number {
  const x = Math.min(1, Math.max(0, (now - t.t0) / WIPE_MS));
  return t.from + (t.to - t.from) * (1 - (1 - x) ** 3);
}

export function tweenDone(t: Tween, now: number): boolean {
  return t.from === t.to || now - t.t0 >= WIPE_MS;
}

/** Tweens for new places: each starts where its old tween is now; with reduced motion, or for a new place, at its share. */
export function nextTweens(prev: ReadonlyMap<number, Tween>, places: readonly RemovalPlace[], now: number, reduced: boolean): Map<number, Tween> {
  const next = new Map<number, Tween>();
  for (const p of places) {
    const old = prev.get(p.slot);
    const at = old && !reduced ? tweenAt(old, now) : p.share;
    next.set(p.slot, { from: at, to: p.share, t0: now });
  }
  return next;
}

export interface Box {
  x: number;
  y: number;
  w: number;
  h: number;
}

/** The box of one slot in whole device pixels, rounded as `deviceBoxes` rounds. */
export function slotBox(layout: TreemapLayout, i: number, kx: number, ky: number): Box {
  const edge = (v: number, k: number) => Math.round((Math.round(v * 10) * k) / 10);
  const x = edge(layout.x[i]!, kx);
  const y = edge(layout.y[i]!, ky);
  return { x, y, w: edge(layout.x[i]! + layout.w[i]!, kx) - x, h: edge(layout.y[i]! + layout.h[i]!, ky) - y };
}

/** The erased part of a box from its left (wide box) or top (tall box) edge, and the rest. */
export function wipeParts(b: Box, share: number): { gone: Box; rest: Box } {
  const s = Math.min(1, Math.max(0, share));
  if (b.w >= b.h) {
    const w = Math.round(b.w * s);
    return { gone: { ...b, w }, rest: { x: b.x + w, y: b.y, w: b.w - w, h: b.h } };
  }
  const h = Math.round(b.h * s);
  return { gone: { ...b, h }, rest: { x: b.x, y: b.y + h, w: b.w, h: b.h - h } };
}

/** The part of a 2D context that the delete layer needs (a fake in tests). */
export interface RemovalContext {
  fillStyle: string | CanvasGradient | CanvasPattern;
  strokeStyle: string | CanvasGradient | CanvasPattern;
  lineWidth: number;
  setTransform(a: number, b: number, c: number, d: number, e: number, f: number): void;
  fillRect(x: number, y: number, w: number, h: number): void;
  clearRect(x: number, y: number, w: number, h: number): void;
  strokeRect(x: number, y: number, w: number, h: number): void;
  createLinearGradient(x0: number, y0: number, x1: number, y1: number): CanvasGradient;
  drawImage(image: CanvasImageSource, sx: number, sy: number, sw: number, sh: number, dx: number, dy: number, dw: number, dh: number): void;
}

/** Ink over the paper of an erased part: a shade darker by day, lighter by night. */
export const GONE_TONE = 0.05;

/** Width of the soft edge in front of the erased part, in CSS pixels. */
export const EDGE_PX = 20;

/** What an erased part shows: a picture of the place in device pixels (the tone, and the old lines with the ghost look). */
export type GonePicture = (slot: number, box: Box) => CanvasImageSource | null;

/**
 * Draws the places of a running delete on a clear layer: the erased part in
 * the gone look with a soft edge toward the rest, kept blocks cut out, and
 * the red frame of the place in work; a removed place is erased whole with a
 * faint outline. The hatch is on the map below.
 * `scale` is device pixels per layout pixel; `ratio` device pixels per CSS pixel.
 */
export function paintRemoval(
  ctx: RemovalContext,
  layout: TreemapLayout,
  places: readonly RemovalPlace[],
  shareOf: (place: RemovalPlace) => number,
  theme: MapTheme,
  scale: { kx: number; ky: number; ratio: number },
  picture: GonePicture = () => null,
): void {
  const { kx, ky, ratio } = scale;
  ctx.setTransform(1, 0, 0, 1, 0, 0);
  for (const p of places) {
    if (p.stage === "waiting") continue;
    const b = slotBox(layout, p.slot, kx, ky);
    if (b.w <= 0 || b.h <= 0) continue;
    const { gone, rest } = wipeParts(b, p.stage === "removed" ? 1 : shareOf(p));
    if (gone.w > 0 && gone.h > 0) {
      const pic = picture(p.slot, b);
      if (pic) ctx.drawImage(pic, gone.x - b.x, gone.y - b.y, gone.w, gone.h, gone.x, gone.y, gone.w, gone.h);
      else {
        ctx.fillStyle = theme.paper;
        ctx.fillRect(gone.x, gone.y, gone.w, gone.h);
        ctx.fillStyle = theme.ink(GONE_TONE);
        ctx.fillRect(gone.x, gone.y, gone.w, gone.h);
      }
    }
    if (rest.w > 0 && rest.h > 0 && p.stage === "removing") paintEdge(ctx, rest, b.w >= b.h, Math.round(EDGE_PX * ratio), theme);
    if (p.stage === "removed") {
      const t = Math.max(1, Math.round(ratio));
      ctx.fillStyle = theme.ink(0.22);
      ctx.fillRect(b.x, b.y, b.w, t);
      ctx.fillRect(b.x, b.y + b.h - t, b.w, t);
      ctx.fillRect(b.x, b.y, t, b.h);
      ctx.fillRect(b.x + b.w - t, b.y, t, b.h);
    }
    for (const k of p.kept) {
      const kb = slotBox(layout, k, kx, ky);
      ctx.clearRect(kb.x, kb.y, kb.w, kb.h);
    }
  }
  // The frame of the place in work, as the selection outline: 2 px red over a 4 px paper halo.
  ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
  for (const p of places) {
    if (p.stage !== "removing") continue;
    const x = (layout.x[p.slot]! * kx) / ratio + 1;
    const y = (layout.y[p.slot]! * ky) / ratio + 1;
    const w = (layout.w[p.slot]! * kx) / ratio - 2;
    const h = (layout.h[p.slot]! * ky) / ratio - 2;
    if (w <= 0 || h <= 0) continue;
    ctx.strokeStyle = theme.paperAlpha(0.9);
    ctx.lineWidth = 4;
    ctx.strokeRect(x, y, w, h);
    ctx.strokeStyle = theme.overprint;
    ctx.lineWidth = 2;
    ctx.strokeRect(x, y, w, h);
  }
}

/** The soft edge: the tone of the erased part fades out over the rest, from the line of the wipe. */
function paintEdge(ctx: RemovalContext, rest: Box, wide: boolean, size: number, theme: MapTheme): void {
  const len = Math.min(size, wide ? rest.w : rest.h);
  if (len <= 0) return;
  const [x1, y1] = wide ? [rest.x + len, rest.y] : [rest.x, rest.y + len];
  const [w, h] = wide ? [len, rest.h] : [rest.w, len];
  for (const [from, to] of [
    [theme.paperAlpha(0.8), theme.paperAlpha(0)],
    [theme.ink(GONE_TONE - 0.01), theme.ink(0)],
  ] as const) {
    const g = ctx.createLinearGradient(rest.x, rest.y, x1, y1);
    g.addColorStop(0, from);
    g.addColorStop(1, to);
    ctx.fillStyle = g;
    ctx.fillRect(rest.x, rest.y, w, h);
  }
}

/** The part of 2D context that draws a gone picture. */
export interface PictureContext {
  fillStyle: string | CanvasGradient | CanvasPattern;
  fillRect(x: number, y: number, w: number, h: number): void;
  beginPath(): void;
  rect(x: number, y: number, w: number, h: number): void;
  fill(): void;
}

/**
 * The picture of an erased place in device pixels, its box at 0, 0: paper a
 * shade off, and the old block lines as a faint trace, the children of the
 * place stronger than deeper blocks: this was here, it is gone. (A flat tone
 * and a dot screen were tried too; the flat tone read as a hole, the screen
 * as paper texture.)
 */
export function paintGonePicture(g: PictureContext, layout: TreemapLayout, slot: number, box: Box, theme: MapTheme, scale: { kx: number; ky: number }): void {
  g.fillStyle = theme.paper;
  g.fillRect(0, 0, box.w, box.h);
  g.fillStyle = theme.ink(GONE_TONE);
  g.fillRect(0, 0, box.w, box.h);
  const d = 1;
  const top = layout.level[slot]!;
  for (const [alpha, deep] of [
    [0.12, true],
    [0.24, false],
  ] as const) {
    g.fillStyle = theme.ink(alpha);
    g.beginPath();
    const walk = (i: number) => {
      for (let c = layout.firstChild[i]!; c !== -1; c = layout.nextSibling[c]!) {
        if (layout.level[c]! - top > 1 === deep) {
          const r = slotBox(layout, c, scale.kx, scale.ky);
          const x = r.x - box.x;
          const y = r.y - box.y;
          if (r.w >= 2 && r.h >= 2) {
            g.rect(x, y, r.w, d);
            g.rect(x, y, d, r.h);
          }
        }
        walk(c);
      }
    };
    walk(slot);
    g.fill();
  }
}

/**
 * What a running delete did at a point of the map (layout pixels): "erased"
 * in a removed place or in the erased part of the place in work, "working"
 * in the rest of the place in work; null elsewhere and on a kept block.
 */
export function removalAt(layout: TreemapLayout, places: readonly RemovalPlace[], x: number, y: number): "erased" | "working" | null {
  const inside = (i: number) => x >= layout.x[i]! && x < layout.x[i]! + layout.w[i]! && y >= layout.y[i]! && y < layout.y[i]! + layout.h[i]!;
  for (const p of places) {
    if (p.stage === "waiting" || !inside(p.slot)) continue;
    if (p.kept.some(inside)) return null;
    if (p.stage === "removed") return "erased";
    const i = p.slot;
    const s = Math.min(1, Math.max(0, p.share));
    const wide = layout.w[i]! >= layout.h[i]!;
    const erased = wide ? x < layout.x[i]! + layout.w[i]! * s : y < layout.y[i]! + layout.h[i]! * s;
    return erased ? "erased" : "working";
  }
  return null;
}

/** The erased boxes of the delete in layout pixels, each with the kept blocks inside it. */
export function erasedBoxes(layout: TreemapLayout, places: readonly RemovalPlace[]): { box: Box; kept: Box[] }[] {
  const out: { box: Box; kept: Box[] }[] = [];
  const boxOf = (i: number): Box => ({ x: layout.x[i]!, y: layout.y[i]!, w: layout.w[i]!, h: layout.h[i]! });
  for (const p of places) {
    if (p.stage === "waiting") continue;
    const b = boxOf(p.slot);
    const s = p.stage === "removed" ? 1 : Math.min(1, Math.max(0, p.share));
    const box = b.w >= b.h ? { ...b, w: b.w * s } : { ...b, h: b.h * s };
    if (box.w <= 0 || box.h <= 0) continue;
    const kept: Box[] = [];
    for (const k of p.kept) {
      const c = clip(boxOf(k), box);
      if (c) kept.push(c);
    }
    out.push({ box, kept });
  }
  return out;
}

function clip(a: Box, b: Box): Box | null {
  const x = Math.max(a.x, b.x);
  const y = Math.max(a.y, b.y);
  const w = Math.min(a.x + a.w, b.x + b.w) - x;
  const h = Math.min(a.y + a.h, b.y + b.h) - y;
  return w > 0 && h > 0 ? { x, y, w, h } : null;
}

/** The slots among `slots` that lie in a removed place (the place itself included). */
export function inRemoved(layout: TreemapLayout, places: readonly RemovalPlace[], slots: readonly number[]): Set<number> {
  const removed = new Set(places.filter((p) => p.stage === "removed").map((p) => p.slot));
  const out = new Set<number>();
  if (removed.size === 0) return out;
  for (const s of slots) {
    for (let i = s; i >= 0; i = layout.parent[i]!) {
      if (removed.has(i)) {
        out.add(s);
        break;
      }
    }
  }
  return out;
}
