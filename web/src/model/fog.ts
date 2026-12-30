import type { LiveCell, LiveSizes } from "../api/types.ts";
import { calmStep, createCalmState, squarifyLayout, type CalmItem, type CalmState } from "./calmlayout.ts";

/**
 * The fog of a running scan (add-live-scan-map): a map whose geometry stands still while ink comes
 * up in place as the walk reads. The cells of the server go to any depth (a folder, a file or the
 * rest of a folder). Territories of the top cells come from the map before (its sizes) or, on a
 * first run, from the entry counts of the quick pass. A split is provisional until the walk
 * knows the children and their sizes. A leaf has ink by parts: its counted bytes
 * against what its territory claims. When an estimate of a top cell is clearly wrong the
 * territories are corrected a little on each beat, in the same motion as the ink of that beat.
 */

export interface Box {
  x: number;
  y: number;
  w: number;
  h: number;
}

export interface FogOptions {
  W: number;
  H: number;
}

/** The guessed weight of a cell on a first run: its entry count. */
export function guessWeight(count: number): number {
  return Math.max(1, count);
}

/**
 * A correction starts when a territory is this far from its estimate, and ends when every one is
 * within SETTLED. The gap between the two keeps a first run, whose estimates grow all the time, from
 * correcting on every beat.
 */
const BEAT_START = 2.5;
const SETTLED = 1.5;
/** A difference of share below which nothing is wrong enough to move. */
const MIN_SHARE = 0.01;
/** A correction is spread over this many beats (equal parts of what is left, at most 40 px a beat). */
const BEATS = 6;
/** Ink eases to its new strength in this time; a beat moves territories in the same time. */
export const INK_MS = 600;
/** A correction ends when a beat would move no corner more than this; the rest waits for the next one. */
const MIN_MOVE_PX = 3;
/** Ink of a cell that the walk is in: at most INK_MAX until all of it is read, at least INK_FLOOR once bytes are counted. */
export const INK_MAX = 0.9;
export const INK_FLOOR = 0.2;
/** The piece of a known total that is not found yet: paper. */
const UNKNOWN = -1;

interface Ink {
  from: number;
  to: number;
  at: number;
}

interface Node {
  id: number;
  parent: number;
  cell: LiveCell;
  /** Relative to the parent's box (null for a top cell, whose box is its territory). */
  rel: Box | null;
  /** The carved children (null: a leaf). */
  kids: number[] | null;
  ink: Ink;
}

interface Piece {
  id: number;
  from: Box;
  to: Box;
}

function lerp(a: Box, b: Box, t: number): Box {
  return { x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t, w: a.w + (b.w - a.w) * t, h: a.h + (b.h - a.h) * t };
}

function easeOut(t: number): number {
  return 1 - Math.pow(1 - t, 3);
}

export function place(rel: Box, r: Box): Box {
  return { x: r.x + rel.x * r.w, y: r.y + rel.y * r.h, w: rel.w * r.w, h: rel.h * r.h };
}

/** Boxes of w x h for the weights, squarified, relative to the box. */
function partition(items: readonly { id: number; weight: number }[], w: number, h: number): Map<number, Box> {
  const out = new Map<number, Box>();
  const kids = items.filter((k) => k.weight > 0);
  if (kids.length === 0 || w <= 0 || h <= 0) return out;
  const sq = squarifyLayout([{ id: "t", children: kids.map((k) => ({ id: String(k.id), size: k.weight })) }], w, h);
  for (const k of kids) {
    const r = sq.rects.get(`t/${k.id}`)!;
    out.set(k.id, { x: r[0] / w, y: r[1] / h, w: r[2] / w, h: r[3] / h });
  }
  return out;
}

function inkAt(ink: Ink, now: number): number {
  const t = Math.min(1, Math.max(0, (now - ink.at) / INK_MS));
  return ink.from + (ink.to - ink.from) * easeOut(t);
}

export interface FogPiece {
  /** The top cell. */
  id: number;
  rect: Box;
}

export interface FogLeaf {
  id: number;
  /** The occurrence of its territory (a relocated territory has two pieces for a while). */
  occ: number;
  rect: Box;
  group: number;
  kind: 0 | 1 | 2;
  /** The strength of its fill now, from 0 to 1. */
  ink: number;
  /** All of it is read. */
  read: boolean;
}

export interface FogCell extends FogLeaf {
  /** Position in the same frame, with 0 for the root. Live ids can occur twice during a move. */
  parent: number;
  leaf: boolean;
}

export class FogModel {
  readonly mode: "shape" | "guess";
  private readonly calm: CalmState;
  private readonly nodes = new Map<number, Node>();
  /** The cells of the last answer. */
  private present = new Set<number>();
  /** The territories of the last beat: from where they were to where they go, over INK_MS from `at`. */
  private stage: { at: number; ms: number; pieces: Piece[] };
  private replacedAt = -Infinity;
  final = false;
  /** When each cell was first seen read (performance time). */
  readonly devAt = new Map<number, number>();
  adjustments = 0;
  /** Beats left in the running correction (0: none runs), and what the beats did so far. */
  private beatsLeft = 0;
  beatsMoved = 0;
  maxBeatMove = 0;
  /** The time of each beat that moved territories, for the browser check. */
  readonly moveTimes: number[] = [];
  /** Per beat: something visible changed (ink, a carve, a move). */
  readonly beatChanges: boolean[] = [];
  /** A correction ended on the last beat: inner maps may be asked again at their new size. */
  settled = false;

  constructor(
    first: LiveSizes,
    private readonly opt: FogOptions,
    now: number,
  ) {
    // A tree before gives sizes from the first answer; a first run has only names and counts (and
    // the bytes found so far, which say nothing of the rest).
    this.mode = first.before ? "shape" : "guess";
    this.calm = createCalmState({ W: opt.W, H: opt.H });
    const frame = calmStep(this.calm, this.calmItems(first, this.weights(first, 0)));
    this.stage = { at: now, ms: 0, pieces: frame.tops.map((r) => ({ id: Number(r.uid), from: r, to: r })) };
    if (first.final) this.measured(first, now);
    this.update(first, 0, now);
  }

  /** The weight of each top cell for the layout: its size with a tree before, else its guess (or what is known by now). */
  private weights(sizes: LiveSizes, progress: number): Map<number, number> {
    const out = new Map<number, number>();
    const top = tops(sizes);
    if (this.mode === "shape") {
      for (const c of top) out.set(c.id, Math.max(c.size, c.counted));
      return out;
    }
    // In bytes once anything is known (counted, or the total of a volume), so the part not found yet is
    // in the same unit. The bytes not found yet are in the folders not read yet, by their guess.
    const total = this.total(sizes, progress);
    if (total <= 0) {
      for (const c of top) out.set(c.id, guessWeight(c.count));
      return out;
    }
    const open = top.filter((c) => c.state !== 2);
    const g = open.reduce((s, c) => s + guessWeight(c.count), 0) || 1;
    const left = Math.max(0, total - top.reduce((s, c) => s + c.counted, 0));
    for (const c of top) out.set(c.id, c.state === 2 ? c.counted : c.counted + (left * guessWeight(c.count)) / g);
    return out;
  }

  /** The estimate of all bytes: with a tree before its sizes; in a first run from the bytes counted and the progress of the files. */
  private total(sizes: LiveSizes, progress: number): number {
    const top = tops(sizes);
    const counted = top.reduce((s, c) => s + c.counted, 0);
    if (this.mode === "shape") return top.reduce((s, c) => s + Math.max(c.size, c.counted), 0);
    return Math.max(sizes.total ?? 0, counted / Math.max(0.05, Math.min(1, progress)), counted);
  }

  private calmItems(sizes: LiveSizes, weights: Map<number, number>): CalmItem[] {
    const items: CalmItem[] = tops(sizes).map((c) => ({ id: String(c.id), size: weights.get(c.id) ?? 0 }));
    const sum = items.reduce((s, it) => s + (it.size ?? 0), 0);
    // A known total keeps the part not found yet on the sheet; it stays fog.
    if (sizes.total !== null && sizes.total > sum && this.mode === "guess") items.push({ id: String(UNKNOWN), size: sizes.total - sum });
    return items;
  }

  /** The territories now, while a beat moves them too. */
  pieces(now: number): FogPiece[] {
    const s = this.stage;
    const t = s.ms > 0 ? Math.min(1, Math.max(0, (now - s.at) / s.ms)) : 1;
    const k = easeOut(t);
    return s.pieces.filter((p) => p.id !== UNKNOWN).map((p) => ({ id: p.id, rect: lerp(p.from, p.to, k) }));
  }

  /** A beat moves the territories now. */
  moving(now: number): boolean {
    return now < this.stage.at + this.stage.ms;
  }

  /** The new split replaces the old one in place. Its children do not travel across the sheet. */
  replacing(now: number): boolean {
    return now < this.replacedAt + INK_MS;
  }

  private measured(sizes: LiveSizes, now: number): void {
    const { W, H } = this.opt;
    const measured = partition(tops(sizes).map((cell) => ({ id: cell.id, weight: cell.size })), W, H);
    const pieces: Piece[] = [];
    for (const [id, rel] of measured) {
      const box = place(rel, { x: 0, y: 0, w: W, h: H });
      pieces.push({ id, from: box, to: box });
    }
    this.stage = { pieces, at: now, ms: 0 };
    this.final = true;
    this.beatsLeft = 0;
    this.settled = true;
    this.replacedAt = now;
  }

  /** The territory of a top cell at rest (the end of the last beat). */
  private restRect(id: number): Box | null {
    const p = this.stage.pieces.find((x) => x.id === id);
    return p ? p.to : null;
  }

  /** The box of a cell at rest, through the carved boxes above it. */
  private restBox(id: number): Box | null {
    const node = this.nodes.get(id);
    if (!node) return null;
    if (node.rel === null) return node.parent === 0 ? this.restRect(id) : null;
    const above = this.restBox(node.parent);
    return above ? place(node.rel, above) : null;
  }

  /**
   * The answer: new cells, the carving of split cells seen for the first time, the time each cell is
   * read, and the ink each leaf goes to. True when something visible changed.
   */
  private update(sizes: LiveSizes, progress: number, now: number): boolean {
    let changed = false;
    this.present = new Set(sizes.cells.map((c) => c.id));
    const kidsOf = new Map<number, LiveCell[]>();
    for (const c of sizes.cells) {
      const list = kidsOf.get(c.parent);
      if (list) list.push(c);
      else kidsOf.set(c.parent, [c]);
    }
    // Keep an estimate stable between changes in membership and completion. A
    // new parent aspect can change the orientation of a child's first strip.
    const recut = new Set<number>();
    for (const c of sizes.cells) {
      let node = this.nodes.get(c.id);
      if (!node) {
        node = { id: c.id, parent: c.parent, cell: c, rel: null, kids: null, ink: { from: 0, to: 0, at: now } };
        this.nodes.set(c.id, node);
      }
      const completed = c.state === 2 && node.cell.state !== 2;
      node.cell = c;
      if (c.state === 2 && !this.devAt.has(c.id)) this.devAt.set(c.id, now);
      const kids = kidsOf.get(c.id)?.filter((k) => k.size > 0 || (this.mode === "guess" && k.state !== 2));
      if (!kids?.length) {
        if (node.kids) {
          node.kids = null;
          this.replacedAt = now;
          changed = true;
        }
        continue;
      }
      const old = node.kids;
      if (old && !completed && !sizes.final && !recut.has(c.parent) &&
          old.length === kids.length && kids.every((k) => old.includes(k.id))) continue;
      if (this.carve(node, kids, now)) {
        changed = true;
        recut.add(node.id);
        if (old) this.replacedAt = now;
      }
    }
    // Ink by parts: the bytes counted against what the territory claims of the estimated total.
    const area = this.opt.W * this.opt.H;
    const total = this.total(sizes, progress);
    const caps = this.caps(sizes, progress);
    for (const c of sizes.cells) {
      const node = this.nodes.get(c.id)!;
      if (node.kids !== null) continue;
      const box = this.restBox(c.id);
      if (!box) continue;
      const expected = area > 0 ? ((box.w * box.h) / area) * total : 0;
      // With a tree before, a cell the walk has listed gets the lowest ink at once, before its bytes count.
      const listed = this.mode === "shape" && c.state === 1 ? INK_FLOOR : 0;
      const ink = c.state === 2 ? 1 : c.counted > 0 ? Math.min(INK_MAX, Math.max(INK_FLOOR, expected > 0 ? c.counted / expected : INK_MAX)) : listed;
      const target = Math.min(ink, caps.get(this.topOf(c.id)) ?? 1);
      const was = inkAt(node.ink, now);
      if (target > node.ink.to + 1e-3) {
        node.ink = { from: was, to: target, at: now };
        changed = true;
      }
    }
    return changed;
  }

  /**
   * A first run guesses the territories: one can be far larger than the bytes it holds (a small system
   * folder, read first, beside a home that is read last). Its ink is at most the square root of its
   * bytes found against its room: its share of the sheet times the estimated total, or, when the scan
   * has no estimate (a folder that is not a volume root), times the bytes found so far. So the sheet
   * shows the bytes found, not the room given; as bytes come and a correction shrinks it, the cap
   * rises. Ink never goes down.
   */
  private caps(sizes: LiveSizes, progress: number): Map<number, number> {
    const caps = new Map<number, number>();
    if (this.mode === "shape" || sizes.final) return caps;
    const top = tops(sizes);
    const found = top.reduce((s, c) => s + c.counted, 0);
    const estimate = sizes.total !== null || progress > 0 ? this.total(sizes, progress) : found;
    const area = this.opt.W * this.opt.H;
    if (estimate <= 0 || area <= 0) return caps;
    for (const c of top) {
      const rect = this.restRect(c.id);
      if (!rect || rect.w * rect.h <= 0) continue;
      caps.set(c.id, Math.min(1, Math.sqrt(c.counted / estimate / ((rect.w * rect.h) / area))));
    }
    return caps;
  }

  private topOf(id: number): number {
    let node = this.nodes.get(id);
    while (node && node.parent !== 0) node = this.nodes.get(node.parent);
    return node?.id ?? id;
  }

  /** A new child starts with the ink of its parent. A child already read keeps its ink. */
  private carve(node: Node, kids: LiveCell[], now: number): boolean {
    const box = this.restBox(node.id);
    if (!box) return false;
    let weights: { id: number; weight: number }[];
    if (this.mode === "shape" || node.cell.state === 2 || this.final) weights = kids.map((k) => ({ id: k.id, weight: k.size }));
    else {
      // A first run: entries, in bytes by what the siblings counted so far per entry; a cell read
      // by now has its bytes. Without a count, the median of the siblings.
      const known = kids.map((k) => k.count).filter((n) => n > 0).sort((a, b) => a - b);
      const median = known.length > 0 ? known[Math.floor(known.length / 2)]! : 1;
      const count = (k: LiveCell) => (k.count > 0 ? k.count : median);
      const counted = kids.filter((k) => k.counted > 0);
      const perEntry = counted.reduce((s, k) => s + k.counted, 0) / Math.max(1, counted.reduce((s, k) => s + count(k), 0));
      weights = kids.map((k) => ({ id: k.id, weight: perEntry > 0 ? (k.state === 2 ? k.counted : Math.max(k.counted, count(k) * perEntry)) : count(k) }));
    }
    const boxes = partition(weights, box.w, box.h);
    if (boxes.size === 0) return false;
    const start = inkAt(node.ink, now);
    node.kids = [];
    for (const k of kids) {
      const rel = boxes.get(k.id);
      if (!rel) continue;
      let kid = this.nodes.get(k.id);
      if (!kid) {
        kid = { id: k.id, parent: node.id, cell: k, rel, kids: null, ink: { from: start, to: start, at: now } };
        this.nodes.set(k.id, kid);
      }
      kid.rel = rel;
      node.kids.push(k.id);
    }
    return true;
  }

  /**
   * One beat. The ink of this beat and, while a correction runs, one part of it, in the same 600 ms
   * with the same ease. A new mismatch joins the running correction: the next part goes toward the
   * new sizes. The correction ends when a part would move less than 3 px.
   */
  beat(sizes: LiveSizes, progress: number, now: number): void {
    if (this.final) return;
    if (sizes.final) {
      this.measured(sizes, now);
      this.update(sizes, 1, now);
      this.beatChanges.push(true);
      return;
    }
    this.settled = false;
    let changed = false;
    if (this.beatsLeft === 0 && this.mismatch(sizes, progress, BEAT_START, MIN_SHARE)) {
      this.adjustments++;
      this.beatsLeft = BEATS;
    }
    if (this.beatsLeft > 0) {
      const items = this.calmItems(sizes, this.weights(sizes, progress));
      // Equal parts of what is left; the calm rule also keeps every corner within 40 px.
      this.calm.opt.alpha = 1 / Math.max(1, this.beatsLeft);
      const frame = calmStep(this.calm, items);
      this.calm.opt.alpha = 1;
      let moved = 0;
      const pieces = frame.tops.map((r) => {
        moved = Math.max(moved, Math.abs(r.x - r.px), Math.abs(r.y - r.py), Math.abs(r.x + r.w - r.px - r.pw), Math.abs(r.y + r.h - r.py - r.ph));
        return { id: Number(r.uid), from: { x: r.px, y: r.py, w: r.pw, h: r.ph }, to: { x: r.x, y: r.y, w: r.w, h: r.h } };
      });
      this.stage = { at: now, ms: INK_MS, pieces };
      if (moved > 0) {
        this.beatsMoved++;
        this.maxBeatMove = Math.max(this.maxBeatMove, moved);
        this.moveTimes.push(now);
        changed = true;
      }
      this.beatsLeft = Math.max(1, this.beatsLeft - 1);
      // Hysteresis: a correction starts past a factor of 2.5 and ends when every territory is within 1.5 of
      // its estimate (or a part moves less than 3 px), with no relocated piece left; then they stand still.
      const ghosts = frame.tops.some((r) => r.ghost && r.w * r.h > 0);
      if (!ghosts && (moved < MIN_MOVE_PX || !this.mismatch(sizes, progress, SETTLED, MIN_SHARE / 2))) {
        this.beatsLeft = 0;
        this.settled = true;
      }
    } else {
      // No correction: the territories stand where the last beat left them.
      this.stage = { at: now, ms: 0, pieces: this.stage.pieces.map((p) => ({ id: p.id, from: p.to, to: p.to })) };
    }
    changed = this.update(sizes, progress, now) || changed;
    this.beatChanges.push(changed);
  }

  /** A territory is more than factor off its estimate (by at least minShare of the sheet), a top cell has none, or a gone folder still has one. */
  private mismatch(sizes: LiveSizes, progress: number, factor: number, minShare: number): boolean {
    const weights = this.weights(sizes, progress);
    const sum = [...weights.values()].reduce((a, b) => a + b, 0);
    const total = sum + (sizes.total !== null && this.mode === "guess" ? Math.max(0, sizes.total - sum) : 0);
    if (total <= 0) return false;
    const area = this.opt.W * this.opt.H;
    const top = tops(sizes);
    for (const c of top) {
      const target = (weights.get(c.id) ?? 0) / total;
      const rect = this.restRect(c.id);
      if (!rect) {
        if (target > 0.002) return true;
        continue;
      }
      const share = (rect.w * rect.h) / area;
      if (target > factor * share && target - share > minShare) return true;
      // Too large: only a read folder starts a correction (its size is final); while one runs, any.
      if ((c.state === 2 || factor < BEAT_START) && target * factor < share && share - target > minShare) return true;
    }
    // A territory whose folder is gone from the disk is white paper that no ink will fill.
    const present = new Set(top.map((c) => c.id));
    for (const p of this.stage.pieces) if (p.id !== UNKNOWN && !present.has(p.id) && (p.to.w * p.to.h) / area > minShare) return true;
    return false;
  }

  /** Include the containing folders so the preview can use the sheet's regions and seams. */
  cells(now: number): FogCell[] {
    const out: FogCell[] = [];
    const seen = new Map<number, number>();
    const visit = (id: number, rect: Box, occ: number, parent: number) => {
      const node = this.nodes.get(id);
      if (!node || !this.present.has(id)) return;
      const slot = out.push({ id, occ, rect, parent, leaf: node.kids === null, group: node.cell.group,
        kind: node.cell.kind, ink: inkAt(node.ink, now), read: node.cell.state === 2 });
      if (node.kids !== null) {
        for (const kid of node.kids) {
          const k = this.nodes.get(kid)!;
          visit(kid, place(k.rel!, rect), occ, slot);
        }
      }
    };
    for (const p of this.pieces(now)) {
      const occ = seen.get(p.id) ?? 0;
      seen.set(p.id, occ + 1);
      visit(p.id, p.rect, occ, 0);
    }
    return out;
  }

  leaves(now: number): FogLeaf[] {
    return this.cells(now).filter((cell) => cell.leaf);
  }

  /** The share of the sheet with ink: the area of each leaf times its ink. It does not go down while the territories stand still. */
  developed(now: number): number {
    const area = this.opt.W * this.opt.H;
    let sum = 0;
    for (const leaf of this.leaves(now)) sum += leaf.rect.w * leaf.rect.h * leaf.ink;
    return area > 0 ? sum / area : 0;
  }

  /** The number of leaves and of carved cells, for tests and ?debug=1. */
  counts(): { leaves: number; split: number } {
    let leaves = 0;
    let split = 0;
    for (const n of this.nodes.values()) {
      if (!this.present.has(n.id)) continue;
      if (n.kids !== null) split++;
      else leaves++;
    }
    return { leaves, split };
  }
}

function tops(sizes: LiveSizes): LiveCell[] {
  return sizes.cells.filter((c) => c.parent === 0);
}
