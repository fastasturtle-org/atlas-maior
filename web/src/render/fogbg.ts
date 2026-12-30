import type { ColourMode, LiveFolderMap } from "../api/types.ts";
import type { Palette } from "../colors/palette.ts";
import { INK_MS, type Box, type FogModel, type FogPiece } from "../model/fog.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { FOG_STRENGTH } from "../model/livelook.ts";
import { previewOf } from "../model/preview.ts";
import { deviceBoxes } from "./canvas2d.ts";
import { colouring } from "./plan.ts";
import { paintSeams } from "./seams.ts";

const SWAP_MS = 300;

// The expensive part (region assignment and pixel seams) runs on a beat,
// never on each animation frame. A burst of folder replies shares one paint.
export class FogBackground {
  readonly element: HTMLElement;
  private readonly canvas: HTMLCanvasElement;
  private readonly previous: HTMLCanvasElement;
  private readonly target: HTMLCanvasElement;
  private readonly seams: HTMLCanvasElement;
  private width = 0;
  private height = 0;
  private ratio = 1;
  private palette: Palette | null = null;
  private mode: ColourMode = "place";
  private model: FogModel | null = null;
  private reference: TreemapLayout | null = null;
  private readonly details = new Map<number, LiveFolderMap>();
  private raf = 0;
  private detailTimer: ReturnType<typeof setTimeout> | undefined;
  private reduced = false;
  private from: FogPiece[] = [];
  private to: FogPiece[] = [];
  private started = 0;
  private duration = 0;
  private dirty = false;
  private readonly last = new Map<string, Box>();
  private lastBeat = 0;
  paints = 0;
  paintMs = 0;
  maxPaintMs = 0;
  layoutMs = 0;
  frames = 0;
  frameMs = 0;
  drawn = 0;
  stillMove = 0;

  constructor(doc: Document = document) {
    this.element = doc.createElement("div");
    this.element.className = "map-surface live-map";
    this.canvas = doc.createElement("canvas");
    this.previous = doc.createElement("canvas");
    this.target = doc.createElement("canvas");
    this.seams = doc.createElement("canvas");
    this.element.append(this.canvas);
  }

  resize(width: number, height: number, ratio: number): void {
    if (width === this.width && height === this.height && ratio === this.ratio) return;
    this.width = width;
    this.height = height;
    this.ratio = ratio;
    for (const canvas of [this.canvas, this.previous, this.target, this.seams]) {
      canvas.width = Math.max(1, Math.round(width * ratio));
      canvas.height = Math.max(1, Math.round(height * ratio));
    }
    this.canvas.style.width = `${width}px`;
    this.canvas.style.height = `${height}px`;
    this.last.clear();
  }

  setPalette(palette: Palette, mode: ColourMode = "place"): void {
    if (palette === this.palette && this.mode === mode) return;
    this.palette = palette;
    this.mode = mode;
    this.kick(0);
  }

  attach(model: FogModel | null, reference: TreemapLayout | null = null, reduced = false): void {
    this.model = model;
    this.reference = reference;
    this.reduced = reduced;
    this.details.clear();
    this.last.clear();
    this.stillMove = 0;
    this.kick(0);
  }

  addDetail(id: number, map: LiveFolderMap): void {
    this.details.set(id, map);
    if (this.detailTimer !== undefined) return;
    this.detailTimer = setTimeout(() => this.kick(SWAP_MS), 100);
  }

  detailSize(id: number): { w: number; h: number } | null {
    return this.details.get(id) ?? null;
  }

  kick(ms = INK_MS): void {
    clearTimeout(this.detailTimer);
    this.detailTimer = undefined;
    this.dirty = true;
    this.duration = this.reduced ? 0 : ms;
    if (this.raf) return;
    const tick = () => {
      const now = performance.now();
      if (this.dirty) this.prepare(now);
      this.raf = this.paint(now) ? requestAnimationFrame(tick) : 0;
    };
    this.raf = requestAnimationFrame(tick);
  }

  clear(): void {
    cancelAnimationFrame(this.raf);
    clearTimeout(this.detailTimer);
    this.detailTimer = undefined;
    this.raf = 0;
    this.model = null;
    this.reference = null;
    this.details.clear();
    this.from = this.to = [];
    // Release the backing stores while the finished map is in use.
    for (const canvas of [this.canvas, this.previous, this.target, this.seams]) canvas.width = canvas.height = 1;
    this.width = this.height = 0;
  }

  private prepare(now: number): void {
    this.dirty = false;
    this.started = now;
    const { width, height, model, reference, palette, ratio, mode } = this;
    if ((!model && !reference) || !palette || width <= 0 || height <= 0) return;
    const g = this.target.getContext("2d");
    const seams = this.seams.getContext("2d");
    if (!g || !seams) return;
    const end = now + INK_MS;
    this.from = model?.pieces(now) ?? [];
    this.to = model?.pieces(end) ?? [];
    const { layout, ink } = reference
      ? { layout: reference, ink: null }
      : previewOf(model!.cells(end), this.details, width, height);
    const scale = { sx: width / layout.width, sy: height / layout.height, ratio };
    const box = deviceBoxes(layout, scale.sx * ratio, scale.sy * ratio);
    const colours = colouring(palette, mode);
    const start = performance.now();
    this.layoutMs += start - now;
    const w = this.target.width, h = this.target.height;
    if (this.duration) this.previous.getContext("2d")?.drawImage(this.canvas, 0, 0);
    g.globalAlpha = 1;
    g.fillStyle = palette.map.paper;
    g.fillRect(0, 0, w, h);
    // Night seams use the paper colour. Lift the unread ground just enough
    // for the outlines to be visible before the first bytes arrive.
    if (ink && palette.scheme === "dark") {
      g.fillStyle = palette.map.ink(0.055);
      g.fillRect(0, 0, w, h);
    }
    const strength = FOG_STRENGTH[palette.scheme];
    for (let i = 1; i < layout.count; i++) {
      if (layout.firstChild[i]! >= 0 && !layout.truncated) continue;
      const amount = ink ? ink[i]! : 0.75;
      if (amount <= 0) continue;
      g.globalAlpha = strength * amount;
      g.fillStyle = colours.ink(colours.classOf(layout, i)).fill;
      g.fillRect(box.x[i]!, box.y[i]!, box.w[i]!, box.h[i]!);
    }
    paintSeams(seams, w, h, layout, box, palette.map, scale, []);
    g.globalAlpha = strength;
    g.drawImage(this.seams, 0, 0);
    this.drawn = layout.count - 1;
    this.paints++;
    this.paintMs += performance.now() - start;
    this.maxPaintMs = Math.max(this.maxPaintMs, performance.now() - start);
  }

  private paint(now: number): boolean {
    const model = this.model;
    if (!model && !this.reference) return false;
    const g = this.canvas.getContext("2d");
    if (!g) return false;
    const moving = model?.moving(now) ?? false;
    if (model) this.measureDrift(model, now, moving || model.replacing(now));
    const elapsed = this.duration ? Math.min(1, (now - this.started) / this.duration) : 1;
    const alpha = 1 - (1 - elapsed) ** 3;
    g.globalAlpha = 1;
    if (alpha >= 1) {
      g.drawImage(this.target, 0, 0);
    } else if (model && moving && this.from.length) {
      // The old ink and new detail follow the same cut. Stationary frames
      // always come from the original raster, never a stretched copy.
      const pieces = model.pieces(now);
      g.fillStyle = this.palette!.map.paper;
      g.fillRect(0, 0, this.canvas.width, this.canvas.height);
      for (let i = 0; i < pieces.length; i++) {
        const rect = pieces[i]!.rect;
        g.globalAlpha = 1;
        this.copy(g, this.previous, this.from[i]!.rect, rect);
        g.globalAlpha = alpha;
        this.copy(g, this.target, this.to[i]!.rect, rect);
      }
    } else {
      g.drawImage(this.previous, 0, 0);
      g.globalAlpha = alpha;
      g.drawImage(this.target, 0, 0);
    }
    this.frames++;
    this.frameMs += performance.now() - now;
    return elapsed < 1;
  }

  private copy(g: CanvasRenderingContext2D, image: HTMLCanvasElement, from: Box, to: Box): void {
    const edge = (v: number) => Math.round(v * this.ratio);
    const sx = edge(from.x), sy = edge(from.y);
    const sw = edge(from.x + from.w) - sx, sh = edge(from.y + from.h) - sy;
    const x = edge(to.x), y = edge(to.y);
    const w = edge(to.x + to.w) - x, h = edge(to.y + to.h) - y;
    if (w && h && sw && sh) g.drawImage(image, sx, sy, sw, sh, x, y, w, h);
  }

  private measureDrift(model: FogModel, now: number, moving: boolean): void {
    if (model.beatsMoved !== this.lastBeat || moving) this.last.clear();
    this.lastBeat = model.beatsMoved;
    if (moving) return;
    for (const leaf of model.leaves(now)) {
      if (leaf.ink <= 0) continue;
      const key = `${leaf.occ}:${leaf.id}`;
      const was = this.last.get(key);
      const b = leaf.rect;
      if (was) this.stillMove = Math.max(this.stillMove, Math.abs(was.x - b.x), Math.abs(was.y - b.y),
        Math.abs(was.x + was.w - b.x - b.w), Math.abs(was.y + was.h - b.y - b.h));
      this.last.set(key, b);
    }
  }
}
