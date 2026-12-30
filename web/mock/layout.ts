import { Kind, type Metric } from "../src/api/types.ts";
import type { WireRect } from "../src/model/layout.ts";
import type { MockNode } from "./tree.ts";

interface Box {
  x: number;
  y: number;
  w: number;
  h: number;
}

export interface MockTreemap {
  rects: WireRect[];
  labels: Record<string, string>;
  /** Further members of collapsed chains, by the id of the top directory. */
  chains: Record<string, number[]>;
  /** Size in the request metric, for each labelled id. */
  values: Record<string, number>;
  truncated: boolean;
}

export interface MockTreemapOptions {
  minPx: number;
  maxRects: number;
  metric: Metric;
  /** Draw a chain of single-child directories as one rect. */
  collapse?: boolean;
  /** With both set, every rect at least this large gets a label, and every chain member. */
  labelW?: number;
  labelH?: number;
  /** The size of a node in place of its metric value (the map of only the delete set). */
  sizeOf?: (node: MockNode) => number;
}

/**
 * A squarified layout with the chain and "other" rules of the API: children
 * fill their parent, with no frame. Levels are laid out breadth first (the
 * server orders by area), so a cut by max_rects removes the deepest blocks
 * first. Both keep each directory before its children.
 */
export function layoutTreemap(root: MockNode, width: number, height: number, options: MockTreemapOptions): MockTreemap {
  const { minPx, maxRects, metric } = options;
  const byThreshold = options.labelW !== undefined && options.labelH !== undefined;
  const size = options.sizeOf ?? ((n: MockNode) => (metric === "logical" ? n.logical : n.allocated));
  const rects: WireRect[] = [];
  const labels: Record<string, string> = {};
  const chains: Record<string, number[]> = {};
  const values: Record<string, number> = {};
  let truncated = false;

  const label = (node: MockNode) => {
    labels[String(node.id)] = node.name;
    values[String(node.id)] = size(node);
  };
  const push = (id: number, parent: number, depth: number, kind: number, group: number, b: Box, age: number) =>
    rects.push([id, parent, depth, kind, group, round1(b.x), round1(b.y), round1(b.w), round1(b.h), age]);
  /** Emits a rect and returns the node whose children fill it (the deepest member of a chain). */
  const emit = (node: MockNode, parent: number, depth: number, b: Box): { inner: MockNode; depth: number } => {
    push(node.id, parent, depth, node.kind, node.kind === Kind.File ? node.group : -1, b, node.age);
    let inner = node;
    const members: number[] = [];
    if (options.collapse && node.kind === Kind.Dir) {
      while (inner.children.length === 1 && inner.children[0]!.kind === Kind.Dir && size(inner.children[0]!) > 0) {
        inner = inner.children[0]!;
        members.push(inner.id);
      }
    }
    if (members.length > 0) chains[String(node.id)] = members;
    if (byThreshold) {
      // By the sizes of the wire (one decimal), so that a block of 39.96 px sent as 40 has its label.
      if (round1(b.w) >= options.labelW! && round1(b.h) >= options.labelH!) label(node);
      if (members.length > 0) {
        label(node);
        for (let m = node; m !== inner; ) {
          m = m.children[0]!;
          label(m);
        }
      }
    }
    return { inner, depth: depth + members.length };
  };

  const top = emit(root, root.parent ? root.parent.id : -1, 0, { x: 0, y: 0, w: width, h: height });
  const queue: { id: number; node: MockNode; box: Box; depth: number }[] = [
    { id: root.id, node: top.inner, box: { x: 0, y: 0, w: width, h: height }, depth: top.depth },
  ];

  for (let q = 0; q < queue.length && !truncated; q++) {
    const { id, node, box, depth } = queue[q]!;
    if (node.kind !== Kind.Dir) continue;
    if (box.w < minPx || box.h < minPx) continue;
    const kids = node.children.filter((c) => size(c) > 0).sort((a, b) => size(b) - size(a));
    if (kids.length === 0) continue;

    let keep = kids.length;
    let boxes = squarify(kids.map(size), box);
    while (keep > 0) {
      const small = boxes.findIndex((b, i) => i < keep && Math.min(b.w, b.h) < minPx);
      if (small === -1) break;
      keep = small;
      const rest = kids.slice(keep).reduce((sum, c) => sum + size(c), 0);
      boxes = squarify([...kids.slice(0, keep).map(size), rest], box);
    }

    for (let i = 0; i < boxes.length; i++) {
      if (rects.length >= maxRects) {
        truncated = true;
        break;
      }
      const b = boxes[i]!;
      if (i >= keep) {
        if (Math.min(b.w, b.h) >= 1) {
          const rest = kids.slice(keep);
          push(-1, id, depth + 1, Kind.Other, -1, b, newestAge(rest));
        }
        continue;
      }
      const child = kids[i]!;
      const made = emit(child, id, depth + 1, b);
      if (child.kind === Kind.Dir) queue.push({ id: child.id, node: made.inner, box: b, depth: made.depth });
    }
  }
  return { rects, labels, chains, values, truncated };
}

/** The class of the newest of the joined items (the smallest class), -1 when none is known. */
function newestAge(nodes: readonly MockNode[]): number {
  let age = -1;
  for (const n of nodes) if (n.age >= 0 && (age < 0 || n.age < age)) age = n.age;
  return age;
}

/** Squarified treemap (Bruls, Huizing, van Wijk); values should come largest first. */
export function squarify(values: readonly number[], box: Box): Box[] {
  const total = values.reduce((a, b) => a + b, 0);
  const out: Box[] = [];
  if (total <= 0 || box.w <= 0 || box.h <= 0) return values.map(() => ({ x: box.x, y: box.y, w: 0, h: 0 }));
  const scale = (box.w * box.h) / total;
  const areas = values.map((v) => v * scale);
  let { x, y, w, h } = box;
  let i = 0;
  while (i < areas.length) {
    const side = Math.min(w, h);
    let j = i + 1;
    let sum = areas[i]!;
    let min = sum;
    let max = sum;
    while (j < areas.length) {
      const a = areas[j]!;
      if (worst(sum + a, Math.min(min, a), Math.max(max, a), side) > worst(sum, min, max, side)) break;
      sum += a;
      min = Math.min(min, a);
      max = Math.max(max, a);
      j++;
    }
    if (w >= h) {
      const colW = h > 0 ? sum / h : 0;
      let cy = y;
      for (let k = i; k < j; k++) {
        const ih = colW > 0 ? areas[k]! / colW : 0;
        out.push({ x, y: cy, w: colW, h: ih });
        cy += ih;
      }
      x += colW;
      w -= colW;
    } else {
      const rowH = w > 0 ? sum / w : 0;
      let cx = x;
      for (let k = i; k < j; k++) {
        const iw = rowH > 0 ? areas[k]! / rowH : 0;
        out.push({ x: cx, y, w: iw, h: rowH });
        cx += iw;
      }
      y += rowH;
      h -= rowH;
    }
    i = j;
  }
  return out;
}

/** Worst aspect ratio of a row of blocks with this total, smallest and largest area, laid along `side`. */
function worst(sum: number, min: number, max: number, side: number): number {
  const s2 = side * side;
  const sum2 = sum * sum;
  return Math.max((s2 * max) / sum2, sum2 / (s2 * min));
}

function round1(v: number): number {
  return Math.round(v * 10) / 10;
}
