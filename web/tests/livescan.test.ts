import { describe, expect, it } from "vitest";
import { Kind } from "../src/api/types.ts";
import { LIVE_CHILD_MAX, LIVE_TOP_MAX, LiveScan, MAX_CELLS, MAX_TRACKS, olderTree, restId, type LiveCell, type LiveSizesAnswer } from "../mock/livescan.ts";
import { generateTree } from "../mock/tree.ts";

function scans() {
  const tree = generateTree({ rootPath: "/", slash: true, nodes: 12000, seed: 7, chainShare: 0.12 });
  const older = olderTree(tree);
  const shape = new LiveScan(older.tree, tree, { scanMs: 40_000, drawMs: 1500 });
  const first = new LiveScan(null, tree, { scanMs: 40_000, drawMs: 1500 });
  return { tree, older, shape, first };
}

function answers(scan: LiveScan): LiveSizesAnswer[] {
  const out: LiveSizesAnswer[] = [];
  for (let k = 0; k <= scan.lastTick; k++) out.push(scan.sizes(k));
  return out;
}

const tops = (a: LiveSizesAnswer) => a.cells.filter((c) => c.parent === 0);
const sum = (a: LiveSizesAnswer) => tops(a).reduce((s, c) => s + c.size, 0);
const kidsOf = (a: LiveSizesAnswer, id: number) => a.cells.filter((c) => c.parent === id);
function depthOf(a: LiveSizesAnswer, cell: LiveCell): number {
  const byId = new Map(a.cells.map((c) => [c.id, c]));
  let depth = 1;
  for (let p = cell.parent; p !== 0; p = byId.get(p)!.parent) depth++;
  return depth;
}
const { tree, older, shape, first } = scans();
const shapeAnswers = answers(shape);
const firstAnswers = answers(first);

describe("the tree of / (mock)", () => {
  it("holds about 95 % of its files in one chain Users/demo", () => {
    const home = tree.byPath.get("/Users/demo")!;
    expect(home.files / tree.root.files).toBeGreaterThan(0.9);
    expect(tree.root.children.length).toBeGreaterThan(5);
  });

  it("its older state has a large folder that is gone and misses a folder of the new tree", () => {
    expect(tree.byPath.has(older.gone)).toBe(false);
    expect(older.tree.byPath.get(older.gone)!.allocated).toBeGreaterThan(tree.root.allocated * 0.1);
    expect(older.tree.byPath.has(older.added)).toBe(false);
    expect(tree.byPath.get(older.added)!.allocated).toBeGreaterThan(0);
    const grew = [...tree.byPath.values()].filter((n) => n.kind === Kind.Dir && (older.tree.byPath.get(n.path)?.allocated ?? Infinity) < n.allocated * 0.9);
    expect(grew.length).toBeGreaterThan(5);
  });
});

describe("cells of the live map (mock)", () => {
  it("with a shape: the first answer has the sizes of the tree before, and cells down the chain", () => {
    const a = shapeAnswers[0]!;
    expect(sum(a)).toBe(older.tree.root.allocated);
    for (const c of a.cells) {
      const kids = kidsOf(a, c.id);
      if (kids.length > 0) expect(kids.reduce((s, k) => s + k.size, 0)).toBeLessThanOrEqual(c.size);
    }
    const home = shape.idOf("/Users/demo")!;
    expect(a.cells.some((c) => c.id === home)).toBe(true);
    expect(Math.max(...a.cells.map((c) => depthOf(a, c)))).toBeGreaterThanOrEqual(4);
    expect(shape.cells).toBeLessThanOrEqual(MAX_CELLS);
    // A small system folder is a leaf.
    expect(kidsOf(a, shape.idOf("/sbin")!)).toHaveLength(0);
  });

  it("without a shape: the root listing with counts first; the chain splits by listings down to depth 5", () => {
    const a0 = firstAnswers[0]!;
    expect(a0.cells.every((c) => c.parent === 0 && c.size === 0 && c.state === 0 && c.name)).toBe(true);
    expect(a0.cells.some((c) => c.count > 0)).toBe(true);
    const last = firstAnswers.at(-1)!;
    const depths = last.cells.filter((c) => c.kind === 1).map((c) => depthOf(last, c));
    expect(Math.max(...depths)).toBe(5);
    expect(first.tracks).toBeLessThanOrEqual(MAX_TRACKS);
    const library = first.idOf("/Users/demo/Library")!;
    expect(kidsOf(last, library).length).toBeGreaterThan(3);
  });

  it("states only go up, and the counted bytes of a read cell are its size", () => {
    for (const answers of [firstAnswers, shapeAnswers]) {
      const seen = new Map<number, number>();
      for (const a of answers) {
        for (const c of a.cells) {
          expect(c.state).toBeGreaterThanOrEqual(seen.get(c.id) ?? 0);
          seen.set(c.id, c.state);
          if (c.state === 2 && c.kind !== 2) expect(c.counted).toBe(c.size);
        }
      }
    }
  });

  it("a folder cell counts bytes by parts before all of it is read", () => {
    for (const answers of [firstAnswers, shapeAnswers]) {
      const quarter = answers[Math.round(answers.length / 4)]!;
      const parts = quarter.cells.filter((c) => c.kind === 1 && c.state === 1 && c.counted > 0);
      expect(parts.length).toBeGreaterThan(0);
      const home = quarter.cells.find((c) => c.id === (answers === firstAnswers ? first : shape).idOf("/Users/demo"))!;
      expect(home.state).toBe(1);
      expect(home.counted).toBeGreaterThan(0);
    }
  });

  it("gives the inner map of a read folder, and none for a folder in work", () => {
    const mid = Math.round(first.lastTick / 2);
    const a = first.sizes(mid);
    const done = a.cells.find((c) => c.kind === 1 && c.state === 2 && c.size > 0);
    const work = a.cells.find((c) => c.kind === 1 && c.state === 1);
    expect(done).toBeDefined();
    const map = first.folderMap(done!.id, mid, 200, 100)!;
    expect(map.rects.length).toBeGreaterThan(1);
    if (work) expect(first.folderMap(work.id, mid, 200, 100)).toBeNull();
  });

  it("the last answer is final and has the sizes of the new tree", () => {
    for (const answers of [shapeAnswers, firstAnswers]) {
      const last = answers.at(-1)!;
      expect(last.final).toBe(true);
      expect(answers.slice(0, -1).some((a) => a.final)).toBe(false);
      expect(sum(last)).toBe(tree.root.allocated);
      for (const c of tops(last)) {
        if (c.kind === 2 || !c.name) continue;
        expect(tree.root.children.find((n) => n.name === c.name)!.allocated).toBe(c.size);
      }
    }
  });

  it("keeps at most 40 top cells and 200 children of a folder; the rest is one cell with the rest id", () => {
    for (const a of [...shapeAnswers, ...firstAnswers]) {
      expect(tops(a).length).toBeLessThanOrEqual(LIVE_TOP_MAX);
      const counts = new Map<number, number>();
      for (const c of a.cells) counts.set(c.parent, (counts.get(c.parent) ?? 0) + 1);
      for (const [parent, n] of counts) if (parent !== 0) expect(n).toBeLessThanOrEqual(LIVE_CHILD_MAX);
      for (const c of a.cells) if (c.kind === 2) expect(c.id).toBe(restId(c.parent));
    }
    const wide = generateTree({ rootPath: "/w", nodes: 3000, seed: 3, chainShare: 0 });
    const flat = new LiveScan(null, wide, { scanMs: 10_000, drawMs: 1000 });
    const last = flat.sizes(flat.lastTick);
    expect(sum(last)).toBe(wide.root.allocated);
  });

  it("a home folder has no known total; the revision grows when cells change", () => {
    expect(first.sizes(5).total).toBeNull();
    const revs = firstAnswers.map((a) => a.revision);
    for (let k = 1; k < revs.length; k++) expect(revs[k]!).toBeGreaterThanOrEqual(revs[k - 1]!);
    expect(revs.at(-1)!).toBeGreaterThan(revs[0]! + 10);
  });

  it("the gone folder of the shape leaves when the root is listed", () => {
    const goneId = tops(shapeAnswers[0]!).find((c) => c.size === older.tree.byPath.get(older.gone)!.allocated)?.id;
    expect(goneId).toBeDefined();
    expect(shapeAnswers.at(-1)!.cells.some((c) => c.id === goneId)).toBe(false);
  });
});
