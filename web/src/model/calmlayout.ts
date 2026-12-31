/**
 * A calm two-level treemap for the live map of a scan (add-live-scan-map). The page feeds it the
 * sizes of the top items and their children once a step; it gives the rects to draw.
 *
 * State: a cut tree (guillotine) per level. Each cut keeps its shown share `f`. Each step:
 *   1. new items join with zero area, vanished items get the goal zero (nothing moves yet);
 *   2. repair: slivers (and sometimes a whole subtree) are "relocated": the old piece gets the
 *      goal zero and a new piece of the same item starts with zero area in a better place;
 *   3. every cut moves toward its true share, but its two ends move at most B px;
 *   4. a subtree that is small enough is replaced by its squarified layout when no corner
 *      in it moves more than freeShare * B;
 *   5. pieces that reached zero area are removed.
 * Every frame is a tiling by construction (the tree is laid out top-down), and no corner of
 * any rectangle moves more than B px per step (see chase()). Port of the research rule in
 * the scratch folder `layout-algo/layout.mjs`, default mode only.
 */

export interface CalmOptions {
  W: number;
  H: number;
  /** Hard bound: no corner of any rectangle moves more than B px per step. */
  B: number;
  /** Part of B that a free re-squarify may use. */
  freeShare: number;
  /** Chase fraction per step (before the px bound). */
  alpha: number;
  /** Each child tree looks for repairs every this many steps (saves time). */
  planEvery: number;
  /** Relocation candidates examined per tree per step. */
  movers: number;
  /** Exact evaluations per candidate place. */
  topK: number;
  /** A relocation must gain this much cost, plus relCost * area share * (1 + steps to collapse). */
  relMargin: number;
  relCost: number;
  /** A tree whose sizes did not change for this many steps is quiet, and relocation costs quietCost as much there. */
  quietSteps: number;
  quietCost: number;
  /** Largest share of a tree that one wipe may take while sizes still change. */
  wipeShare: number;
  /** Largest subtree (leaves) that may be laid out again in place by a wipe. */
  wipeMax: number;
  /** Pieces thinner than 1:badAspect are slivers; all slivers of a tree move together. */
  badAspect: number;
  /** Most pieces in one group move. */
  groupMax: number;
  /** No new relocation while more than this share of a tree is in flight. */
  transit: number;
  /** Steps before a new piece may be relocated again. */
  cooldown: number;
  /** Largest subtree (leaves) and side (px) for a free re-squarify; it must gain freeMargin of the subtree cost. */
  freeLeaves: number;
  freeSpan: number;
  freeMargin: number;
  /** A new item is placed as if it had at least this share of the mean item weight. */
  birthGuess: number;
  /** Weight of the per-item (unweighted) part of the cost; items smaller than minArea px² count less there. */
  mu: number;
  minArea: number;
}

export const CALM_DEFAULTS: CalmOptions = {
  W: 784,
  H: 588,
  B: 40,
  freeShare: 0.5,
  alpha: 1,
  planEvery: 2,
  movers: 2,
  topK: 4,
  relMargin: 0.005,
  relCost: 1.0,
  quietSteps: 2,
  quietCost: 0.3,
  wipeShare: 0.25,
  wipeMax: 400,
  badAspect: 5,
  groupMax: 64,
  transit: 0.12,
  cooldown: 4,
  freeLeaves: 48,
  freeSpan: 200,
  freeMargin: 0.1,
  birthGuess: 0,
  mu: 1,
  minArea: 400,
};

/** The sizes of one step: top items, each with children or with a size of its own. */
export interface CalmItem {
  id: string;
  size?: number;
  children?: readonly { id: string; size: number }[];
}

/**
 * One rect of a frame. (px..ph) is where it was in the frame before (a line for a new piece).
 * A ghost is the old piece of a relocated item: it shrinks to a line while the new piece grows.
 */
export interface CalmRect {
  key: string;
  uid: string;
  top: string;
  ghost: boolean;
  x: number;
  y: number;
  w: number;
  h: number;
  px: number;
  py: number;
  pw: number;
  ph: number;
}

export interface CalmFrame {
  tops: CalmRect[];
  rects: CalmRect[];
}

/*
 * Rect fields: (px,py,pw,ph) before this step and (x,y,w,h) after it; (qx..) and (ux..) are the same
 * for the second instance of the container (a relocating parent). (rx..) is the layout by true shares.
 */
interface Geometry {
  p: Cut | null;
  T: number;
  S: number;
  cnt: number;
  pos: number;
  rx: number;
  ry: number;
  rw: number;
  rh: number;
  px: number;
  py: number;
  pw: number;
  ph: number;
  x: number;
  y: number;
  w: number;
  h: number;
  qx: number;
  qy: number;
  qw: number;
  qh: number;
  ux: number;
  uy: number;
  uw: number;
  uh: number;
}

interface Leaf extends Geometry {
  leaf: true;
  id: string;
  key: string;
  /** True share of the leaf inside its tree. */
  t: number;
  ghost: boolean;
  dead: boolean;
  born: number;
}

/** dir 0: a left of b. dir 1: a above b. f: shown share of a inside the cut (the state). */
interface Cut extends Geometry {
  leaf: false;
  dir: 0 | 1;
  f: number;
  a: Piece;
  b: Piece;
}

type Piece = Leaf | Cut;

interface Tree {
  root: Piece | null;
  live: Map<string, Leaf>;
  ghost: Map<string, Leaf>;
  leaves: Leaf[];
  quiet: number;
  idle: number;
  busy: boolean;
  A: number;
  npos: number;
}

export interface CalmState {
  opt: CalmOptions;
  step: number;
  seq: number;
  top: Tree;
  kids: Map<string, Tree>;
  frame: CalmFrame | null;
}

interface Normal {
  id: string;
  size: number;
  ch: { id: string; size: number }[];
}

type Weight = (l: Leaf) => number;

function geometry(): Geometry {
  return { p: null, T: 0, S: 0, cnt: 0, pos: 0, rx: 0, ry: 0, rw: 0, rh: 0, px: 0, py: 0, pw: 0, ph: 0, x: 0, y: 0, w: 0, h: 0, qx: 0, qy: 0, qw: 0, qh: 0, ux: 0, uy: 0, uw: 0, uh: 0 };
}

function mkLeaf(st: { seq: number; step: number }, id: string, t: number): Leaf {
  return { ...geometry(), leaf: true, id, key: `${id}#${st.seq++}`, t, ghost: false, dead: false, born: st.step, cnt: 1 };
}

function mkNode(dir: 0 | 1, a: Piece, b: Piece, f = 0.5): Cut {
  const n: Cut = { ...geometry(), leaf: false, dir, f, a, b };
  a.p = n;
  b.p = n;
  return n;
}

function replace(tree: Tree, old: Piece, neu: Piece): void {
  const p = old.p;
  neu.p = p;
  if (!p) tree.root = neu;
  else if (p.a === old) p.a = neu;
  else p.b = neu;
}

/** X joins beside N with no area: nothing moves. */
function wrap(tree: Tree, N: Piece, X: Piece, dir: 0 | 1, after: boolean): Cut {
  const p = N.p;
  const wasA = p !== null && p.a === N;
  const m = after ? mkNode(dir, N, X, 1) : mkNode(dir, X, N, 0);
  m.p = p;
  if (!p) tree.root = m;
  else if (wasA) p.a = m;
  else p.b = m;
  return m;
}

function removeLeaf(tree: Tree, L: Leaf): void {
  const p = L.p;
  if (!p) {
    tree.root = null;
    return;
  }
  replace(tree, p, p.a === L ? p.b : p.a);
}

function relink(n: Piece): void {
  if (n.leaf) return;
  n.a.p = n;
  n.b.p = n;
  relink(n.a);
  relink(n.b);
}

function collect(n: Piece, out: Leaf[]): Leaf[] {
  if (n.leaf) out.push(n);
  else {
    collect(n.a, out);
    collect(n.b, out);
  }
  return out;
}

function sumT(n: Piece): void {
  if (n.leaf) {
    n.T = n.t;
    n.cnt = 1;
    n.pos = n.t > 0 ? 1 : 0;
    return;
  }
  sumT(n.a);
  sumT(n.b);
  n.T = n.a.T + n.b.T;
  n.cnt = n.a.cnt + n.b.cnt;
  n.pos = n.a.pos + n.b.pos;
}

/** Shown share of every piece inside the tree. */
function shares(n: Piece, S: number): void {
  n.S = S;
  if (n.leaf) return;
  shares(n.a, S * n.f);
  shares(n.b, S - S * n.f);
}

/** Sets the cuts of a (new) subtree from leaf weights. */
function setCuts(n: Piece, wOf: Weight): number {
  if (n.leaf) return wOf(n);
  const a = setCuts(n.a, wOf);
  const b = setCuts(n.b, wOf);
  n.f = a + b > 0 ? a / (a + b) : 0.5;
  return a + b;
}

/** Layout by true shares; fills rx, ry, rw, rh of every piece. */
function layT(n: Piece, x: number, y: number, w: number, h: number, nodes?: Piece[]): void {
  n.rx = x;
  n.ry = y;
  n.rw = w;
  n.rh = h;
  nodes?.push(n);
  if (n.leaf) return;
  const f = n.T > 0 ? n.a.T / n.T : 0.5;
  if (n.dir === 0) {
    layT(n.a, x, y, w * f, h, nodes);
    layT(n.b, x + w * f, y, w - w * f, h, nodes);
  } else {
    layT(n.a, x, y, w, h * f, nodes);
    layT(n.b, x, y + h * f, w, h - h * f, nodes);
  }
}

type RectSlot = "previous" | "previousCopy" | "current" | "currentCopy";

/** Split the parent once per instance. Keep the second child's extent as the exact remainder. */
function splitRect(n: Cut, x: number, y: number, w: number, h: number, slot: RectSlot): void {
  const { a, b, f } = n;
  const sideBySide = n.dir === 0;
  const aw = sideBySide ? w * f : w;
  const ah = sideBySide ? h : h * f;
  const bx = sideBySide ? x + aw : x;
  const by = sideBySide ? y : y + ah;
  const bw = sideBySide ? w - aw : w;
  const bh = sideBySide ? h : h - ah;

  // Direct field stores keep the hot path free of temporary rectangles and dynamic keys.
  switch (slot) {
    case "previous":
      a.px = x;
      a.py = y;
      a.pw = aw;
      a.ph = ah;
      b.px = bx;
      b.py = by;
      b.pw = bw;
      b.ph = bh;
      return;
    case "previousCopy":
      a.qx = x;
      a.qy = y;
      a.qw = aw;
      a.qh = ah;
      b.qx = bx;
      b.qy = by;
      b.qw = bw;
      b.qh = bh;
      return;
    case "current":
      a.x = x;
      a.y = y;
      a.w = aw;
      a.h = ah;
      b.x = bx;
      b.y = by;
      b.w = bw;
      b.h = bh;
      return;
    case "currentCopy":
      a.ux = x;
      a.uy = y;
      a.uw = aw;
      a.uh = ah;
      b.ux = bx;
      b.uy = by;
      b.uw = bw;
      b.uh = bh;
      return;
  }
}

// Pass only the node on the rare relocation path. This avoids boxing four coordinates
// when the engine leaves these calls out of line.
function splitPreviousCopy(n: Cut): void {
  splitRect(n, n.qx, n.qy, n.qw, n.qh, "previousCopy");
}

function splitCurrentCopy(n: Cut): void {
  splitRect(n, n.ux, n.uy, n.uw, n.uh, "currentCopy");
}

/** Lay out the previous frame, including a second instance when a parent relocates. */
function layPrev(n: Piece, two: boolean): void {
  if (n.leaf) return;
  splitRect(n, n.px, n.py, n.pw, n.ph, "previous");
  if (two) splitPreviousCopy(n);
  layPrev(n.a, two);
  layPrev(n.b, two);
}

/** Update one cut. chase() chooses a new share at each cut as it descends. */
function split(n: Cut, two: boolean): void {
  splitRect(n, n.x, n.y, n.w, n.h, "current");
  if (two) splitCurrentCopy(n);
}

function layCur(n: Piece, two: boolean): void {
  if (n.leaf) return;
  split(n, two);
  layCur(n.a, two);
  layCur(n.b, two);
}

/** How far a rect is from "nice": its aspect, weighted by area and, a little, per item. */
export function rectCost(w: number, h: number, A: number, n: number, o: CalmOptions, cnt: number): number {
  if (!(w > 0 && h > 0)) return 0;
  let ar = w > h ? w / h : h / w;
  if (ar > 25) ar = 25;
  const g = ar - 1 + (ar > 4 ? 2 * (ar - 4) : 0);
  const a = w * h;
  return g * (a / A + ((o.mu * cnt) / n) * Math.min(1, a / (o.minArea * cnt)));
}

function costT(n: Piece, A: number, cnt: number, o: CalmOptions): number {
  if (n.leaf) return rectCost(n.rw, n.rh, A, cnt, o, 1);
  return costT(n.a, A, cnt, o) + costT(n.b, A, cnt, o);
}

function chain(row: readonly Piece[], dir: 0 | 1): Piece {
  if (row.length === 1) return row[0]!;
  const m = row.length >> 1;
  return mkNode(dir, chain(row.slice(0, m), dir), chain(row.slice(m), dir));
}

/** The squarified layout as a cut tree; leaves must be sorted by weight, largest first. */
function buildSq(leaves: readonly Leaf[], wOf: Weight, w: number, h: number): Piece {
  const n = leaves.length;
  if (n === 1) return leaves[0]!;
  let total = 0;
  for (let i = 0; i < n; i++) total += wOf(leaves[i]!);
  if (!(total > 0) || !(w > 0 && h > 0)) return chain(leaves, w >= h ? 0 : 1);
  const scale = (w * h) / total;
  const short = Math.min(w, h);
  const s2 = short * short;
  const rmax = wOf(leaves[0]!) * scale;
  let i = 0;
  let sum = 0;
  let best = Infinity;
  for (; i < n; i++) {
    const a = wOf(leaves[i]!) * scale;
    const q = sum + a;
    const worst = a > 0 ? Math.max((s2 * rmax) / (q * q), (q * q) / (s2 * a)) : Infinity;
    if (i > 0 && worst > best) break;
    best = worst;
    sum = q;
  }
  const wide = w >= h;
  const rowNode = chain(leaves.slice(0, i), wide ? 1 : 0);
  if (i === n) return rowNode;
  const th = sum / short;
  const rest = buildSq(leaves.slice(i), wOf, wide ? w - th : w, wide ? h : h - th);
  return mkNode(wide ? 0 : 1, rowNode, rest);
}

const byWeight = (wOf: Weight) => (a: Leaf, b: Leaf) => wOf(b) - wOf(a) || (a.key < b.key ? -1 : a.key > b.key ? 1 : 0);

function normalize(sizes: readonly CalmItem[]): Normal[] {
  const items: Normal[] = [];
  for (const it of sizes) {
    const src = it.children && it.children.length > 0 ? it.children : [{ id: "", size: it.size ?? 0 }];
    const ch: { id: string; size: number }[] = [];
    let s = 0;
    for (const c of src) {
      if (c.size > 0) {
        ch.push(c);
        s += c.size;
      }
    }
    if (s > 0) items.push({ id: it.id, size: s, ch });
  }
  return items;
}

/** The two-level squarified layout of `sizes`, for tests: uid ("top/child") to [x, y, w, h]. */
export function squarifyLayout(sizes: readonly CalmItem[], W: number, H: number): { rects: Map<string, [number, number, number, number]>; tops: Map<string, [number, number, number, number]> } {
  const st = { seq: 0, step: 0 };
  const items = normalize(sizes);
  const rects = new Map<string, [number, number, number, number]>();
  const tops = new Map<string, [number, number, number, number]>();
  if (items.length === 0) return { rects, tops };
  const total = items.reduce((s, it) => s + it.size, 0);
  const tl = items.map((it) => ({ leaf: mkLeaf(st, it.id, it.size / total), it }));
  tl.sort((a, b) => byWeight((l) => l.t)(a.leaf, b.leaf));
  const root = buildSq(
    tl.map((x) => x.leaf),
    (l) => l.t,
    W,
    H,
  );
  sumT(root);
  layT(root, 0, 0, W, H);
  for (const { leaf: l, it } of tl) {
    tops.set(l.id, [l.rx, l.ry, l.rw, l.rh]);
    const cl = it.ch.map((c) => mkLeaf(st, c.id, c.size / it.size));
    cl.sort(byWeight((c) => c.t));
    const cr = buildSq(cl, (c) => c.t, l.rw, l.rh);
    sumT(cr);
    layT(cr, l.rx, l.ry, l.rw, l.rh);
    for (const c of cl) rects.set(`${l.id}/${c.id}`, [c.rx, c.ry, c.rw, c.rh]);
  }
  return { rects, tops };
}

/** A temporary block of the true shares ws (largest first): one leaf, or a squarified block. */
function tempBlock(ws: readonly number[], w: number, h: number): Piece {
  const st = { seq: 0, step: 0 };
  const ls = ws.map((t) => {
    const l = mkLeaf(st, "", t);
    l.pos = 1;
    return l;
  });
  if (ls.length === 1) return ls[0]!;
  return buildSq(ls, (l) => l.t, w, h);
}

interface Place {
  node: Piece;
  dir: 0 | 1;
  cost: number;
  xw: number;
  xh: number;
}

/**
 * Where to put new pieces of the true shares ws (largest first). Ranks every (node, direction) by
 * a local estimate and lays out the best few exactly.
 */
function findPlace(tree: Tree, ws: readonly number[], W: number, H: number, o: CalmOptions): Place | null {
  const root = tree.root!;
  if (!(W > 1 && H > 1)) {
    W = 100;
    H = 100;
  }
  sumT(root);
  const nodes: Piece[] = [];
  layT(root, 0, 0, W, H, nodes);
  let wx = 0;
  for (const t of ws) wx += t;
  const A = W * H;
  const m = ws.length;
  const n = root.pos + m;
  const k = o.topK;
  const best: { est: number; N: Piece; dir: 0 | 1; xw: number; xh: number }[] = [];
  for (const N of nodes) {
    const f = wx / (N.T + wx);
    if (!(f > 0 && f < 1)) continue;
    const c0 = rectCost(N.rw, N.rh, A, n, o, N.pos || 1);
    for (const dir of [0, 1] as const) {
      const xw = dir === 0 ? N.rw * f : N.rw;
      const xh = dir === 0 ? N.rh : N.rh * f;
      const nw = dir === 0 ? N.rw - xw : N.rw;
      const nh = dir === 0 ? N.rh : N.rh - xh;
      const est = rectCost(xw, xh, A, n, o, m) + rectCost(nw, nh, A, n, o, N.pos || 1) - c0;
      if (best.length < k || est < best[best.length - 1]!.est) {
        let j = best.length < k ? best.length : k - 1;
        while (j > 0 && best[j - 1]!.est > est) {
          best[j] = best[j - 1]!;
          j--;
        }
        best[j] = { est, N, dir, xw, xh };
        if (best.length > k) best.length = k;
      }
    }
  }
  if (best.length === 0) return null;
  let res: Place | null = null;
  for (const c of best) {
    const X = tempBlock(ws, c.xw, c.xh);
    const mid = wrap(tree, c.N, X, c.dir, true);
    sumT(tree.root!);
    layT(tree.root!, 0, 0, W, H);
    const cost = costT(tree.root!, A, n, o);
    replace(tree, mid, c.N);
    if (!res || cost < res.cost - 1e-12) res = { node: c.N, dir: c.dir, cost, xw: c.xw, xh: c.xh };
  }
  return res;
}

function newTree(): Tree {
  return { root: null, live: new Map(), ghost: new Map(), leaves: [], quiet: 0, idle: Number.NaN, busy: false, A: 0, npos: 1 };
}

/** Births, deaths and new targets; all edits have zero shown area, so nothing moves yet. */
function syncTree(st: CalmState, tree: Tree, targets: Map<string, number>, W: number, H: number): void {
  const o = st.opt;
  let delta = 0;
  for (const [id, leaf] of tree.live) {
    const t = targets.get(id);
    const old = leaf.t;
    if (t === undefined) {
      leaf.t = 0;
      leaf.dead = true;
    } else {
      leaf.t = t;
      leaf.dead = false;
    }
    delta = Math.max(delta, Math.abs(leaf.t - old));
  }
  const births: [string, number][] = [];
  for (const [id, t] of targets) if (!tree.live.has(id)) births.push([id, t]);
  tree.quiet = delta < 1e-6 && births.length === 0 ? tree.quiet + 1 : 0;
  if (births.length === 0) return;
  births.sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1));
  if (!tree.root) {
    const ls = births.map(([id, t]) => {
      const l = mkLeaf(st, id, t);
      tree.live.set(id, l);
      return l;
    });
    tree.root = buildSq(ls, (l) => l.t, W > 1 ? W : 1, H > 1 ? H : 1);
    tree.root.p = null;
    setCuts(tree.root, (l) => l.t);
    return;
  }
  for (const [id, t] of births) {
    const leaf = mkLeaf(st, id, t);
    const guess = Math.max(t, o.birthGuess / Math.max(1, tree.root.pos + 1));
    const pl = findPlace(tree, [guess], W, H, o);
    if (pl) wrap(tree, pl.node, leaf, pl.dir, true);
    else wrap(tree, tree.root, leaf, W >= H ? 0 : 1, true);
    tree.live.set(id, leaf);
  }
}

/**
 * Relocation: the old piece becomes a ghost (goal 0) and a new piece of the same item starts at
 * zero area in a better place. All slivers of a tree go together, into one new squarified block.
 */
function planReloc(st: CalmState, tree: Tree, W: number, H: number): void {
  const o = st.opt;
  if (!o.movers || !tree.root || tree.root.leaf || !(W > 8 && H > 8)) return;
  // A quiet tree where the last search found nothing, in a container of the same shape: nothing new to find.
  const shape = Math.log(W / H);
  if (tree.quiet > o.quietSteps && tree.ghost.size === 0 && Math.abs(shape - tree.idle) < 0.05) return;
  tree.idle = Number.NaN;
  tree.busy = true;
  const done = planMoves(st, tree, W, H);
  if (!done && tree.quiet >= o.quietSteps && tree.ghost.size === 0) tree.idle = shape;
}

function planMoves(st: CalmState, tree: Tree, W: number, H: number): boolean {
  const o = st.opt;
  const root = (): Piece => tree.root!;
  let fl = 0;
  shares(root(), 1);
  for (const g of tree.ghost.values()) fl += g.S;
  if (fl > o.transit) return true;
  const A = W * H;
  const quiet = tree.quiet >= o.quietSteps;
  const relCost = o.relCost * (quiet ? o.quietCost : 1);
  sumT(root());
  layT(root(), 0, 0, W, H);
  const n = root().pos;
  const cand: { leaf: Leaf; c: number; ar: number }[] = [];
  for (const leaf of tree.live.values()) {
    if (leaf.dead || !(leaf.t > 0) || tree.ghost.has(leaf.id) || st.step - leaf.born < o.cooldown) continue;
    const c = rectCost(leaf.rw, leaf.rh, A, n, o, 1);
    if (c > 0) cand.push({ leaf, c, ar: leaf.rw > leaf.rh ? leaf.rw / leaf.rh : leaf.rh / leaf.rw });
  }
  cand.sort((a, b) => b.c - a.c || (a.leaf.key < b.leaf.key ? -1 : 1));
  const tryMove = (group: Leaf[]): boolean => {
    sumT(root());
    layT(root(), 0, 0, W, H);
    const cost0 = costT(root(), A, n, o);
    let pen = 0;
    let cx = 0;
    let cy = 0;
    let wsum = 0;
    let flown = 0;
    for (const X of group) {
      pen += relCost * X.t * (1 + (X.p!.dir === 0 ? X.rw : X.rh) / o.B);
      cx += (X.rx + X.rw / 2) * X.t;
      cy += (X.ry + X.rh / 2) * X.t;
      wsum += X.t;
      flown += X.S;
    }
    group.sort((a, b) => b.t - a.t || (a.key < b.key ? -1 : 1));
    const ws = group.map((X) => X.t);
    for (const X of group) X.t = 0;
    const pl = findPlace(tree, ws, W, H, o);
    if (!pl || !(cost0 - pl.cost > o.relMargin + pen)) {
      group.forEach((X, i) => {
        X.t = ws[i]!;
      });
      return false;
    }
    sumT(root());
    layT(root(), 0, 0, W, H);
    const N = pl.node;
    const after = pl.dir === 0 ? cx / wsum > N.rx + N.rw / 2 : cy / wsum > N.ry + N.rh / 2;
    const fresh = group.map((X, i) => {
      const nl = mkLeaf(st, X.id, ws[i]!);
      X.ghost = true;
      tree.ghost.set(X.id, X);
      tree.live.set(X.id, nl);
      return nl;
    });
    const block = fresh.length === 1 ? fresh[0]! : buildSq(fresh, (l) => l.t, pl.xw, pl.xh);
    setCuts(block, (l) => l.t);
    wrap(tree, N, block, pl.dir, after);
    fl += flown;
    return true;
  };
  // The slivers, worst first, as many as the transit cap allows.
  const group: Leaf[] = [];
  let ga = 0;
  for (const c of cand) {
    if (c.ar < o.badAspect || group.length >= o.groupMax) continue;
    if (fl + ga + c.leaf.S > o.transit) continue;
    group.push(c.leaf);
    ga += c.leaf.S;
  }
  if (group.length > 1 && tryMove(group)) return true;
  // Wipe: lay a whole subtree out again in its own place. The new squarified block grows from one
  // side of the subtree's rect while the old pieces are pressed out at the other side.
  if (o.wipeMax > 1 && cand.length > 0) {
    sumT(root());
    layT(root(), 0, 0, W, H);
    let best: { gain: number; N: Cut; ls: Leaf[] } | null = null;
    let last = 1;
    for (let N = cand[0]!.leaf.p; N && N.cnt <= o.wipeMax; N = N.p) {
      if (N.cnt < 2 * last && N.p) continue;
      last = N.cnt;
      if (N.pos !== N.cnt || fl + N.S > (quiet ? Math.max(1 - fl, o.transit) : fl === 0 ? o.wipeShare : o.transit)) continue;
      const ls = collect(N, []);
      if (ls.some((l) => l.ghost || tree.ghost.has(l.id) || st.step - l.born < o.cooldown)) continue;
      const c0 = costT(N, A, n, o);
      ls.sort((a, b) => b.t - a.t || (a.key < b.key ? -1 : 1));
      const C = tempBlock(
        ls.map((l) => l.t),
        N.rw,
        N.rh,
      );
      sumT(C);
      layT(C, 0, 0, N.rw, N.rh);
      const gain = c0 - costT(C, A, n, o) - relCost * N.T * (1 + Math.min(N.rw, N.rh) / o.B) - o.relMargin;
      if (gain > 0 && (!best || gain > best.gain)) best = { gain, N, ls };
    }
    if (best) {
      const N = best.N;
      const fresh = best.ls.map((X) => {
        const nl = mkLeaf(st, X.id, X.t);
        X.t = 0;
        X.ghost = true;
        tree.ghost.set(X.id, X);
        tree.live.set(X.id, nl);
        return nl;
      });
      const block = buildSq(fresh, (l) => l.t, N.rw, N.rh);
      setCuts(block, (l) => l.t);
      wrap(tree, N, block, N.rw >= N.rh ? 1 : 0, true);
      return true;
    }
  }
  let any = false;
  for (let q = 0, tried = 0; q < cand.length && tried < o.movers && fl <= o.transit; q++) {
    const X = cand[q]!.leaf;
    if (X.ghost) continue;
    tried++;
    if (tryMove([X])) any = true;
  }
  return any;
}

function travel2(px: number, py: number, pw: number, ph: number, x: number, y: number, w: number, h: number): number {
  const dx0 = x - px;
  const dy0 = y - py;
  const dx1 = dx0 + w - pw;
  const dy1 = dy0 + h - ph;
  return (dx0 * dx0 > dx1 * dx1 ? dx0 * dx0 : dx1 * dx1) + (dy0 * dy0 > dy1 * dy1 ? dy0 * dy0 : dy1 * dy1);
}

/**
 * Free move: replace a small subtree by its squarified layout (areas kept) when every corner of
 * every piece in it stays within `lim` of where it was, in both instances.
 * Returns 1: done, 0: no gain (do not try inside), 2: too far (try the parts).
 */
function tryFree(st: CalmState, tree: Tree, N: Cut, two: boolean, lim: number): 0 | 1 | 2 {
  const o = st.opt;
  const { w, h } = N;
  const ls = collect(N, []);
  layT(N, 0, 0, w, h);
  const c0 = costT(N, tree.A, tree.npos, o);
  if (!(c0 > 0)) return 0;
  let far: 0 | 2 = 0;
  const wq: Weight = (l) => (l.t > 0 ? l.t : l.S);
  ls.sort(byWeight(wq));
  const C = buildSq(ls, wq, w, h);
  let ok = !C.leaf;
  if (ok) {
    sumT(C);
    layT(C, 0, 0, w, h);
    ok = costT(C, tree.A, tree.npos, o) < c0 * (1 - o.freeMargin);
  }
  if (ok) {
    setCuts(C, (l) => l.S);
    C.x = N.x;
    C.y = N.y;
    C.w = N.w;
    C.h = N.h;
    C.ux = N.ux;
    C.uy = N.uy;
    C.uw = N.uw;
    C.uh = N.uh;
    layCur(C, two);
    const l2 = lim * lim;
    for (const l of ls) {
      if (travel2(l.px, l.py, l.pw, l.ph, l.x, l.y, l.w, l.h) > l2 || (two && travel2(l.qx, l.qy, l.qw, l.qh, l.ux, l.uy, l.uw, l.uh) > l2)) {
        ok = false;
        far = 2;
        break;
      }
    }
  }
  if (!ok) {
    relink(N);
    return far;
  }
  C.p = null;
  C.S = N.S;
  replace(tree, N, C);
  return 1;
}

/** The limits [lo, hi] of a cut so that its two ends move at most B from where they were drawn. */
function cutRange(n: Cut, f0: number, B2: number, lo: number, hi: number, second: boolean): [number, number] {
  const [x, y, w, h, px, py, pw, ph] = second ? [n.ux, n.uy, n.uw, n.uh, n.qx, n.qy, n.qw, n.qh] : [n.x, n.y, n.w, n.h, n.px, n.py, n.pw, n.ph];
  if (n.dir === 0) {
    if (w > 1e-9) {
      const d0 = y - py;
      const d1 = d0 + h - ph;
      const r = Math.sqrt(Math.max(0, B2 - Math.max(d0 * d0, d1 * d1)));
      const cp = px + f0 * pw;
      lo = Math.max(lo, (cp - r - x) / w);
      hi = Math.min(hi, (cp + r - x) / w);
    }
  } else if (h > 1e-9) {
    const d0 = x - px;
    const d1 = d0 + w - pw;
    const r = Math.sqrt(Math.max(0, B2 - Math.max(d0 * d0, d1 * d1)));
    const cp = py + f0 * ph;
    lo = Math.max(lo, (cp - r - y) / h);
    hi = Math.min(hi, (cp + r - y) / h);
  }
  return [lo, hi];
}

/**
 * The step of one cut: move it toward the true share, as far as the bound allows.
 * Every corner of a child is a corner of n or an end of n's cut, so if the corners of n moved
 * at most B and the ends of the cut move at most B, all corners of the children moved at most B.
 */
function chase(st: CalmState, tree: Tree, n: Piece, two: boolean, free: boolean): void {
  if (n.leaf) return;
  const o = st.opt;
  const B2 = o.B * o.B;
  if (free && n.cnt <= o.freeLeaves && n.w > 0.5 && n.h > 0.5 && (n.w > n.h ? n.w : n.h) <= o.freeSpan) {
    const res = tryFree(st, tree, n, two, o.freeShare * o.B);
    if (res === 1) return;
    if (res === 0) free = false;
  }
  const f0 = n.f;
  const ft = n.T > 0 ? n.a.T / n.T : f0;
  let goal = f0 + o.alpha * (ft - f0);
  if (Math.abs(ft - goal) * (n.dir === 0 ? n.w : n.h) < 0.5) goal = ft;
  let lo = 0;
  let hi = 1;
  if (B2 < Infinity) {
    [lo, hi] = cutRange(n, f0, B2, lo, hi, false);
    if (two) [lo, hi] = cutRange(n, f0, B2, lo, hi, true);
  }
  // Keeping the cut where it is (f0) is always allowed; lo > hi can only come from rounding.
  n.f = lo > hi ? f0 : goal < lo ? lo : goal > hi ? hi : goal;
  split(n, two);
  chase(st, tree, n.a, two, free);
  chase(st, tree, n.b, two, free);
}

/**
 * One tree, one step. The root has its container's old rect in (px..) and new rect in (x..);
 * with `two`, the second instance of the container (a relocating parent) in (qx..) and (ux..).
 */
function runTree(st: CalmState, tree: Tree, two: boolean): void {
  const o = st.opt;
  const root = tree.root!;
  sumT(root);
  shares(root, 1);
  layPrev(root, two);
  tree.A = root.w * root.h > 16 ? root.w * root.h : 16;
  tree.npos = root.pos || 1;
  chase(st, tree, root, two, tree.busy && o.freeLeaves > 0 && o.B < Infinity);
  tree.busy = false;
  tree.leaves = collect(tree.root!, []);
}

function sweep(tree: Tree): void {
  if (!tree.root) return;
  shares(tree.root, 1);
  for (const l of tree.leaves) {
    if (l.t === 0 && l.S === 0 && (l.ghost || l.dead)) {
      removeLeaf(tree, l);
      if (l.ghost) {
        if (tree.ghost.get(l.id) === l) tree.ghost.delete(l.id);
      } else if (tree.live.get(l.id) === l) tree.live.delete(l.id);
    }
  }
}

export function createCalmState(opt: Partial<CalmOptions> = {}): CalmState {
  return { opt: { ...CALM_DEFAULTS, ...opt }, step: 0, seq: 0, top: newTree(), kids: new Map(), frame: null };
}

function rectOf(l: Leaf, key: string, uid: string, top: string, ghost: boolean): CalmRect {
  return { key, uid, top, ghost, x: l.x, y: l.y, w: l.w, h: l.h, px: l.px, py: l.py, pw: l.pw, ph: l.ph };
}

/** Changes the state and returns the frame to show. Rect uids are "top/child" ("top/" for an item without children). */
export function calmStep(st: CalmState, sizes: readonly CalmItem[]): CalmFrame {
  const o = st.opt;
  st.step++;
  const items = normalize(sizes);
  let total = 0;
  for (const it of items) total += it.size;
  const topT = new Map<string, number>();
  for (const it of items) topT.set(it.id, it.size / total);
  const top = st.top;
  syncTree(st, top, topT, o.W, o.H);
  if (st.step > 1) planReloc(st, top, o.W, o.H);
  const frame: CalmFrame = { tops: [], rects: [] };
  st.frame = frame;
  if (!top.root) return frame;
  sumT(top.root);
  layT(top.root, 0, 0, o.W, o.H);
  let turn = 0;
  for (const it of items) {
    let tree = st.kids.get(it.id);
    if (!tree) {
      tree = newTree();
      st.kids.set(it.id, tree);
    }
    const ct = new Map<string, number>();
    for (const c of it.ch) ct.set(c.id, c.size / it.size);
    const live = top.live.get(it.id)!;
    syncTree(st, tree, ct, live.rw, live.rh);
    if ((st.step + turn++) % o.planEvery === 0) planReloc(st, tree, live.rw, live.rh);
  }
  const R = top.root;
  R.px = 0;
  R.py = 0;
  R.pw = o.W;
  R.ph = o.H;
  R.x = 0;
  R.y = 0;
  R.w = o.W;
  R.h = o.H;
  runTree(st, top, false);
  for (const l of top.leaves) frame.tops.push(rectOf(l, l.key, l.id, l.id, l.ghost));
  for (const [id, tree] of st.kids) {
    const a = top.live.get(id);
    const b = top.ghost.get(id);
    const i0 = a ?? b;
    const i1 = a && b ? b : null;
    if (!i0 || !tree.root) {
      st.kids.delete(id);
      continue;
    }
    const r = tree.root;
    r.px = i0.px;
    r.py = i0.py;
    r.pw = i0.pw;
    r.ph = i0.ph;
    r.x = i0.x;
    r.y = i0.y;
    r.w = i0.w;
    r.h = i0.h;
    if (i1) {
      r.qx = i1.px;
      r.qy = i1.py;
      r.qw = i1.pw;
      r.qh = i1.ph;
      r.ux = i1.x;
      r.uy = i1.y;
      r.uw = i1.w;
      r.uh = i1.h;
    }
    runTree(st, tree, i1 !== null);
    for (const l of tree.leaves) {
      frame.rects.push(rectOf(l, `${i0.key}/${l.key}`, `${id}/${l.id}`, id, i0.ghost || l.ghost));
      if (i1) {
        frame.rects.push({ key: `${i1.key}/${l.key}`, uid: `${id}/${l.id}`, top: id, ghost: true, x: l.ux, y: l.uy, w: l.uw, h: l.uh, px: l.qx, py: l.qy, pw: l.qw, ph: l.qh });
      }
    }
    sweep(tree);
  }
  sweep(top);
  return frame;
}
