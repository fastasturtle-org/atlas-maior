import { describe, expect, it } from "vitest";
import { layoutTreemap } from "../mock/layout.ts";
import { generateTree } from "../mock/tree.ts";
import { clearSlot, focusSlot, nameAt, nameTargets } from "../src/hit/focus.ts";
import { hitTest } from "../src/hit/hit.ts";
import type { MapLabel } from "../src/render/labels.ts";
import { buildLayout, nearestDirSlot, topLevelSlot } from "../src/model/layout.ts";
import { sampleLayout } from "./helpers.ts";

describe("buildLayout", () => {
  it("links parents and children by slot", () => {
    const layout = sampleLayout();
    expect(layout.count).toBe(6);
    expect([...layout.parent]).toEqual([-1, 0, 0, 1, 1, 1]);
    expect(layout.firstChild[0]).toBe(1);
    expect(layout.nextSibling[1]).toBe(2);
    expect(layout.firstChild[1]).toBe(3);
    expect(layout.nextSibling[4]).toBe(5);
    expect(layout.nextSibling[5]).toBe(-1);
  });

  it("indexes node ids but not other blocks", () => {
    const layout = sampleLayout();
    expect(layout.slotOf.get(4)).toBe(4);
    expect(layout.slotOf.has(-1)).toBe(false);
    expect(layout.labels.get(1)).toBe("dir");
  });

  it("rejects a child that comes before its parent", () => {
    expect(() =>
      buildLayout({
        scanId: 1,
        rootId: 0,
        width: 10,
        height: 10,
        truncated: false,
        rects: [
          [0, -1, 0, 1, -1, 0, 0, 10, 10],
          [2, 1, 2, 0, 1, 1, 1, 1, 1],
          [1, 0, 1, 1, -1, 0, 0, 5, 5],
        ],
        labels: {},
      }),
    ).toThrow();
  });

  it("finds the nearest directory and the top-level child", () => {
    const layout = sampleLayout();
    expect(nearestDirSlot(layout, 3)).toBe(1);
    expect(nearestDirSlot(layout, 1)).toBe(1);
    expect(nearestDirSlot(layout, 2)).toBe(0);
    expect(nearestDirSlot(layout, 5)).toBe(1);
    expect(topLevelSlot(layout, 4)).toBe(1);
    expect(topLevelSlot(layout, 2)).toBe(2);
    expect(topLevelSlot(layout, 0)).toBe(-1);
  });
});

describe("hitTest", () => {
  const layout = sampleLayout();

  it("finds the deepest block under the point", () => {
    expect(hitTest(layout, 10, 40)).toBe(3);
    expect(hitTest(layout, 70, 40)).toBe(4);
    expect(hitTest(layout, 110, 40)).toBe(5);
    expect(hitTest(layout, 150, 50)).toBe(2);
  });

  it("gives the directory for its frame and header", () => {
    expect(hitTest(layout, 10, 20)).toBe(1);
    expect(hitTest(layout, 1, 5)).toBe(0);
  });

  it("gives -1 outside the map", () => {
    expect(hitTest(layout, -1, 5)).toBe(-1);
    expect(hitTest(layout, 200, 5)).toBe(-1);
    expect(hitTest(layout, 5, 100)).toBe(-1);
  });

  it("agrees with a brute-force search on a large layout", () => {
    const tree = generateTree({ rootPath: "/r", nodes: 20000, seed: 3 });
    const map = layoutTreemap(tree.root, 1200, 800, { minPx: 2, maxRects: 50000, metric: "allocated" });
    const big = buildLayout({ scanId: 1, rootId: 0, width: 1200, height: 800, truncated: map.truncated, rects: map.rects, labels: map.labels });
    let seed = 1;
    const rnd = () => ((seed = (seed * 16807) % 2147483647) / 2147483647);
    for (let k = 0; k < 2000; k++) {
      const x = rnd() * 1200;
      const y = rnd() * 800;
      expect(hitTest(big, x, y)).toBe(bruteForce(big, x, y));
    }
  });
});

/** The deepest rect that contains the point and whose parents all contain it too (rects are rounded, so a child can stick out by 0.05). */
function bruteForce(layout: ReturnType<typeof buildLayout>, px: number, py: number): number {
  const reached = new Uint8Array(layout.count);
  let best = -1;
  for (let i = 0; i < layout.count; i++) {
    const inside =
      px >= layout.x[i]! && py >= layout.y[i]! && px < layout.x[i]! + layout.w[i]! && py < layout.y[i]! + layout.h[i]!;
    const parent = layout.parent[i]!;
    if (!inside || (parent !== -1 && !reached[parent])) continue;
    reached[i] = 1;
    if (best === -1 || isAncestor(layout, best, i)) best = i;
  }
  return best;
}

function isAncestor(layout: ReturnType<typeof buildLayout>, a: number, b: number): boolean {
  for (let s = layout.parent[b]!; s !== -1; s = layout.parent[s]!) if (s === a) return true;
  return false;
}

describe("focus", () => {
  const tab: MapLabel = {
    type: "tab",
    slot: 1,
    level: 1,
    text: "dir",
    font: "f",
    fig: null,
    figFont: "f",
    box: { x: 2, y: 16, w: 40, h: 16 },
  };
  const region: MapLabel = {
    type: "region",
    slot: 2,
    text: "big",
    font: "f",
    size: 30,
    x: 160,
    y: 60,
    fig: "1 GB",
    figFont: "f",
    figY: 70,
    box: { x: 130, y: 40, w: 60, h: 40 },
  };
  const file: MapLabel = {
    type: "file",
    slot: 3,
    lines: ["a"],
    font: "f",
    lineHeight: 15,
    x: 30,
    top: 50,
    fig: null,
    figFont: "f",
    box: { x: 20, y: 48, w: 20, h: 18 },
  };

  it("finds the folder of a tab or a region name, not of a file name", () => {
    const targets = nameTargets([tab, region, file], { sx: 1, sy: 1 });
    expect(targets.map((t) => t.slot)).toEqual([1, 2]);
    expect(nameAt(targets, 10, 20)).toBe(1);
    expect(nameAt(targets, 160, 60)).toBe(2);
    expect(nameAt(targets, 30, 55)).toBe(-1);
  });

  it("moves the boxes with a stretched layout and keeps their size", () => {
    const [t, r] = nameTargets([tab, region], { sx: 2, sy: 0.5 });
    expect(t!.box).toEqual({ x: 4, y: 8, w: 40, h: 16 });
    expect(r!.box).toEqual({ x: 290, y: 10, w: 60, h: 40 });
  });

  it("takes the folder of a name before the block under it", () => {
    expect(focusSlot(4, 1)).toBe(1);
    expect(focusSlot(4, -1)).toBe(4);
  });

  it("keeps the folder at level 2 clear, or the top-level block", () => {
    const tree = buildLayout({
      scanId: 1,
      rootId: 0,
      width: 100,
      height: 100,
      truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 100, 100],
        [1, 0, 1, 1, -1, 0, 0, 60, 100],
        [2, 0, 1, 0, 3, 60, 0, 40, 100],
        [3, 1, 2, 1, -1, 0, 0, 60, 50],
        [4, 1, 2, 0, 3, 0, 50, 60, 50],
        [5, 3, 3, 1, -1, 0, 0, 30, 50],
        [6, 5, 4, 0, 3, 0, 0, 30, 50],
      ],
      labels: {},
    });
    expect(clearSlot(tree, tree.slotOf.get(6)!)).toBe(tree.slotOf.get(3));
    expect(clearSlot(tree, tree.slotOf.get(3)!)).toBe(tree.slotOf.get(3));
    expect(clearSlot(tree, tree.slotOf.get(4)!)).toBe(tree.slotOf.get(1));
    expect(clearSlot(tree, tree.slotOf.get(1)!)).toBe(tree.slotOf.get(1));
    expect(clearSlot(tree, tree.slotOf.get(2)!)).toBe(tree.slotOf.get(2));
    expect(clearSlot(tree, 0)).toBe(-1);
  });
});
