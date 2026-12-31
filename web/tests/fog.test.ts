import { describe, expect, it, vi } from "vitest";
import { Kind, type LiveCell, type LiveFolderMap, type LiveSizes } from "../src/api/types.ts";
import { layoutTreemap } from "../mock/layout.ts";
import { FogModel, guessWeight, INK_FLOOR, INK_MAX, type FogOptions } from "../src/model/fog.ts";
import { FogBackground } from "../src/render/fogbg.ts";
import { previewOf } from "../src/model/preview.ts";
import { regions } from "../src/model/regions.ts";
import { createPalette } from "../src/colors/palette.ts";
import { LiveScan, olderTree } from "../mock/livescan.ts";
import { generateTree } from "../mock/tree.ts";

const OPT: FogOptions = { W: 1280, H: 800 };
const slash = generateTree({ rootPath: "/", slash: true, nodes: 30000, seed: 7, chainShare: 0.12 });
const wide = generateTree({ rootPath: "/Users/demo", nodes: 20000, seed: 7, wide: true, chainShare: 0 });

/** Answers every 500 ms and a beat every 1000 ms, as on the page; sampled after each beat has moved. */
function run(scan: LiveScan) {
  const model = new FogModel(scan.sizes(0) as LiveSizes, OPT, 0);
  const beats: number[] = [];
  const rects: Map<number, string>[] = [];
  const developed: number[] = [];
  const moving: boolean[] = [];
  for (let k = 0; k <= scan.lastTick; k += 2) {
    const now = k * 500;
    // The page's progress: files found against the estimate, about the share of time.
    model.beat(scan.sizes(k) as LiveSizes, k / scan.lastTick, now);
    beats.push(now);
    moving.push((model.moving(now + 1) && model.moveTimes.at(-1) === now) || model.replacing(now + 1));
    expect(model.moving(now + 601)).toBe(false);
    rects.push(new Map(model.pieces(now + 601).map((p) => [p.id, JSON.stringify(p.rect)])));
    developed.push(model.developed(now + 601));
  }
  return { model, beats, rects, developed, moving };
}

/** The share of the sheet with ink at a quarter of the scan time (40 s scans: the beat at 10 s). */
function atQuarter(developed: number[]): number {
  return developed[10]!;
}

const scanOf = (before: ReturnType<typeof olderTree>["tree"] | null, tree = slash) => new LiveScan(before, tree, { scanMs: 40_000, drawMs: 1500 });

describe("fog of the live map", () => {
  it("counts drift between stationary paints, excluding the last step of an adjustment", () => {
    let frame = () => {};
    vi.stubGlobal("requestAnimationFrame", (paint: () => void) => { frame = paint; return 1; });
    try {
      const context = { drawImage() {} };
      const doc = { createElement: () => ({ append() {}, getContext: () => context }) };
      const fog = new FogBackground(doc as unknown as Document);
      let x = 0;
      let moving = false;
      const model = {
        beatsMoved: 0, moving: () => moving, replacing: () => false, pieces: () => [],
        leaves: () => [{ id: 1, occ: 1, ink: 1, group: -1, rect: { x, y: 0, w: 40, h: 40 } }],
      };
      fog.setPalette(createPalette("light"));
      fog.attach(model as unknown as FogModel);
      frame();
      moving = true;
      model.beatsMoved++;
      x = 35;
      frame();
      moving = false;
      x = 40;
      frame();
      expect(fog.stillMove).toBe(0);
      x = 42;
      frame();
      expect(fog.stillMove).toBe(2);
    } finally {
      vi.unstubAllGlobals();
    }
  });

  it("guesses a first run by the entry counts of the quick pass", () => {
    expect(guessWeight(10)).toBe(10);
    expect(guessWeight(0)).toBe(1);
  });

  it("reconciles an unmeasured split, late arrivals and missing children without waiting for the whole root", () => {
    const dir = (id: number, parent: number, size: number, count: number, state: 1 | 2): LiveCell =>
      ({ id, parent, kind: Kind.Dir, group: -1, size, counted: size, count, state });
    const answer = (cells: LiveCell[]): LiveSizes => ({ revision: 1, total: null, before: false, final: false, cells });
    const start = dir(1, 0, 0, 40, 1);
    const first = answer([start, dir(2, 1, 0, 30, 1), dir(3, 1, 0, 10, 1)]);
    const model = new FogModel(first, OPT, 0);
    const areas = (time: number) => new Map(model.leaves(time).map(({ id, rect }) => [id, rect.w * rect.h / OPT.W / OPT.H]));
    expect(areas(0).get(2)).toBeCloseTo(0.75);
    const changed = answer([dir(1, 0, 50, 40, 1), dir(2, 1, 10, 30, 2), dir(4, 1, 40, 10, 1)]);
    model.beat(changed, 0.5, 1000);
    expect(model.replacing(1100)).toBe(true);
    expect(areas(1601).has(3)).toBe(false);
    expect(areas(1601).get(4)).toBeGreaterThan(0);
    const read = answer([dir(1, 0, 100, 40, 2), dir(2, 1, 10, 30, 2), dir(4, 1, 90, 10, 2)]);
    model.beat(read, 0.8, 2000);
    expect(areas(2601).get(2)).toBeCloseTo(0.1);
    expect(areas(2601).get(4)).toBeCloseTo(0.9);
    model.beat(read, 0.9, 3000);
    expect(model.replacing(3100)).toBe(false);
    expect(areas(3100)).toEqual(areas(2601));
  });

  it("aligns measured large folders on a dominant chain with the ready treemap before names appear", () => {
    const { W, H } = OPT;
    const ready = layoutTreemap(slash.root, W, H, { minPx: 3, maxRects: 50000, metric: "allocated", collapse: true });
    for (const before of [null, olderTree(slash).tree]) {
      const scan = scanOf(before);
      const model = new FogModel(scan.sizes(0), OPT, 0);
      for (let k = 2; k < scan.lastTick; k += 2) model.beat(scan.sizes(k), k / scan.lastTick, k * 500);
      const now = scan.lastTick * 500;
      model.beat({ ...scan.sizes(scan.lastTick), total: slash.root.allocated * 2 }, 0.9, now);
      const cells = new Map(model.cells(now + 601).map((cell) => [scan.pathOf(cell.id), cell.rect]));
      let overlap = 0, area = 0, count = 0;
      for (const [id, , depth, kind, , x, y, w, h] of ready.rects) {
        if (kind !== Kind.Dir || depth < 3 || depth > 4 || w * h < W * H * 0.025) continue;
        const box = cells.get(slash.byId.get(id)!.path);
        if (!box) continue;
        const dx = Math.min(x + w, box.x + box.w) - Math.max(x, box.x);
        const dy = Math.min(y + h, box.y + box.h) - Math.max(y, box.y);
        const intersection = Math.max(0, dx) * Math.max(0, dy);
        overlap += intersection;
        area += w * h + box.w * box.h - intersection;
        count++;
      }
      expect(count).toBeGreaterThan(5);
      expect(overlap / area).toBeGreaterThan(0.9);
      expect(model.developed(now + 601)).toBeCloseTo(1, 4);
    }
  });

  it("a first run on a tree of /: a quarter into the scan at least 20 % of the sheet has ink", () => {
    const { model, developed, rects } = run(scanOf(null));
    expect(model.mode).toBe("guess");
    const area = [...rects[0]!.values()].map((r) => JSON.parse(r)).reduce((s, r) => s + r.w * r.h, 0);
    expect(Math.abs(area - OPT.W * OPT.H)).toBeLessThan(1);
    expect(atQuarter(developed)).toBeGreaterThanOrEqual(0.2);
    // The chain is split: many leaves, several levels of carving.
    expect(model.counts().leaves).toBeGreaterThan(100);
    expect(model.counts().split).toBeGreaterThan(10);
  });

  it("with a shape on a tree of /: a quarter into the scan the ink follows the bytes found", () => {
    const scan = scanOf(olderTree(slash).tree);
    const { model, developed } = run(scan);
    expect(model.mode).toBe("shape");
    // Measured: 0.24 at 10 s of 40 s, when the walk has found 25 % of the bytes (the mock walk finds
    // bytes at the pace of time); the cells read by then are nearly all of it.
    const home = scan.sizes(20).cells.find((c) => c.id === scan.idOf("/Users/demo"))!;
    const found = home.counted / slash.byPath.get("/Users/demo")!.allocated;
    expect(atQuarter(developed)).toBeGreaterThanOrEqual(0.2);
    expect(Math.abs(atQuarter(developed) - found)).toBeLessThan(0.1);
  });

  it("while files are counted, no 4 beats in a row are without a visible change", () => {
    for (const before of [null, olderTree(slash).tree]) {
      const scan = scanOf(before);
      const { model } = run(scan);
      // The beats while the walk runs (the last answers are the end of the walk).
      const walking = model.beatChanges.slice(1, Math.floor(scan.lastTick / 2));
      let still = 0;
      let longest = 0;
      for (const changed of walking) {
        still = changed ? 0 : still + 1;
        longest = Math.max(longest, still);
      }
      expect(longest).toBeLessThanOrEqual(3);
    }
  });

  it("territories stand still on beats with no move, and move only on a beat, at most 40 px a corner", () => {
    for (const tree of [slash, wide]) {
      for (const before of [null, olderTree(tree).tree]) {
        const { model, beats, rects, moving } = run(scanOf(before, tree));
        for (let k = 1; k < rects.length; k++) if (!moving[k]) for (const [id, r] of rects[k]!) if (rects[k - 1]!.has(id)) expect(r).toBe(rects[k - 1]!.get(id));
        expect(model.moveTimes.every((t) => beats.includes(t))).toBe(true);
        expect(model.maxBeatMove).toBeLessThanOrEqual(40 + 1e-6);
      }
    }
  });

  it("the share with ink only grows while territories stand still, and ends near the whole sheet", () => {
    for (const tree of [slash, wide]) {
      for (const before of [null, olderTree(tree).tree]) {
        const { developed, moving } = run(scanOf(before, tree));
        for (let k = 1; k < developed.length; k++) if (!moving[k]) expect(developed[k]!).toBeGreaterThanOrEqual(developed[k - 1]! - 1e-9);
        expect(developed.at(-1)!).toBeGreaterThan(0.9);
      }
    }
  });

  it("a cell in work has ink between 0 and 0.9; a read cell has full ink", () => {
    const scan = scanOf(olderTree(slash).tree);
    const { model } = run(scan);
    void model;
    const mid = new FogModel(scan.sizes(0) as LiveSizes, OPT, 0);
    for (let k = 0; k <= 20; k += 2) mid.beat(scan.sizes(k) as LiveSizes, k / scan.lastTick, k * 500);
    const leaves = mid.leaves(20 * 500 + 601);
    const inWork = leaves.filter((l) => !l.read && l.ink > 0);
    expect(inWork.length).toBeGreaterThan(0);
    for (const l of inWork) expect(l.ink).toBeLessThanOrEqual(INK_MAX + 1e-9);
    for (const l of leaves.filter((x) => x.read)) expect(l.ink).toBeCloseTo(1, 6);
  });

  it("with a shape: the whole hierarchy is present from the start, and a listed cell has the lowest ink", () => {
    const scan = scanOf(olderTree(slash).tree);
    const model = new FogModel(scan.sizes(0) as LiveSizes, OPT, 0);
    const { leaves, split } = model.counts();
    expect(model.cells(0).length).toBe(leaves + split);
    for (let k = 0; k <= 4; k += 2) model.beat(scan.sizes(k) as LiveSizes, k / scan.lastTick, k * 500);
    const cells = new Map((scan.sizes(4) as LiveSizes).cells.map((c) => [c.id, c]));
    const listed = model.leaves(4 * 500 + 601).filter((l) => cells.get(l.id)!.state === 1 && cells.get(l.id)!.counted === 0);
    expect(listed.length).toBeGreaterThan(0);
    for (const l of listed) expect(l.ink).toBeCloseTo(INK_FLOOR, 6);
  });

  it("keeps the hierarchy of each inner map in a private id space and assigns Place inks to adjacent siblings", () => {
    const detail: LiveFolderMap = {
      id: 1,
      w: 100,
      h: 50,
      rects: [
        [1, -1, 0, 1, -1, 0, 0, 100, 50],
        [2, 1, 1, 0, 3, 0, 0, 50, 50],
        [3, 1, 1, 1, -1, 50, 0, 50, 50],
        [4, 3, 2, 0, 5, 50, 0, 50, 25],
        [-1, 3, 2, 2, -1, 50, 25, 50, 25],
      ],
    };
    const cells = [1, 2].map((id) => ({
      id, occ: 0, parent: 0, leaf: true, read: true, rect: { x: (id - 1) * 200, y: 0, w: 200, h: 100 },
      kind: 1 as const, group: -1, ink: 1,
    }));
    const { layout, ink } = previewOf(cells, new Map([[1, detail], [2, { ...detail, id: 2 }]]), 400, 100);
    expect([...layout.parent]).toEqual([-1, 0, 0, 1, 1, 4, 4, 2, 2, 8, 8]);
    expect(layout.x[9]).toBe(300);
    expect(layout.w[9]).toBe(100);
    expect(layout.h[9]).toBe(50);
    expect(ink[9]).toBe(1);
    expect(layout.labels.size).toBe(0);
    const { owner, tone } = regions(layout);
    expect(owner[9]).toBe(8);
    expect(tone[9]).toBe(tone[8]);
    expect(tone[9]).not.toBe(tone[7]);
  });
});
