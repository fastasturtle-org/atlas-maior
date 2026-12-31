import type { SetDeleteProgress } from "../api/set.ts";
import { formatCount, formatFigure, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import type { AppState } from "../state/app-state.ts";
import type { TreemapLayout } from "./layout.ts";
import { SetMark } from "./setmarks.ts";

/** What a delete does to a place now. */
export type RemovalStage = "waiting" | "removing" | "removed";

export interface RemovalPlace {
  slot: number;
  stage: RemovalStage;
  /** Share of the place that is gone, 0 to 1. */
  share: number;
  /** Blocks without children inside the place that the delete leaves (kept items). */
  kept: number[];
}

export interface RemovalPlate {
  slot: number;
  name: string;
  /** Item k of n of a delete of the marked items; null for one item. */
  step: { at: number; of: number } | null;
  done: { files: number; bytes: number };
  total: { files: number; bytes: number };
  /** Share of the item that is gone, 0 to 1. */
  share: number;
}

export interface RemovalView {
  places: RemovalPlace[];
  /** The plate on the item in work; null when it does not fit or the item is not on the map. */
  plate: RemovalPlate | null;
  /** The same text for the status line, when there is no plate. */
  line: string | null;
}

/** A run of plate text; `reserve` is a wider text whose width the run keeps, so that a growing number does not move the text after it. */
export interface PlateSpan {
  text: string;
  reserve?: string;
}

export type PlateLine = PlateSpan[];

/** The plate box in CSS pixels: padding and border on each side, the title line, each text line, the rule under them. */
export const PLATE = { padX: 9, padY: 12, title: 18, line: 16, rule: 8, margin: 8, maxW: 440 } as const;

/** A width guess for a text of the plate: never less than the real width at 12 px (tabular figures 6.7 px, letters less). */
export const guessWidth = (text: string): number => text.length * 7;

const SEP: PlateSpan = { text: " · " };

/** The parts of the plate text: item k of n, the files, the bytes; each with a short form for a narrow plate. */
export function plateParts(plate: RemovalPlate): { full: PlateLine; short: PlateLine }[] {
  const parts: { full: PlateLine; short: PlateLine }[] = [];
  if (plate.step) {
    const step = [{ text: `item ${formatCount(plate.step.at)} of ${formatCount(plate.step.of)}` }];
    parts.push({ full: step, short: step });
  }
  const files = { text: formatCount(plate.done.files), reserve: formatCount(plate.total.files) };
  parts.push({
    full: [files, { text: ` of ${plural(plate.total.files, "file", "files")}` }],
    short: [files, { text: plate.total.files === 1 ? " file" : " files" }],
  });
  const bytes = { text: formatFigure(plate.done.bytes), reserve: widestFigure(plate.total.bytes) };
  parts.push({ full: [bytes, { text: ` of ${formatFigure(plate.total.bytes)}` }], short: [bytes] });
  return parts;
}

/** The widest text that formatFigure can give up to a size: three figures, a point and the widest unit so far. */
function widestFigure(total: number): string {
  const unit = formatFigure(total).replace(/^[\d.]+/, "");
  return `0.00${unit.replace(/[kKGT]B$/, "MB")}`;
}

export function lineWidth(line: PlateLine, measure: (text: string) => number): number {
  let w = 0;
  for (const s of line) w += Math.max(measure(s.text), s.reserve ? measure(s.reserve) : 0);
  return w;
}

/**
 * The text lines of the plate in a width: all parts on one line; else the
 * parts wrapped at the dots, never inside a part; a part wider than the
 * width alone takes its short form (without "of" the total). Null when even
 * the short forms do not fit.
 */
export function plateLines(plate: RemovalPlate, width: number, measure: (text: string) => number): PlateLine[] | null {
  const lines: PlateLine[] = [];
  let line: PlateLine = [];
  let used = 0;
  for (const part of plateParts(plate)) {
    const full = lineWidth(part.full, measure);
    const spans = full <= width ? part.full : part.short;
    const w = spans === part.full ? full : lineWidth(spans, measure);
    if (w > width) return null;
    const sep = line.length ? lineWidth([SEP], measure) : 0;
    if (line.length && used + sep + w <= width) {
      line.push(SEP, ...spans);
      used += sep + w;
    } else {
      if (line.length) lines.push(line);
      line = [...spans];
      used = w;
    }
  }
  if (line.length) lines.push(line);
  return lines;
}

/** The plate of the item in a block of this size (CSS pixels): its text width and lines, or null when it does not fit. */
export function plateFit(plate: RemovalPlate, block: { w: number; h: number }, measure: (text: string) => number): { width: number; lines: PlateLine[] } | null {
  const width = Math.min(PLATE.maxW, block.w - 2 * PLATE.margin) - 2 * PLATE.padX;
  if (width <= 0) return null;
  const lines = plateLines(plate, width, measure);
  if (!lines) return null;
  const height = PLATE.padY + PLATE.title + lines.length * PLATE.line + PLATE.rule;
  return height + 2 * PLATE.margin <= block.h ? { width, lines } : null;
}

export function plainLine(line: PlateLine): string {
  return line.map((s) => s.text).join("");
}

interface Work {
  id: number | null;
  name: string;
  stage: RemovalStage;
  done: { files: number; bytes: number };
  total: { files: number; bytes: number };
}

/**
 * The places of the running delete on the shown map, from the last progress of
 * the server. Null when no delete removes, or the map shows another tree (the
 * new tree after the delete has none of the places).
 */
export function removalView(state: AppState, setMarks: Uint8Array | null): RemovalView | null {
  const { layout, current } = state;
  if (!layout || layout.count === 0) return null;
  const single = singleWork(state, layout.scanId);
  const set = single ? null : setWork(state, layout.scanId);
  const works = single ? [single] : set?.works;
  if (!works) return null;
  const slotOf = slotFinder(layout, current);
  const places: RemovalPlace[] = [];
  let plate: RemovalPlate | null = null;
  let line: string | null = null;
  for (const work of works) {
    const slot = slotOf(work.id);
    if (work.stage === "removing") {
      const candidate: RemovalPlate = {
        slot,
        name: work.name,
        step: set ? { at: set.step, of: set.count } : null,
        done: work.done,
        total: work.total,
        share: shareOf(work.done, work.total),
      };
      if (slot >= 0 && fits(layout, candidate, state.viewport)) plate = candidate;
      else line = `Deleting ${work.name}${set ? ` · item ${set.step} of ${set.count}` : ""} · ${bytesOf(work.done.bytes, work.total.bytes)}`;
    }
    if (slot < 0) continue;
    places.push({
      slot,
      stage: work.stage,
      share: work.stage === "removed" ? 1 : work.stage === "waiting" ? 0 : shareOf(work.done, work.total),
      kept: set && setMarks && (state.deleteSet?.kept ?? 0) > 0 ? keptLeaves(layout, slot, setMarks) : [],
    });
  }
  return { places, plate, line };
}

/**
 * The set marks with the place of a running single delete marked as in the set,
 * so the map hatches it as it hatches the set (under its labels).
 */
export function withSingleDelete(state: AppState, marks: Uint8Array | null): Uint8Array | null {
  const layout = state.layout;
  if (!layout || layout.count === 0) return marks;
  const work = singleWork(state, layout.scanId);
  const slot = work ? slotFinder(layout, state.current)(work.id) : -1;
  if (slot < 0) return marks;
  const out = marks ? marks.slice() : new Uint8Array(layout.count);
  const mark = (i: number) => {
    out[i] = SetMark.In;
    for (let c = layout.firstChild[i]!; c !== -1; c = layout.nextSibling[c]!) mark(c);
  };
  mark(slot);
  return out;
}

/** The slot of a node on the map: its block, or the whole map for the shown folder and the folders above it; -1 when not shown. */
function slotFinder(layout: TreemapLayout, current: AppState["current"]): (id: number | null) => number {
  const above = new Set<number>();
  if (current && current.id === layout.rootId) for (const a of current.ancestors) above.add(a.id);
  return (id) => {
    if (id === null) return -1;
    if (id === layout.rootId || above.has(id)) return 0;
    return layout.slotOf.get(id) ?? -1;
  };
}

/** The share that is gone: by bytes, by files when the place has no bytes. */
export function shareOf(done: { files: number; bytes: number }, total: { files: number; bytes: number }): number {
  const [d, t] = total.bytes > 0 ? [done.bytes, total.bytes] : [done.files, total.files];
  return t > 0 ? Math.min(1, Math.max(0, d / t)) : 0;
}

/** "31.3 of 58.3 GB"; with two units "512 MB of 58.3 GB". The short form of the status line, which has less room than a plate. */
export function bytesOf(done: number, total: number): string {
  const a = formatFigure(done);
  const b = formatFigure(total);
  const unit = (t: string) => t.replace(/^[\d.]+/, "");
  return unit(a) === unit(b) ? `${a.slice(0, a.length - unit(a).length)} of ${b}` : `${a} of ${b}`;
}

function singleWork(state: AppState, scanId: number): Work | null {
  const p = state.deletion?.progress;
  if (!p || p.scanId !== scanId || (p.state !== "removing" && p.state !== "done")) return null;
  return {
    id: p.id,
    name: safeText(state.deletion!.name),
    stage: p.state === "done" ? "removed" : "removing",
    done: p.removed,
    total: p.total,
  };
}

/** Skips can be known in advance. Use the server's index, or the next unfinished item between updates. */
export function setDeleteStep(p: SetDeleteProgress): number {
  const at = p.current ?? p.members.findIndex((m) => m.state === "removing" || m.state === "waiting");
  return at < 0 ? p.total.places : at + 1;
}

function setWork(state: AppState, scanId: number): { works: Work[]; step: number; count: number } | null {
  const p = state.setDeletion?.progress;
  const set = state.deleteSet;
  if (!p || !set || p.scanId !== scanId || set.scanId !== scanId || (p.state !== "removing" && p.state !== "done")) return null;
  const idOf = new Map(set.members.map((m) => [m.path, m.id]));
  const works: Work[] = [];
  for (const m of p.members) {
    if (m.state !== "waiting" && m.state !== "removing" && m.state !== "removed") continue;
    works.push({
      id: idOf.get(m.path) ?? null,
      name: safeText(m.path.slice(m.path.lastIndexOf("/") + 1)),
      stage: m.state,
      done: m.removed,
      total: m.estimate,
    });
  }
  return { works, step: setDeleteStep(p), count: p.total.places };
}

/** The block of the slot leaves room for the plate on the surface, by a width guess that is never short. */
function fits(layout: TreemapLayout, plate: RemovalPlate, viewport: { width: number; height: number }): boolean {
  const sx = layout.width > 0 ? viewport.width / layout.width : 1;
  const sy = layout.height > 0 ? viewport.height / layout.height : 1;
  return plateFit(plate, { w: layout.w[plate.slot]! * sx, h: layout.h[plate.slot]! * sy }, guessWidth) !== null;
}

/** Kept blocks without children below a slot, in paint order. */
function keptLeaves(layout: TreemapLayout, slot: number, marks: Uint8Array): number[] {
  const out: number[] = [];
  const walk = (i: number) => {
    for (let c = layout.firstChild[i]!; c !== -1; c = layout.nextSibling[c]!) {
      if (layout.firstChild[c] === -1) {
        if (marks[c] === SetMark.Kept) out.push(c);
      } else walk(c);
    }
  };
  walk(slot);
  return out;
}
