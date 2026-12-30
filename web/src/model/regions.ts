import { Kind } from "../api/types.ts";
import type { TreemapLayout } from "./layout.ts";

export interface Regions {
  roots: number[];
  owner: Int32Array;
  tone: Uint8Array;
}

const cache = new WeakMap<TreemapLayout, Regions>();
export const WASH_COUNT = 6;
export const TONES_PER_WASH = 10;

/** Open a dominant chain such as /Users/name until several places can share the sheet. */
export function regions(layout: TreemapLayout): Regions {
  if (layout.source) return regions(layout.source);
  const cached = cache.get(layout);
  if (cached) return cached;
  const { count, width, height, w, h, firstChild, nextSibling, kind, parent, id, level } = layout;
  const roots: number[] = [];
  const owner = new Int32Array(count);
  const tone = new Uint8Array(count);
  const area = (i: number) => w[i]! * h[i]!;
  const total = width * height;
  const opens = (i: number) => {
    if (area(i) <= total * 0.18) return false;
    for (let c = firstChild[i]!; c > 0; c = nextSibling[c]!) {
      if (kind[c] === Kind.Dir && area(c) >= total * 0.04) return true;
    }
    return false;
  };
  for (let i = 1; i < count; i++) {
    owner[i] = owner[parent[i]!]!;
    if (owner[i] || kind[i] === Kind.Other || opens(i)) continue;
    roots.push(i);
    owner[i] = i;
  }
  // Geometry is available even for unlabelled small siblings and saved maps.
  roots.sort((a, b) => area(b) - area(a));
  const inks = assignInks(layout, roots);
  for (let i = 1; i < count; i++) {
    const root = owner[i]!;
    if (kind[i] !== Kind.Dir && root !== i && parent[i]! > 0) {
      tone[i] = tone[parent[i]!]!;
      continue;
    }
    const key = root ? inks[root]! : WASH_COUNT;
    const small = root > 0 && area(root) < total * 0.006;
    const shade = root === i ? 0 : ((level[i]! - level[root]!) % 2) * 2 + (id[i]! & 1);
    const accent = layout.entities.has(id[i]!) || layout.places.has(id[i]!);
    tone[i] = key * TONES_PER_WASH + (small ? 5 : 0) + (accent ? 4 : shade);
  }
  const result = { roots, owner, tone };
  cache.set(layout, result);
  return result;
}

// One bit per wash along the edges of already coloured neighbours. Bound the scratch
// grid on very large displays, keeping the server's tenths of a pixel at shared joins.
function assignInks(layout: TreemapLayout, roots: number[]): Uint8Array {
  const { x, y, w, h, width, height } = layout;
  const scale = Math.min(1, 4096 / Math.max(width, height));
  const edge = (v: number) => Math.round(Math.round(v * 10) * scale / 10);
  const stride = edge(width) + 1;
  const grid = new Uint8Array(stride * (edge(height) + 1));
  const ink = new Uint8Array(layout.count);
  const used = Array<number>(WASH_COUNT).fill(0);
  const line: number[] = [];
  for (const i of roots) {
    const x0 = edge(x[i]!), x1 = edge(x[i]! + w[i]!);
    const y0 = edge(y[i]!), y1 = edge(y[i]! + h[i]!);
    line.length = 0;
    for (let a = x0; a <= x1; a++) line.push(y0 * stride + a, y1 * stride + a);
    for (let a = y0 + 1; a < y1; a++) line.push(a * stride + x0, a * stride + x1);
    let taken = 0;
    for (const pos of line) taken |= grid[pos]!;
    let best = -1;
    for (let k = 0; k < used.length; k++) {
      if (!(taken & (1 << k)) && (best < 0 || used[k]! < used[best]!)) best = k;
    }
    if (best < 0) best = used.indexOf(Math.min(...used));
    used[best]!++;
    for (const pos of line) grid[pos]! |= 1 << best;
    ink[i] = best;
  }
  return ink;
}

/** Keep the precise item as the click target and light just one enclosing folder. */
export function glowFolder(layout: TreemapLayout, labelled: ReadonlySet<number>, hover: number): number {
  if (hover <= 0 || hover >= layout.count) return -1;
  for (let slot = hover; slot > 0; slot = layout.parent[slot]!) {
    if (layout.kind[slot] === Kind.Dir && labelled.has(slot)) return slot;
  }
  return regions(layout).owner[hover] || hover;
}
