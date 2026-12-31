import { describe, expect, it } from "vitest";
import { layoutTreemap } from "../mock/layout.ts";
import { makeScenarioServer } from "../mock/scenarios.ts";
import { generateTree } from "../mock/tree.ts";
import { regions as regionsOfMap } from "../src/model/regions.ts";
import { mapIndex } from "../src/model/mapindex.ts";
import { Kind } from "../src/api/types.ts";
import { buildLayout, type LayoutInput, type TreemapLayout, type WireRect } from "../src/model/layout.ts";
import {
  folderCaption,
  LABEL_MIN_H,
  LABEL_MIN_W,
  placeLabels,
  type Box,
  type MapLabel,
} from "../src/render/labels.ts";

const MIN_LABEL_PX = 10.5;
const fonts = { serif: "serif", sans: "sans" };

/** A text measure close enough to a real font: 0.55 em per letter. */
function measure(font: string, text: string): number {
  return [...text].length * fontPx(font) * 0.55;
}

function fontPx(font: string): number {
  return Number.parseFloat(/(\d+(?:\.\d+)?)px/.exec(font)![1]!);
}

function mapOf(width: number, height: number, seed = 5): TreemapLayout {
  const tree = generateTree({ rootPath: "/Users/x", nodes: 6000, seed, chainShare: 0.12 });
  const map = layoutTreemap(tree.root, width, height, {
    minPx: 3,
    maxRects: 50000,
    metric: "allocated",
    collapse: true,
    labelW: LABEL_MIN_W,
    labelH: LABEL_MIN_H,
  });
  return buildLayout({ scanId: 1, rootId: 0, width, height, ...map });
}

function overlap(a: Box, b: Box): number {
  const w = Math.min(a.x + a.w, b.x + b.w) - Math.max(a.x, b.x);
  const h = Math.min(a.y + a.h, b.y + b.h) - Math.max(a.y, b.y);
  return w > 0 && h > 0 ? w * h : 0;
}

const LEVEL: Record<MapLabel["type"], number> = { region: 1, tab: 2, file: 3, figure: 3 };

describe("placeLabels", () => {
  for (const seed of [5, 8, 13]) {
    const desk = mapOf(1124, 852, seed);
    const plan = placeLabels(desk, measure, fonts);

    it(`never lets two labels overlap (seed ${seed})`, () => {
      const boxes = plan.labels.map((l) => l.box);
      for (let i = 0; i < boxes.length; i++) {
        for (let j = i + 1; j < boxes.length; j++) expect(overlap(boxes[i]!, boxes[j]!)).toBe(0);
      }
    });

    it(`keeps every label inside its block and on the map (seed ${seed})`, () => {
      for (const l of plan.labels) {
        expect(l.box.x).toBeGreaterThanOrEqual(-0.5);
        expect(l.box.y).toBeGreaterThanOrEqual(-0.5);
        expect(l.box.x + l.box.w).toBeLessThanOrEqual(desk.width + 0.5);
        expect(l.box.y + l.box.h).toBeLessThanOrEqual(desk.height + 0.5);
        if (l.type !== "region") {
          const s = l.slot;
          expect(l.box.x).toBeGreaterThanOrEqual(desk.x[s]! - 4.5);
          expect(l.box.x + l.box.w).toBeLessThanOrEqual(desk.x[s]! + desk.w[s]! + 0.5);
        }
      }
    });

    it(`never puts a region name on a named file (seed ${seed})`, () => {
      const regions = plan.labels.filter((l) => l.type === "region");
      const files = plan.labels.filter((l) => l.type === "file");
      expect(regions.length).toBeGreaterThan(0);
      for (const r of regions) {
        for (const f of files) expect(overlap(r.box, f.box)).toBe(0);
        expect(regionsOfMap(desk).owner[r.slot]).toBe(r.slot);
      }
    });

    it(`uses type of at least the minimum size and three levels at most (seed ${seed})`, () => {
      const levels = new Set(plan.labels.map((l) => LEVEL[l.type]));
      expect(levels.size).toBeLessThanOrEqual(3);
      for (const l of plan.labels) {
        expect(fontPx(l.font)).toBeGreaterThanOrEqual(MIN_LABEL_PX);
        if ("figFont" in l) expect(fontPx(l.figFont)).toBeGreaterThanOrEqual(MIN_LABEL_PX);
      }
    });
  }

  it("keeps real folder names and expands the dominant chain", () => {
    const layout = buildLayout({
      scanId: 1, rootId: 0, width: 400, height: 320, truncated: false,
      rects: [
        [0, -1, 0, Kind.Dir, -1, 0, 0, 400, 320],
        [1, 0, 1, Kind.Dir, -1, 0, 0, 400, 320],
        [2, 1, 2, Kind.Dir, -1, 0, 0, 100, 320],
        [4, 2, 4, Kind.Dir, -1, 0, 0, 100, 300],
        [5, 4, 5, Kind.File, 0, 0, 0, 100, 300],
      ],
      labels: { 1: "work", 2: "target", 3: "tmp", 4: "build" },
      chains: { 2: [3] },
      values: { 1: 4e9, 2: 1e9, 3: 1e9, 4: 9e8 },
    });
    const labels = placeLabels(layout, measure, fonts).labels;
    expect(folderCaption(layout, 2)).toBe("target");
    expect(folderCaption(layout, 3)).toBe("build");
    expect(regionsOfMap(layout).owner[1]).toBe(0);
    expect(labels.every(l => l.type !== "tab" || !l.text.includes(" / "))).toBe(true);
  });

  it("names the largest regions first and gives them the largest type", () => {
    const desk = mapOf(1124, 852);
    const regions = placeLabels(desk, measure, fonts).labels.filter((l) => l.type === "region");
    const areas = regions.map((r) => desk.w[r.slot]! * desk.h[r.slot]!);
    expect(areas).toEqual([...areas].sort((a, b) => b - a));
    const sizes = regions.map((r) => (r.type === "region" ? r.size : 0));
    for (const [i, size] of sizes.entries()) {
      expect(size).toBeGreaterThanOrEqual(17);
      expect(size).toBeLessThanOrEqual(Math.min(31, Math.round(Math.sqrt(areas[i]!) / 17) + 10));
    }
  });

  it("puts fewer labels on a phone map", () => {
    const desk = placeLabels(mapOf(1124, 852), measure, fonts).labels;
    const phone = placeLabels(mapOf(370, 640), measure, fonts).labels;
    expect(phone.length).toBeLessThan(desk.length);
    expect(phone.filter((l) => l.type === "region").every((l) => l.box.w <= 370)).toBe(true);
    expect(phone.filter((l) => l.type === "figure").length).toBeLessThanOrEqual(5);
  });

  it("gives an empty plan for an empty layout", () => {
    const empty = buildLayout({ scanId: 1, rootId: 0, width: 0, height: 0, truncated: false, rects: [], labels: {} });
    expect(placeLabels(empty, measure, fonts)).toEqual({ labels: [], hidden: 0 });
  });
});

/** A sheet of two top-level folders, one with this share of the width, each full of small files. */
function twoRegions(width: number, height: number, share: number, name = "ult"): TreemapLayout {
  const rects: WireRect[] = [[0, -1, 0, Kind.Dir, -1, 0, 0, width, height]];
  const labels: Record<string, string> = { "0": "/r", "1": name, "2": "rest" };
  const values: Record<string, number> = { "1": 9e9, "2": 1e9 };
  const split = Math.round(width * share);
  rects.push([1, 0, 1, Kind.Dir, -1, 0, 0, split, height], [2, 0, 1, Kind.Dir, -1, split, 0, width - split, height]);
  let id = 10;
  for (const [parent, x0, w] of [[1, 0, split], [2, split, width - split]] as const) {
    for (let y = 0; y + 20 <= height; y += 20) {
      for (let x = x0; x + 20 <= x0 + w; x += 20) rects.push([id++, parent, 2, Kind.File, 0, x, y, 20, 20]);
    }
  }
  return buildLayout({ scanId: 1, rootId: 0, width, height, truncated: false, rects, labels, values });
}

function regionLabel(layout: TreemapLayout, slot = 1) {
  const label = placeLabels(layout, measure, fonts).labels.find((l) => l.type === "region" && l.slot === slot);
  if (label?.type !== "region") throw new Error(`Missing region label for slot ${slot}`);
  return label;
}

describe("region name sizes", () => {
  it("scales names with the area and keeps the size readable on a phone", () => {
    const small = regionLabel(twoRegions(366, 640, 0.2));
    const large = regionLabel(twoRegions(1124, 852, 0.2));
    expect(small.size).toBeGreaterThanOrEqual(17);
    expect(fontPx(small.figFont)).toBeGreaterThanOrEqual(12);
    expect(large.size).toBeGreaterThan(small.size);
    expect(fontPx(large.figFont)).toBeGreaterThan(fontPx(small.figFont));
  });

  it("caps the size of names on large regions", () => {
    const layout = twoRegions(1124, 852, 0.76);
    expect(regionLabel(layout).size).toBe(31);
    expect(regionLabel(layout, 2).size).toBe(31);
  });

  it("shrinks the name to fit the region", () => {
    const layout = twoRegions(1124, 852, 0.4, "medium-folder-name-with-more-letters");
    expect(regionLabel(layout).size).toBeLessThan(31);
  });

  it("puts the size next to the name when there is room", () => {
    const l = regionLabel(twoRegions(1124, 852, 0.76));
    expect(l.figY).toBe(l.y);
    expect(l.figureOffset!).toBeGreaterThan(l.nameOffset!);
    expect(l.figY).toBeLessThanOrEqual(l.box.y + l.box.h);
  });
});

describe("type", () => {
  it("uses the serif roman for names and the sans for figures, never italic", () => {
    const { labels } = placeLabels(mapOf(1124, 852), measure, { serif: "S", sans: "A" });
    expect(labels.length).toBeGreaterThan(0);
    for (const l of labels) {
      expect(l.font).toMatch(l.type === "figure" ? / A$/ : / S$/);
      expect(l.font).not.toMatch(/italic/);
      if ("figFont" in l) expect(l.figFont).toMatch(/ A$/);
    }
  });
});

/** One folder with files below it, from (x, y), in rows of 20 px. */
function filesIn(rects: WireRect[], parent: number, depth: number, x: number, y: number, w: number, h: number, firstId: number): void {
  let id = firstId;
  for (let fy = y; fy + 20 <= y + h; fy += 20) rects.push([id++, parent, depth, Kind.File, 0, x, fy, w, 20]);
}

const tabOf = (labels: MapLabel[], slot: number) => labels.find((l) => l.type === "tab" && l.slot === slot);

describe("tabs of a folder and of a folder inside it at the same corner", () => {
  /**
   * `/Users/demo/.cache` (level 3) is mostly the named place `accio` (level 4) at its top-left corner: the named
   * tab is placed in an earlier pass than the deep folder tab of `.cache`.
   */
  function deepParentOfNamed(): TreemapLayout {
    const rects: WireRect[] = [
      [0, -1, 0, Kind.Dir, -1, 0, 0, 1000, 700],
      [1, 0, 1, Kind.Dir, -1, 0, 0, 1000, 700],
      [2, 1, 2, Kind.Dir, -1, 300, 0, 700, 700],
      [3, 2, 3, Kind.Dir, -1, 300, 300, 200, 300],
      [4, 3, 4, Kind.Dir, -1, 300, 300, 200, 250],
      [5, 3, 4, Kind.File, 0, 300, 550, 200, 50],
    ];
    filesIn(rects, 1, 2, 0, 0, 300, 700, 100);
    filesIn(rects, 2, 3, 300, 0, 700, 300, 200);
    filesIn(rects, 2, 3, 500, 300, 500, 400, 300);
    filesIn(rects, 4, 5, 300, 300, 200, 240, 400);
    const labels = { "0": "/", "1": "Users", "2": "demo", "3": ".cache", "4": "accio", "5": "other.bin" };
    const values = { "1": 90e9, "2": 70e9, "3": 24.7e9, "4": 20.4e9, "5": 4e9 };
    const entities = { "4": { name: "accio code index", key: "accio", total: 20.4e9, places: 1 } };
    return buildLayout({ scanId: 1, rootId: 0, width: 1000, height: 700, truncated: false, rects, labels, values, entities });
  }

  /** The named place `Toolbox` (level 1, small) holds the plain folder `apps` (level 2) at its top-left corner. */
  function namedParentOfPlain(): TreemapLayout {
    const rects: WireRect[] = [
      [0, -1, 0, Kind.Dir, -1, 0, 0, 1000, 700],
      [1, 0, 1, Kind.Dir, -1, 0, 0, 150, 130],
      [2, 1, 2, Kind.Dir, -1, 0, 0, 150, 110],
      [3, 1, 2, Kind.File, 0, 0, 110, 150, 20],
      [4, 0, 1, Kind.Dir, -1, 150, 0, 850, 700],
      [5, 0, 1, Kind.Dir, -1, 0, 130, 150, 570],
    ];
    filesIn(rects, 2, 3, 0, 0, 150, 100, 100);
    filesIn(rects, 4, 2, 150, 0, 850, 700, 200);
    filesIn(rects, 5, 2, 0, 130, 150, 560, 300);
    const labels = { "0": "/Users/demo", "1": "Toolbox", "2": "apps", "3": "state.db", "4": "work", "5": "Music" };
    const values = { "1": 3e9, "2": 2.6e9, "3": 0.4e9, "4": 80e9, "5": 17e9 };
    const entities = { "1": { name: "Toolbox", key: "toolbox", total: 3e9, places: 1 } };
    return buildLayout({ scanId: 1, rootId: 0, width: 1000, height: 700, truncated: false, rects, labels, values, entities });
  }

  for (const [name, make, outer, inner] of [
    ["a named place inside a deep folder", deepParentOfNamed, 3, 4],
    ["a plain folder inside a named place", namedParentOfPlain, 1, 2],
  ] as const) {
    it(`keeps the named folder visible without overlapping a parent or sibling (${name})`, () => {
      const layout = make();
      const labels = placeLabels(layout, measure, fonts).labels;
      const owner = labels.find(l => l.slot === outer);
      const child = labels.find(l => l.slot === inner);
      expect(owner).toBeDefined();
      if (child) expect(overlap(child.box, owner!.box)).toBe(0);
      const index = mapIndex(layout, labels);
      expect(index.some(e => e.slot === outer)).toBe(true);
      if (child) expect(index.find(e => e.slot === inner)?.inner).toBe(true);
    });
  }
});

/** The map of a mock scenario as the page asks for it, with its named places. */
function scenarioMap(name: string, rootPath: string, width: number, height: number): TreemapLayout {
  const server = makeScenarioServer(name, { token: "t", rootPath, nodes: 2500, sizeSpread: 1, scanMs: 10 });
  const url = `/api/v1/treemap?id=0&w=${width}&h=${height}&min_px=3&collapse=1&label_w=${LABEL_MIN_W}&label_h=${LABEL_MIN_H}&places=1&entities=1`;
  const body = server.handle({ method: "GET", url, headers: { "x-maior-token": "t" } }).body as {
    scan_id: number; id: number; truncated: boolean; rects: WireRect[]; labels: Record<string, string>;
    chains?: Record<string, number[]>; values?: Record<string, number>; entities?: LayoutInput["entities"];
  };
  return buildLayout({
    scanId: body.scan_id, rootId: body.id, width, height, truncated: body.truncated, rects: body.rects, labels: body.labels,
    chains: body.chains ?? {}, values: body.values ?? {}, entities: body.entities ?? null,
  });
}

describe("tabs read from outside in on the mock maps", () => {
  for (const [name, root] of [["named-corner", "/"], ["named-places", "/Users/demo"]] as const) {
    for (const [w, h] of [[1124, 852], [1440, 900], [390, 640]] as const) {
      it(`never puts a tab after or below the tab of a folder inside it (${name}, ${w}×${h})`, () => {
        const layout = scenarioMap(name, root, w, h);
        const tabs = placeLabels(layout, measure, fonts).labels.filter((l) => l.type === "tab");
        const above = (inner: number, outer: number) => {
          for (let p = layout.parent[inner]!; p > 0; p = layout.parent[p]!) if (p === outer) return true;
          return false;
        };
        for (const o of tabs) {
          for (const i of tabs) {
            if (!above(i.slot, o.slot)) continue;
            const after = o.box.y >= i.box.y + i.box.h || (o.box.y === i.box.y && o.box.x > i.box.x);
            expect(after, `${o.slot} after ${i.slot}`).toBe(false);
          }
        }
      });
    }
  }

  it("preserves checkout names for hashes and the distinct paths through a collapsed worktree", () => {
    const layout = scenarioMap("named-places", "/Users/demo", 1124, 852);
    const captions = Array.from({ length: layout.count }, (_, i) => folderCaption(layout, i));
    for (const name of ["Bazel output · main", "Bazel output · stable", "1/ult", "2/ult"]) {
      expect(captions).toContain(name);
    }
  });

  it("avoids a second copy of the folder size for an unnamed file that fills its folder", () => {
    const layout = buildLayout({
      rootId: 0, scanId: 1, width: 400, height: 300, truncated: false,
      rects: [
        [0, -1, 0, Kind.Dir, -1, 0, 0, 400, 300],
        [1, 0, 1, Kind.Dir, -1, 0, 0, 400, 300],
        [2, 1, 2, Kind.File, 0, 0, 0, 400, 300],
      ],
      labels: { 1: "Documents", 2: "a".repeat(150) }, values: { 1: 1e9, 2: 1e9 },
    });
    const plan = placeLabels(layout, measure, fonts);
    expect(plan.labels.map((l) => [l.type, l.slot])).toEqual([["region", 1]]);
  });

  it("uses printed disk names consistently in the index", () => {
    const layout = scenarioMap("named-corner", "/", 1124, 852);
    const labels = placeLabels(layout, measure, fonts).labels;
    const index = mapIndex(layout, labels);
    expect(index.some(e => e.name === "accio")).toBe(true);
    expect(index.some(e => e.name === "accio data")).toBe(false);
    for (const entry of index) {
      const l = labels.find(l => l.slot === entry.slot)!;
      expect(entry.name).toBe(l.type === "file" ? l.lines.join("") : l.text);
    }
  });
});
