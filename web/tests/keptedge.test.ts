// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { MOCK_GROUPS } from "../mock/tree.ts";
import { createPalette } from "../src/colors/palette.ts";
import { SetMark } from "../src/model/setmarks.ts";
import { Canvas2DRenderer, keptOutline, keptSides } from "../src/render/canvas2d.ts";
import { entityLayout } from "./helpers.ts";

const map = { x: 0, y: 0, w: 1000, h: 600 };
const count = (s: ReturnType<typeof keptSides>) => Object.values(s).filter(Boolean).length;

describe("the sides of a kept block", () => {
  it("keeps four sides for a block in the middle", () => {
    expect(keptSides({ x: 200, y: 100, w: 300, h: 200 }, map, 1.5)).toEqual({ top: true, right: true, bottom: true, left: true });
  });

  it("keeps two sides for a block at a corner, and one for a block along an edge", () => {
    expect(keptSides({ x: 0, y: 0, w: 300, h: 200 }, map, 1.5)).toEqual({ top: false, right: true, bottom: true, left: false });
    expect(keptSides({ x: 700, y: 400, w: 300, h: 200 }, map, 1.5)).toEqual({ top: true, right: false, bottom: false, left: true });
    expect(count(keptSides({ x: 0, y: 0, w: 500, h: 600 }, map, 1.5))).toBe(1);
  });

  it("keeps none for a block that fills the map", () => {
    expect(count(keptSides(map, map, 1.5))).toBe(0);
  });

  it("takes an edge within 1.5 device pixels as the map edge, not one a little further", () => {
    expect(keptSides({ x: 1, y: 1.5, w: 998, h: 597.5 }, map, 1.5)).toEqual({ top: false, right: false, bottom: false, left: false });
    expect(keptSides({ x: 2, y: 2, w: 996, h: 596 }, map, 1.5)).toEqual({ top: true, right: true, bottom: true, left: true });
  });
});

function path() {
  const ops: string[] = [];
  return {
    ops,
    rect: (...a: number[]) => void ops.push(`rect ${a.join(",")}`),
    moveTo: (...a: number[]) => void ops.push(`move ${a.join(",")}`),
    lineTo: (...a: number[]) => void ops.push(`line ${a.join(",")}`),
  };
}

describe("the outline of a kept block", () => {
  const b = { x: 100, y: 50, w: 200, h: 100 };
  const all = { top: true, right: true, bottom: true, left: true };

  it("is one rect, as before, when all four sides are drawn", () => {
    const p = path();
    keptOutline(p, b, 2, all);
    expect(p.ops).toEqual(["rect 102,52,196,96"]);
  });

  it("is one line along the two inner sides at a corner", () => {
    const p = path();
    keptOutline(p, b, 2, { top: false, right: true, bottom: true, left: false });
    expect(p.ops).toEqual(["move 298,52", "line 298,148", "line 102,148"]);
  });

  it("is two lines for two opposite sides, and nothing for no side", () => {
    const p = path();
    keptOutline(p, b, 2, { top: true, right: false, bottom: true, left: false });
    expect(p.ops).toEqual(["move 102,52", "line 298,52", "move 298,148", "line 102,148"]);
    const q = path();
    keptOutline(q, b, 2, { top: false, right: false, bottom: false, left: false });
    expect(q.ops).toEqual([]);
  });
});

let calls: { canvas: string; method: string; args: unknown[] }[] = [];
const original = HTMLCanvasElement.prototype.getContext;

beforeEach(() => {
  calls = [];
  HTMLCanvasElement.prototype.getContext = function (this: HTMLCanvasElement) {
    const self = this as HTMLCanvasElement & { __ctx?: unknown };
    const canvas = this.className || "base";
    self.__ctx ??= new Proxy({ fillStyle: "", strokeStyle: "", font: "", globalAlpha: 1, lineWidth: 1 } as Record<string | symbol, unknown>, {
      get(target, key) {
        if (key in target) return target[key];
        if (key === "measureText") return (text: string) => ({ width: text.length * 6 });
        if (key === "createImageData") return (w: number, h: number) => ({ data: new Uint8ClampedArray(w * h * 4) });
        if (key === "createRadialGradient") return () => ({ addColorStop() {} });
        if (key === "createPattern") return () => ({ pattern: true });
        return (...args: unknown[]) => void calls.push({ canvas, method: String(key), args });
      },
      set(target, key, value) {
        target[key] = value;
        return true;
      },
    });
    return self.__ctx;
  } as typeof original;
});

afterEach(() => {
  HTMLCanvasElement.prototype.getContext = original;
});

describe("the kept outline on the map", () => {
  const palette = createPalette(MOCK_GROUPS, "light");
  const strokeOf = (keptSlots: number[]) => {
    const layout = entityLayout(false);
    const marks = new Uint8Array(layout.count);
    for (const s of [1, 2, 3, 4, 5, 6]) marks[s] = SetMark.In;
    for (const s of keptSlots) marks[s] = SetMark.Kept;
    const r = new Canvas2DRenderer(document);
    r.resize(1200, 800, 1);
    calls = [];
    r.draw(layout, palette, { labels: false, colour: "place", setMarks: marks, look: "disk" });
    const base = calls.filter((c) => c.canvas === "base");
    const dash = base.findIndex((c) => c.method === "setLineDash" && (c.args[0] as number[]).length > 0);
    return dash < 0 ? [] : base.slice(dash, base.findIndex((c, i) => i > dash && c.method === "stroke")).filter((c) => ["rect", "moveTo", "lineTo"].includes(c.method));
  };

  it("leaves out the sides on the edge of the map and keeps the inner one", () => {
    // _bazel_x (slot 1) lies on the left, top and bottom edges of the map; its right side is inside.
    const ops = strokeOf([1]);
    expect(ops.map((c) => c.method)).toEqual(["moveTo", "lineTo"]);
    expect(ops[0]!.args).toEqual([597.5, 2.5]);
    expect(ops[1]!.args).toEqual([597.5, 797.5]);
  });

  it("draws two kept blocks side by side with their inner sides only", () => {
    // app (slot 7) lies on the top and right edges: its bottom and left sides stay, as one line.
    const ops = strokeOf([1, 7]);
    expect(ops.map((c) => c.method)).toEqual(["moveTo", "lineTo", "moveTo", "lineTo", "lineTo"]);
    expect(ops[2]!.args).toEqual([1197.5, 597.5]);
    expect(ops[3]!.args).toEqual([602.5, 597.5]);
    expect(ops[4]!.args).toEqual([602.5, 2.5]);
  });
});
