import { Kind } from "../src/api/types.ts";
import { layoutTreemap } from "./layout.ts";
import type { MockNode, MockTree } from "./tree.ts";

/**
 * The live map of a running scan, for `add-live-scan-map`: a small simulation of the walk (a few
 * workers, depth first, thieves take the oldest task) over the tree of this scan. Each step it
 * gives the cells of the server at any depth (src/server/live_tracker.cpp, the same rules): with a
 * tree before (a shape or the ready tree of a rescan) its blocks, split from the root while a
 * block is at least 1/150 of it; without one the root and the top folders, and a folder of depth
 * 2 to 4 that its listing shows as a chain link or rich in folders. A cell keeps its old size
 * until the walk is in it; then the larger of old and counted (the bytes of the folders below it
 * that are listed); its new size once all of it is read. The page lays them out as fog
 * (src/model/fog.ts).
 */

/** The caps of an answer: the largest top cells and children of a folder; the rest of each folder is one rest cell. */
export const LIVE_TOP_MAX = 40;
export const LIVE_CHILD_MAX = 200;
/** As the server: a block of 1/150 of the root splits, into at most 199 cells, 1,500 cells in all. */
export const SPLIT_SHARE = 150;
export const SPLIT_CHILDREN = 199;
export const MAX_CELLS = 1500;
export const MAX_TRACKS = 8192;
export const SPLIT_DEPTH = 4;

export interface LiveCell {
  id: number;
  parent: number;
  /** 0 a file, 1 a folder, 2 the rest of a folder. */
  kind: 0 | 1 | 2;
  size: number;
  /** The file group of a file, -1 for a folder and a rest (as the server). */
  group: number;
  /** Bytes the walk has counted below it so far (all of it once read). */
  counted: number;
  /** 0: the walk has not reached it; 1: the walk is inside (its listing is read); 2: all of it is read (a file: found). */
  state: 0 | 1 | 2;
  /** Entries: of the quick pass for two levels, else of its own listing once listed. */
  count: number;
  /** The name, only for top cells. */
  name?: string;
}

export interface LiveSizesAnswer {
  revision: number;
  /** The walk has ended: these are the sizes of the tree that follows. */
  final: boolean;
  /** The cells come from a tree before (a shape, or the ready tree of a rescan). */
  before: boolean;
  /** The total of the scan when it is known before the end (a volume root): the rest of the sheet is paper. */
  total: number | null;
  cells: LiveCell[];
}

export interface LiveScanOptions {
  scanMs: number;
  /** The walk ends this long before the scan ends: the time of "Drawing the map". */
  drawMs: number;
  tickMs?: number;
  workers?: number;
}

/** The id of the rest item of a folder: ids stay for the whole scan. */
export function restId(folder: number): number {
  return -2 - folder;
}

/** First id of a block that the tree before does not have. */
export const NEW_ID = 1 << 26;

interface Block {
  id: number;
  path: string;
  kind: typeof Kind.File | typeof Kind.Dir;
  level: number;
  old: MockNode | null;
  neu: MockNode | null;
  parent: Block | null;
  kids: Block[];
  /** Milliseconds from the start of the scan; Infinity for never. */
  started: number;
  listed: number;
  done: number;
  /** A block of the tree before that the walk did not find: its parent was listed. */
  gone: number;
  ownBytes: number;
  /** A cell of the shape (a child of a split block of the tree before). */
  cell: boolean;
  /** With a shape: split in the tree before. A first run: split, from the time it is listed. */
  split: boolean;
  /** A folder of the new tree with a track (a cell of its split folder). */
  tracked: boolean;
}

function fnv(text: string): number {
  let h = 2166136261;
  for (let i = 0; i < text.length; i++) h = Math.imul(h ^ text.charCodeAt(i), 16777619);
  return h >>> 0;
}

/**
 * An older state of the same tree, as the shape of the last scan: some folders were smaller
 * (they grew since), a few larger, one large folder was there that is gone now, and one
 * folder of the new tree was not there yet.
 */
export function olderTree(tree: MockTree): { tree: MockTree; gone: string; added: string } {
  const root = tree.root;
  const total = root.allocated;
  const dirs = [...tree.byPath.values()].filter((n) => n.kind === Kind.Dir && n.parent);
  const depthOf = (n: MockNode) => {
    let d = 0;
    for (let p = n.parent; p; p = p.parent) d++;
    return d;
  };
  const added =
    dirs
      .filter((n) => depthOf(n) === 2 && n.parent!.children.length >= 3 && n.allocated >= total * 0.03 && n.allocated <= total * 0.12)
      .sort((a, b) => b.allocated - a.allocated)[0] ??
    dirs.filter((n) => depthOf(n) === 1).sort((a, b) => b.allocated - a.allocated)[1]!;
  const factorOf = (n: MockNode): number => {
    const d = depthOf(n);
    if (d < 1 || d > 3) return 1;
    const h = fnv(n.path);
    if (h % 10 < 3) return 0.55 + 0.25 * ((h >>> 8) % 100) / 100;
    if (h % 10 === 3) return 1.35;
    return 1;
  };
  const byId = new Map<number, MockNode>();
  const byPath = new Map<string, MockNode>();
  let next = 0;
  const make = (src: { name: string; path: string; kind: MockNode["kind"]; group: number; age: number }, parent: MockNode | null): MockNode => {
    const n: MockNode = { id: next++, name: src.name, path: src.path, kind: src.kind, allocated: 0, logical: 0, files: 0, dirs: 0, group: src.group, age: src.age, parent, children: [] };
    byId.set(n.id, n);
    byPath.set(n.path, n);
    return n;
  };
  const copy = (src: MockNode, parent: MockNode | null, factor: number): MockNode | null => {
    if (src === added) return null;
    const n = make(src, parent);
    if (src.kind === Kind.File) {
      n.allocated = Math.ceil(Math.round(src.allocated * factor) / 4096) * 4096;
      n.logical = Math.round(src.logical * factor);
      return n;
    }
    const f = factor * factorOf(src);
    for (const c of src.children) {
      const k = copy(c, n, f);
      if (k) n.children.push(k);
    }
    return n;
  };
  const old = copy(root, null, 1)!;
  const goneName = "VirtualBox VMs";
  const gone = make({ name: goneName, path: `${root.path === "/" ? "" : root.path}/${goneName}`, kind: Kind.Dir, group: -1, age: 3 }, old);
  old.children.push(gone);
  for (const [name, share] of [["Windows 11.vdi", 0.12], ["Ubuntu 24.04.vdi", 0.05]] as const) {
    const f = make({ name, path: `${gone.path}/${name}`, kind: Kind.File, group: 8, age: 3 }, gone);
    f.allocated = f.logical = Math.round(total * share);
    gone.children.push(f);
  }
  (function sum(n: MockNode): void {
    if (n.kind !== Kind.Dir) return;
    n.allocated = n.logical = n.files = n.dirs = 0;
    for (const c of n.children) {
      sum(c);
      n.allocated += c.allocated;
      n.logical += c.logical;
      n.files += c.kind === Kind.File ? 1 : c.files;
      n.dirs += c.kind === Kind.Dir ? 1 + c.dirs : 0;
    }
    n.children.sort((a, b) => b.allocated - a.allocated || a.name.localeCompare(b.name));
  })(old);
  return { tree: { root: old, byId, byPath, count: next }, gone: gone.path, added: added.path };
}

/**
 * The walk of the new tree: each folder is one task that lists its entries (cost by entry
 * count) and submits its folders in directory order. A worker takes its newest task; an
 * idle worker steals the oldest task of the longest queue. Times are in task units.
 */
export function simulateWalk(root: MockNode, workers: number): Map<MockNode, { started: number; listed: number }> {
  const times = new Map<MockNode, { started: number; listed: number }>();
  const queues: MockNode[][] = Array.from({ length: workers }, () => []);
  const current: ({ task: MockNode; until: number } | null)[] = Array.from({ length: workers }, () => null);
  queues[0]!.push(root);
  let now = 0;
  // Listing costs by entry count; a byte term makes folders with large contents slower, so that
  // the large folders of the mock tree (whose sizes are random) end late, as on a real disk.
  const own = (n: MockNode) => n.children.reduce((s, c) => s + (c.kind === Kind.File ? c.allocated : 0), 0);
  const mean = root.allocated / Math.max(1, root.dirs + 1);
  const cost = (n: MockNode) => 0.3 + 0.03 * n.children.length + Math.min(3, own(n) / mean);
  for (;;) {
    for (let w = 0; w < workers; w++) {
      if (current[w]) continue;
      let task = queues[w]!.pop();
      if (!task) {
        let victim = -1;
        for (let v = 0; v < workers; v++) if (queues[v]!.length > 0 && (victim < 0 || queues[v]!.length > queues[victim]!.length)) victim = v;
        if (victim >= 0) task = queues[victim]!.shift();
      }
      if (!task) continue;
      current[w] = { task, until: now + cost(task) };
      times.set(task, { started: now, listed: Infinity });
    }
    let next = -1;
    for (let w = 0; w < workers; w++) if (current[w] && (next < 0 || current[w]!.until < current[next]!.until)) next = w;
    if (next < 0) break;
    const { task, until } = current[next]!;
    now = until;
    current[next] = null;
    times.get(task)!.listed = now;
    const subdirs = task.children.filter((c) => c.kind === Kind.Dir).sort((a, b) => fnv(a.name) - fnv(b.name));
    queues[next]!.push(...subdirs);
  }
  return times;
}

export class LiveScan {
  private readonly blocks: Block[] = [];
  private readonly byPath = new Map<string, Block>();
  private readonly byId = new Map<number, Block>();
  readonly root: Block;
  readonly walkMs: number;
  readonly tickMs: number;
  readonly firstRun: boolean;
  /** Bytes counted below each folder at the last computed tick, by block index. */
  private counted: Float64Array;
  private countedTick = -1;
  private readonly index = new Map<Block, number>();
  private readonly listedOrder: Block[];
  private listedNext = 0;
  /** Revision of each tick: it grows when a cell changed. */
  private readonly revisions: number[] = [];
  private readonly sizeKeys: string[] = [];
  /** Tracks given out, the root included; cells chosen from the shape. */
  tracks = 1;
  cells = 0;

  constructor(
    readonly oldTree: MockTree | null,
    readonly newTree: MockTree,
    readonly options: LiveScanOptions,
  ) {
    this.walkMs = Math.max(1, options.scanMs - options.drawMs);
    this.tickMs = options.tickMs ?? 500;
    this.firstRun = oldTree === null;
    let nextNew = NEW_ID;
    const add = (node: MockNode, parent: Block | null, level: number, side: "old" | "neu"): Block => {
      let b = this.byPath.get(node.path);
      if (!b) {
        // Blocks of the tree before keep its node ids, so the page can match them to the map before.
        const id = side === "old" ? node.id : node === newTree.root ? 0 : nextNew++;
        b = { id, path: node.path, kind: node.kind, level, old: null, neu: null, parent, kids: [], started: Infinity, listed: Infinity, done: Infinity, gone: Infinity, ownBytes: 0, cell: false, split: false, tracked: false };
        this.index.set(b, this.blocks.length);
        this.blocks.push(b);
        this.byPath.set(b.path, b);
        this.byId.set(b.id, b);
        parent?.kids.push(b);
      }
      b[side] = node;
      for (const c of node.children) add(c, b, level + 1, side);
      return b;
    };
    if (oldTree) add(oldTree.root, null, 0, "old");
    this.root = add(newTree.root, null, 0, "neu");

    const sim = simulateWalk(newTree.root, options.workers ?? 4);
    let span = 0;
    for (const t of sim.values()) span = Math.max(span, t.listed);
    const scale = span > 0 ? (this.walkMs * 0.97) / span : 0;
    for (const b of this.blocks) {
      if (b.neu?.kind === Kind.Dir) {
        const t = sim.get(b.neu)!;
        b.started = t.started * scale;
        b.listed = t.listed * scale;
        b.ownBytes = b.neu.children.reduce((s, c) => s + (c.kind === Kind.File ? c.allocated : 0), 0);
      }
    }
    (function done(b: Block): number {
      if (b.kind !== Kind.Dir || !b.neu) return -Infinity;
      let d = b.listed;
      for (const k of b.kids) d = Math.max(d, done(k));
      b.done = d;
      return d;
    })(this.root);
    for (const b of this.blocks) {
      if (b.kind === Kind.File && b.neu && b.parent) b.started = b.listed = b.done = b.parent.listed;
    }
    const markGone = (b: Block, at: number) => {
      if (!b.neu) b.gone = at;
      for (const k of b.kids) if (k.old) markGone(k, b.neu ? b.listed : at);
    };
    markGone(this.root, Infinity);
    this.listedOrder = this.blocks.filter((b) => b.kind === Kind.Dir && b.neu).sort((a, b) => a.listed - b.listed);
    this.counted = new Float64Array(this.blocks.length);
    if (oldTree) this.chooseCells();
    else this.splitByListings();
  }

  /** With a tree before: from the root, largest first, a folder block splits into its largest children while it is at least 1/150 of the root. */
  private chooseCells(): void {
    const least = this.root.old!.allocated / SPLIT_SHARE;
    const queue: Block[] = [this.root];
    while (queue.length > 0) {
      queue.sort((a, b) => b.old!.allocated - a.old!.allocated);
      const b = queue.shift()!;
      if (b !== this.root && b.old!.allocated < least) break;
      const kids = b.kids.filter((k) => k.old).sort((x, y) => y.old!.allocated - x.old!.allocated || x.id - y.id);
      if (kids.length === 0) continue;
      const take = Math.min(kids.length, SPLIT_CHILDREN);
      if (this.cells + take > MAX_CELLS) continue;
      b.split = true;
      this.cells += take;
      for (const k of kids.slice(0, take)) {
        k.cell = true;
        if (k.old!.kind === Kind.Dir) queue.push(k);
      }
    }
    // The walk tracks the folders of the new tree that are folder cells of a split folder.
    for (const b of this.blocks) if (b.cell && b.neu?.kind === Kind.Dir && b.old?.kind === Kind.Dir && b.parent?.neu) b.tracked = true;
    this.tracks = 1 + this.blocks.filter((b) => b.tracked).length;
  }

  /** A first run: the root and the top folders split; a folder of depth 2 to 4 splits when it is listed, by its listing, while tracks are left. */
  private splitByListings(): void {
    this.root.split = true;
    for (const b of this.listedOrder) {
      const dirs = b.kids.filter((k) => k.neu?.kind === Kind.Dir);
      if (b !== this.root && b.tracked && !b.split && b.level >= 2 && b.level <= SPLIT_DEPTH) {
        const entries = b.neu!.children.length;
        const chain = dirs.length >= 1 && entries <= 4;
        const rich = dirs.length >= 4 && dirs.length * 4 >= entries;
        if ((chain || rich) && dirs.length <= SPLIT_CHILDREN && dirs.length * 4 <= MAX_TRACKS - this.tracks) b.split = true;
      }
      if (b.level === 1 && b.tracked) b.split = true;
      if (!b.split) continue;
      for (const k of dirs) {
        if (this.tracks >= MAX_TRACKS) break;
        k.tracked = true;
        this.tracks++;
      }
    }
  }

  /** The path of a block id, for tests. */
  pathOf(id: number): string | undefined {
    return this.byId.get(id)?.path;
  }

  /** The id of a path, for tests. */
  idOf(path: string): number | undefined {
    return this.byPath.get(path)?.id;
  }

  get lastTick(): number {
    return Math.ceil(this.walkMs / this.tickMs);
  }

  tickAt(elapsedMs: number): number {
    if (elapsedMs >= this.walkMs) return this.lastTick;
    return Math.max(0, Math.min(this.lastTick, Math.floor(elapsedMs / this.tickMs)));
  }

  /** The time of a tick; the last tick is the end of the walk. */
  private timeOf(tick: number): number {
    return tick >= this.lastTick ? this.walkMs : tick * this.tickMs;
  }

  private countTo(tick: number): void {
    if (tick < this.countedTick) {
      this.counted.fill(0);
      this.listedNext = 0;
    }
    const t = this.timeOf(tick);
    while (this.listedNext < this.listedOrder.length && this.listedOrder[this.listedNext]!.listed <= t) {
      const b = this.listedOrder[this.listedNext++]!;
      for (let p: Block | null = b; p; p = p.parent) this.counted[this.index.get(p)!]! += b.ownBytes;
    }
    this.countedTick = tick;
  }

  /** Read all: the new size; the walk is inside: the larger of old and counted; not reached: the old size. */
  private size(b: Block, t: number): number {
    const old = b.old?.allocated ?? 0;
    if (!b.neu) return t >= b.gone ? 0 : old;
    if (t >= this.walkMs) return b.neu.allocated;
    if (b.kind === Kind.File) return t >= b.listed ? b.neu.allocated : old;
    if (t >= b.done) return b.neu.allocated;
    if (t >= b.started) return Math.max(old, this.counted[this.index.get(b)!]!);
    return old;
  }

  private state(b: Block, t: number): 0 | 1 | 2 {
    if (!b.neu) return 0;
    if (t >= this.walkMs) return 2;
    if (b.kind === Kind.File) return t >= b.listed ? 2 : 0;
    if (t >= b.done) return 2;
    return t >= b.started ? 1 : 0;
  }

  private countedAt(b: Block, t: number): number {
    const state = this.state(b, t);
    if (state === 2) return b.neu!.allocated;
    return state === 1 ? this.counted[this.index.get(b)!]! : 0;
  }

  /** The quick pass for two levels, else the entries of its own listing once listed. */
  private count(b: Block, t: number): number {
    const n = b.neu;
    if (!n || n.kind !== Kind.Dir) return 0;
    if (b.level === 1) return n.children.reduce((s, c) => s + 1 + (c.kind === Kind.Dir ? c.children.length : 0), 0);
    if (b.level === 2 || t >= b.listed) return n.children.length;
    return 0;
  }

  /** The children cells of a split folder at t, before the caps. */
  private kids(f: Block, t: number): { block: Block | null; cell: LiveCell }[] {
    const out: { block: Block | null; cell: LiveCell }[] = [];
    const listed = f.neu !== null && t >= f.listed;
    let shown = 0;
    for (const k of f.kids) {
      const node = k.neu ?? k.old!;
      let known: boolean;
      // A first run has the root listing of the quick pass at once.
      if (this.firstRun) known = f === this.root ? k.neu !== null : listed && k.kind === Kind.Dir && k.tracked;
      else if (!k.cell) known = false;
      else if (listed) known = k.neu !== null && k.neu.kind === k.old!.kind && (k.kind !== Kind.Dir || k.tracked);
      else known = t < k.gone;
      if (!known) continue;
      const cell: LiveCell = {
        id: k.id,
        parent: f.id,
        kind: k.kind === Kind.Dir ? 1 : 0,
        size: this.size(k, t),
        counted: this.countedAt(k, t),
        group: k.kind === Kind.Dir ? -1 : node.group,
        state: this.state(k, t),
        count: this.count(k, t),
      };
      if (!listed) {
        cell.state = 0;
        cell.counted = 0;
        cell.size = k.old?.allocated ?? 0;
      }
      if (k.level === 1) cell.name = node.name;
      out.push({ block: k, cell });
      if (cell.kind === 1) shown += cell.counted;
      else shown += cell.size;
    }
    // Its own files and the folders without a cell.
    const oldRest = f.split && f.old ? Math.max(0, f.old.allocated - f.kids.filter((k) => k.cell && k.old).reduce((s, k) => s + k.old!.allocated, 0)) : 0;
    const rest: LiveCell = { id: restId(f.id), parent: f.id, kind: 2, size: oldRest, counted: 0, group: -1, state: 0, count: 0 };
    if (listed) {
      const state = this.state(f, t);
      if (state === 2) {
        const cells = out.reduce((s, k) => s + this.size(k.block!, t), 0);
        rest.size = rest.counted = Math.max(0, f.neu!.allocated - cells);
      } else {
        rest.counted = Math.max(0, this.countedAt(f, t) - shown);
        rest.size = Math.max(oldRest, rest.counted);
      }
      rest.state = state === 2 ? 2 : 1;
      rest.count = f.neu!.children.length - out.filter((k) => k.cell.kind === 1).length;
    }
    if (rest.size > 0 || (this.firstRun && listed)) out.push({ block: null, cell: rest });
    return out;
  }

  /** The largest cells up to max, by size; the rest folded into the rest cell of the folder. */
  private capped(f: Block, list: { block: Block | null; cell: LiveCell }[], max: number): { block: Block | null; cell: LiveCell }[] {
    const restAt = list.findIndex((k) => k.cell.id === restId(f.id));
    let rest = restAt >= 0 ? list.splice(restAt, 1)[0]! : null;
    list.sort((a, b) => b.cell.size - a.cell.size || a.cell.id - b.cell.id);
    const room = rest ? max - 1 : max;
    if (list.length > room) {
      rest ??= { block: null, cell: { id: restId(f.id), parent: f.id, kind: 2, size: 0, counted: 0, group: -1, state: 2, count: 0 } };
      for (const k of list.slice(max - 1)) {
        rest.cell.size += k.cell.size;
        rest.cell.counted += k.cell.counted;
        rest.cell.count += k.cell.count;
        if (k.cell.state !== 2) rest.cell.state = 1;
      }
      list.length = max - 1;
    }
    if (rest) list.push(rest);
    return list;
  }

  /** The inner map of a folder that the walk has read all of, laid out in a w x h box; null when it is not done. */
  folderMap(id: number, tick: number, w: number, h: number): ReturnType<typeof layoutTreemap> | null {
    const b = this.byId.get(id);
    if (!b?.neu || b.kind !== Kind.Dir || this.state(b, this.timeOf(tick)) !== 2) return null;
    return layoutTreemap(b.neu, w, h, { minPx: 3, maxRects: 4000, metric: "allocated" });
  }

  /** The cells at a tick, a parent before its children. */
  private cellsAt(tick: number): LiveCell[] {
    this.countTo(tick);
    const t = this.timeOf(tick);
    const out: LiveCell[] = [];
    const walk = (f: Block) => {
      const list = this.capped(f, this.kids(f, t), f === this.root ? LIVE_TOP_MAX : LIVE_CHILD_MAX);
      for (const k of list) {
        out.push(k.cell);
        const b = k.block;
        if (b && b.kind === Kind.Dir && b.split && (this.firstRun ? t >= b.listed : true)) walk(b);
      }
    };
    walk(this.root);
    return out;
  }

  /** The cells of the live map at a tick. */
  sizes(tick: number): LiveSizesAnswer {
    const final = tick >= this.lastTick;
    return { revision: this.revision(tick), final, before: !this.firstRun, total: null, cells: this.cellsAt(tick) };
  }

  revision(tick: number): number {
    for (let k = this.revisions.length; k <= tick; k++) {
      const key = this.cellsAt(k)
        .map((c) => `${c.id}:${c.size}/${c.counted}/${c.state}`)
        .join(";");
      this.sizeKeys.push(key);
      // The end of the walk always has a new revision: its sizes are final.
      this.revisions.push(k === 0 ? 1 : this.revisions[k - 1]! + (key === this.sizeKeys[k - 1] && k < this.lastTick ? 0 : 1));
    }
    return this.revisions[tick]!;
  }
}
