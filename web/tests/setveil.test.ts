// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { MOCK_GROUPS } from "../mock/tree.ts";
import { createPalette } from "../src/colors/palette.ts";
import { buildLayout } from "../src/model/layout.ts";
import { SetMark } from "../src/model/setmarks.ts";
import { Canvas2DRenderer, deviceBoxes, SET_VEIL_ALPHA, setVeilPath } from "../src/render/canvas2d.ts";
import type { DrawOptions } from "../src/render/renderer.ts";
import { entityLayout } from "./helpers.ts";

/** One call on a canvas: the method, its arguments, and the fill and stroke at that moment. */
interface Call {
  canvas: string;
  method: string;
  args: unknown[];
  fill: string;
}

let calls: Call[] = [];
const original = HTMLCanvasElement.prototype.getContext;

/** A 2D context that records every call in order, for all canvases of the page. */
function recording(canvas: HTMLCanvasElement): unknown {
  const state: Record<string | symbol, unknown> = { fillStyle: "", strokeStyle: "", font: "", globalAlpha: 1, lineWidth: 1 };
  return new Proxy(state, {
    get(target, key) {
      if (key in target) return target[key];
      if (key === "measureText") return (text: string) => ({ width: text.length * 6 });
      if (key === "createImageData") return (w: number, h: number) => ({ data: new Uint8ClampedArray(w * h * 4) });
      if (key === "createRadialGradient") return () => ({ addColorStop() {} });
      if (key === "createPattern") return () => ({ pattern: true });
      return (...args: unknown[]) => {
        calls.push({ canvas: canvas.className || "base", method: String(key), args, fill: String(target.fillStyle) });
      };
    },
    set(target, key, value) {
      target[key] = value;
      return true;
    },
  });
}

beforeEach(() => {
  calls = [];
  HTMLCanvasElement.prototype.getContext = function (this: HTMLCanvasElement) {
    const self = this as HTMLCanvasElement & { __ctx?: unknown };
    self.__ctx ??= recording(this);
    return self.__ctx;
  } as typeof original;
});

afterEach(() => {
  HTMLCanvasElement.prototype.getContext = original;
});

const palette = createPalette(MOCK_GROUPS, "light");

function draw(options: Partial<DrawOptions>, marks: Uint8Array | null, layout = entityLayout(false)) {
  const r = new Canvas2DRenderer(document);
  r.resize(1200, 800, 1);
  calls = [];
  r.draw(layout, palette, { labels: true, colour: "place", setMarks: marks, ...options });
  return { layout, renderer: r, base: calls.filter((c) => c.canvas === "base"), names: calls.filter((c) => c.canvas === "map-name") };
}

/** _bazel_x (slot 1) in the set with execroot (slot 4) kept inside it. */
function marksOf(count: number): Uint8Array {
  const marks = new Uint8Array(count);
  for (const s of [1, 2, 3, 5, 6]) marks[s] = SetMark.In;
  for (const s of [4, 5, 6]) marks[s] = SetMark.Kept;
  return marks;
}

describe("folder captions near a moving outline", () => {
  it("draws the child frame behind an opaque parent tab without blocking clicks on it", () => {
    const layout = buildLayout({
      rootId: 0, scanId: 1, width: 1200, height: 800, truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 1200, 800, 1],
        [1, 0, 1, 1, -1, 0, 0, 180, 90, 1],
        [2, 1, 2, 0, 0, 0, 0, 50, 90, 1],
        [3, 1, 2, 0, 0, 50, 0, 130, 90, 1],
      ],
      labels: { 0: "home", 1: "Documents" },
      values: { 0: 20e9, 1: 1e9 },
    });
    const { renderer } = draw({}, null, layout);
    expect(renderer.nameAt(50, 8)).toBe(1);
    calls = [];
    renderer.highlight({ hover: 2, selected: 3, focus: null });
    const clips = calls.filter((c) => c.canvas === "map-overlay" && c.method === "clip" && c.args[0] === "evenodd");
    expect(clips).toHaveLength(2);
    expect(renderer.nameAt(50, 8)).toBe(1);
    expect(renderer.nameAt(50, 40)).toBe(-1);
    const tab = renderer.labelBoxes().find((l) => l.type === "tab")!;
    const glow = calls.filter((c) => c.canvas.startsWith("map-band") && c.method === "rect");
    expect(glow[1]!.args).toEqual([tab.box.x, tab.box.y, tab.box.w, tab.box.h]);

    calls = [];
    renderer.highlight({ hover: 3, selected: 3, focus: null });
    expect(calls.some((c) => c.canvas.startsWith("map-band"))).toBe(false);
  });

  it("keeps the index but clears hit targets when labels are hidden", () => {
    const { renderer, layout } = draw({}, null);
    const labels = renderer.mapLabels();
    const tab = renderer.labelBoxes().find((l) => l.type === "tab")!;
    const hit = () => renderer.nameAt(tab.box.x + 1, tab.box.y + 1);
    expect(hit()).toBe(tab.slot);
    const stats = renderer.draw(layout, palette, { labels: false, colour: "place" });
    expect(stats.labels).toBe(0);
    expect(renderer.labelBoxes()).toEqual([]);
    expect(renderer.mapLabels()).toEqual(labels);
    expect(hit()).toBe(-1);
    renderer.draw(layout, palette, { labels: true, colour: "place" });
    expect(hit()).toBe(tab.slot);
  });

  it("restores a title under the pointer unless a persistent selection covers it", () => {
    const layout = buildLayout({
      rootId: 0, scanId: 1, width: 1200, height: 800, truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 1200, 800, 1],
        [1, 0, 1, 1, -1, 0, 0, 1200, 800, 1],
        [2, 1, 2, 0, 0, 0, 0, 600, 800, 1],
        [3, 1, 2, 0, 0, 600, 0, 600, 800, 1],
      ],
      labels: { 0: "home", 1: "work" },
      values: { 0: 20e9, 1: 20e9 },
    });
    const { renderer } = draw({}, null, layout);
    const label = renderer.element.querySelector(".map-name")!;
    const at = () => renderer.nameAt(600, 400);
    expect(at()).toBe(1);
    const before = renderer.drawCount;
    calls = [];
    renderer.highlight({ hover: 2, selected: -1, focus: null });
    expect(label.classList.contains("is-faded")).toBe(true);
    // Entering from the crossing frame reaches the same title as a direct move.
    expect(at()).toBe(1);
    renderer.highlight({ hover: at(), selected: -1, focus: null });
    expect(label.classList.contains("is-faded")).toBe(false);
    const clips = calls.filter((c) => c.canvas.startsWith("map-band") && c.method === "rect");
    // The clipping bounds and the two shadow rectangles, with no rectangular hole for the title.
    expect(clips).toHaveLength(3);
    renderer.highlight({ hover: -1, selected: 2, focus: null });
    expect(at()).toBe(-1);
    renderer.highlight({ hover: 1, selected: -1, focus: null });
    expect(at()).toBe(1);
    renderer.obstruction("plate", { x: 590, y: 390, w: 60, h: 20 });
    expect(at()).toBe(-1);
    renderer.obstruction("plate", null);
    expect(at()).toBe(1);
    expect(renderer.drawCount).toBe(before);
  });
});

describe("the veil of sheet II", () => {
  it("is one even-odd fill of paper at 80 %, between the blocks and the tabs, so no tab is cut", () => {
    const layout = entityLayout(false);
    const { base, renderer } = draw({ look: "disk" }, marksOf(layout.count));
    const veil = base.findIndex((c) => c.method === "fill" && c.args[0] === "evenodd");
    expect(veil).toBeGreaterThan(0);
    expect(base[veil]!.fill).toBe(palette.map.paperAlpha(SET_VEIL_ALPHA));
    expect(base.filter((c) => c.method === "fill" && c.args[0] === "evenodd").length).toBe(1);
    const placed = renderer.labelPlan(layout, palette.map).plan.labels;
    const tabTexts = placed.flatMap((l) => (l.type === "tab" ? [l.text, ...(l.fig ? [l.fig] : [])] : []));
    const fileTexts = placed.flatMap((l) => (l.type === "file" ? [...l.lines, ...(l.fig ? [l.fig] : [])] : l.type === "figure" ? [l.text] : []));
    expect(tabTexts.length).toBeGreaterThan(0);
    expect(fileTexts.length).toBeGreaterThan(0);
    const texts = (from: number, to: number) => base.slice(from, to).filter((c) => c.method === "fillText").map((c) => String(c.args[0]));
    // The tabs over the veil, whole; file names and figures under it, quiet as the rest of the base map.
    expect(texts(veil, base.length)).toEqual(tabTexts);
    expect(texts(0, veil)).toEqual(fileTexts);
  });

  it("leaves the region names to their own canvases on top, in full ink and whole", () => {
    // Two terminal folders, one marked and one behind the paper.
    const layout = buildLayout({
      rootId: 0, scanId: 1, width: 1200, height: 800, truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 1200, 800, 1],
        [1, 0, 1, 1, -1, 0, 0, 600, 800, 1],
        [2, 0, 1, 1, -1, 600, 0, 600, 800, 1],
      ],
      labels: { "0": "home", "1": "Projects", "2": "Music" },
      values: { "0": 20e9, "1": 10e9, "2": 10e9 },
    });
    const { names, renderer } = draw({ look: "disk" }, Uint8Array.of(0, SetMark.In, 0), layout);
    const host = renderer.element;
    const kids = [...host.children].map((e) => e.className);
    expect(kids.indexOf("map-names")).toBeGreaterThan(kids.indexOf(""));
    // Clip only the paper under the lettering where it crosses a hatch.
    let clipped = false;
    const text: unknown[] = [];
    for (const c of names) {
      if (c.method === "clip") clipped = true;
      if (c.method === "restore") clipped = false;
      if (c.method === "fillText") {
        expect(clipped).toBe(false);
        text.push(c.args[0]);
      }
    }
    expect(text).toContain("Projects");
    expect(text).toContain("Music");
  });

  it("draws a dashed outline on each kept item large enough, over the veil", () => {
    const layout = entityLayout(false);
    const { base } = draw({ look: "disk" }, marksOf(layout.count));
    const dash = base.findIndex((c) => c.method === "setLineDash" && (c.args[0] as number[]).length > 0);
    const veil = base.findIndex((c) => c.method === "fill" && c.args[0] === "evenodd");
    expect(dash).toBeGreaterThan(veil);
    const stroke = base.slice(dash).find((c) => c.method === "stroke");
    expect(stroke).toBeDefined();
  });

  it("is not drawn on sheet I, and the draw of sheet I is the same call for call as without the option", () => {
    const layout = entityLayout(false);
    const marks = marksOf(layout.count);
    const plain = draw({}, marks).base;
    const sheetI = draw({ look: null }, marks).base;
    expect(sheetI).toEqual(plain);
    expect(plain.some((c) => c.method === "fill" && c.args[0] === "evenodd")).toBe(false);
  });

  it("has no hatch on a map of only the set", () => {
    const layout = entityLayout(false);
    const marks = marksOf(layout.count);
    const hatched = draw({}, marks).base.filter((c) => c.method === "fill" && (c.fill as unknown) === "[object Object]");
    const only = draw({ look: "only" }, marks).base.filter((c) => c.method === "fill" && (c.fill as unknown) === "[object Object]");
    expect(hatched.length).toBe(1);
    expect(only.length).toBe(0);
  });

  it("veils all of an empty set", () => {
    const { base } = draw({ look: "disk" }, null);
    const veil = base.find((c) => c.method === "fill" && c.args[0] === "evenodd");
    expect(veil).toBeDefined();
  });
});

describe("setVeilPath", () => {
  it("cuts the map at each place of the set and fills it again at each kept item inside", () => {
    const layout = entityLayout(false);
    const box = deviceBoxes(layout, 1, 1);
    const rects: number[][] = [];
    const cuts = setVeilPath({ rect: (...r) => void rects.push(r) }, layout, box, marksOf(layout.count), 1200, 800);
    // The map, the place _bazel_x (slot 1), and the kept execroot (slot 4) inside it.
    expect(cuts).toBe(2);
    expect(rects).toEqual([
      [0, 0, 1200, 800],
      [0, 0, 600, 800],
      [0, 0, 600, 600],
    ]);
    // Even-odd: a point is veiled when an odd number of rects hold it.
    const veiled = (x: number, y: number) => rects.filter(([rx, ry, w, h]) => x >= rx! && x < rx! + w! && y >= ry! && y < ry! + h!).length % 2 === 1;
    expect(veiled(100, 700)).toBe(false); // install.bin, in the set
    expect(veiled(100, 100)).toBe(true); // a.o, kept
    expect(veiled(900, 100)).toBe(true); // app, not in the set
  });

  it("is the whole map with no set", () => {
    const layout = entityLayout(false);
    const rects: number[][] = [];
    expect(setVeilPath({ rect: (...r) => void rects.push(r) }, layout, deviceBoxes(layout, 1, 1), null, 10, 10)).toBe(0);
    expect(rects).toEqual([[0, 0, 10, 10]]);
  });
});
