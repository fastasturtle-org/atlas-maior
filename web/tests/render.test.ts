import { describe, expect, it } from "vitest";
import { MOCK_GROUPS } from "../mock/tree.ts";
import { contrast } from "../src/colors/oklch.ts";
import { createPalette, GROUP_KEYS, type MapTheme } from "../src/colors/palette.ts";
import { buildLayout } from "../src/model/layout.ts";
import { SetMark } from "../src/model/setmarks.ts";
import { deviceBoxes, haloReach, NAME_HALO, overHatch, paintLabels, paintName, PLATE_ALPHA, type LabelContext, type NameContext } from "../src/render/canvas2d.ts";
import type { MapLabel, RegionLabel } from "../src/render/labels.ts";
import { buildPlan, chainUp, colouring } from "../src/render/plan.ts";
import { regions } from "../src/model/regions.ts";
import { seamBounds } from "../src/render/seams.ts";
import { sampleLayout } from "./helpers.ts";

const palette = createPalette(MOCK_GROUPS, "light");

/** A css colour (hex or rgba) laid over an opaque hex colour, as hex. */
function over(top: string, under: string): string {
  const hex = (h: string) => [1, 3, 5].map((i) => Number.parseInt(h.slice(i, i + 2), 16));
  const m = /rgba\((\d+), (\d+), (\d+), ([\d.]+)\)/.exec(top);
  const [r, g, b, a] = m ? [Number(m[1]), Number(m[2]), Number(m[3]), Number(m[4])] : [...hex(top), 1];
  const u = hex(under);
  return `#${[r, g, b].map((c, i) => Math.round(c! * a! + u[i]! * (1 - a!)).toString(16).padStart(2, "0")).join("")}`;
}

/** The contrast of text on a label plate that lies on the darkest part of the hatch (the ink of the sheet). */
function onPlate(theme: MapTheme, text: string): number {
  const ink = over(theme.ink(1), theme.paper);
  const plate = over(theme.paperAlpha(PLATE_ALPHA), ink);
  return contrast(over(text, plate), plate);
}

describe("buildPlan", () => {
  it("keeps every leaf in one batch and gives neighbouring regions distinct inks", () => {
    const layout = sampleLayout();
    const plan = buildPlan(layout, palette);
    const all = [...plan.blocks, ...plan.leaves, ...plan.small].flatMap((b) => b.slots).sort((a,b) => a-b);
    expect(all).toEqual([2, 3, 4, 5]);
    expect(plan.grounds).toEqual([]);
    expect(plan.main[1]).not.toBe(plan.main[2]);
    expect(plan.leaves.find((batch) => batch.slots.includes(3))!.ink).toBe(plan.colouring.ink(plan.main[3]!));
  });

  it("keeps the colours when the file types change", () => {
    const layout = sampleLayout();
    const same = { ...layout, group: layout.group.map(() => 5) };
    expect(buildPlan(same, palette).main).toEqual(buildPlan(layout, palette).main);
  });

  it("gives a childless folder a region, and small items the tone of their parent", () => {
    const layout = sampleLayout();
    layout.firstChild[1] = -1;
    const plan = buildPlan(layout, palette);
    expect(regions(layout).owner[1]).toBe(1);
    expect(plan.blocks[0]!.slots).toContain(1);
    expect(plan.small).toEqual([{ color: plan.colouring.ink(plan.main[1]!).fill, slots: [5] }]);
    expect(plan.inSet).toEqual([]);
  });

  it("hatches the blocks of the delete set that have no children on the map, on both sheets", () => {
    // dir 1 in the set, file 4 kept inside it: files 3 and the small items block 5 get the hatch.
    const marks = Uint8Array.from([0, 1, 0, 1, 2, 1]);
    for (const p of [palette, createPalette(MOCK_GROUPS, "dark")]) {
      for (const mode of ["place", "age"] as const) {
        expect(buildPlan(sampleLayout([0, 3, 5, 1, -1, 4]), p, mode, marks).inSet).toEqual([3, 5]);
      }
    }
    expect(buildPlan(sampleLayout(), palette, "place", Uint8Array.from([0, 0, 1, 0, 0, 0])).inSet).toEqual([2]);
  });

  it("outlines a kept block of at least 8 px on each side, once, and not the blocks inside it", () => {
    // Slot 1 (dir, 120 x 82) kept with its children; slot 4 (a file, 40 x 64) kept on its own.
    expect(buildPlan(sampleLayout(), palette, "place", Uint8Array.from([1, 2, 1, 2, 2, 2])).kept).toEqual([1]);
    expect(buildPlan(sampleLayout(), palette, "place", Uint8Array.from([0, 1, 0, 1, 2, 1])).kept).toEqual([4]);
    // The small items block is 16 px wide: kept alone it gets the outline; nothing marked, nothing outlined.
    expect(buildPlan(sampleLayout(), palette, "place", Uint8Array.from([0, 1, 0, 1, 1, 2])).kept).toEqual([5]);
    expect(buildPlan(sampleLayout(), palette).kept).toEqual([]);
  });

  it("snaps inherited sides to one device pixel without changing the layout", () => {
    for (const ratio of [1, 1.25, 1.5, 2]) {
      const layout = sampleLayout();
      layout.x[3] = layout.x[1]! + 1 / ratio;
      const boxes = deviceBoxes(layout, ratio, ratio);
      const before = boxes.x[3];
      const edges = seamBounds(boxes, layout);
      expect(edges[12]).toBe(edges[4]);
      expect(boxes.x[3]).toBe(before);
      expect(edges[14]).not.toBe(edges[6]);
    }
  });

  it("uses the chosen six night washes and checks contrast on every stepped tone", () => {
    const night = createPalette(MOCK_GROUPS, "dark");
    const ink = colouring(night, "place");
    expect([0,10,20,30,40,50].map(i => ink.ink(i).fill)).toEqual(["#276290", "#5f5290", "#0f6653", "#954952", "#005e70", "#763e6d"]);
    for (let i = 0; i < ink.count; i++) expect(contrast(ink.ink(i).fill, night.map.inkHex)).toBeGreaterThanOrEqual(4.5);
  });

  it("fills folder grounds only when the layout was cut", () => {
    const layout = sampleLayout();
    expect(buildPlan(layout, palette).grounds).toEqual([]);
    const cut = { ...layout, truncated: true };
    expect(buildPlan(cut, palette).grounds.flatMap((b) => b.slots)).toEqual([1]);
  });
});

describe("buildPlan by age", () => {
  // root, dir 1, file 2, file 3, file 4, small items 5
  const layout = sampleLayout([0, 3, 5, 1, -1, 4]);

  it("fills every file and small items block with the ink of its own age class", () => {
    const plan = buildPlan(layout, palette, "age");
    const inkOf = (slot: number) => plan.leaves.find((b) => b.slots.includes(slot))!.ink;
    expect(inkOf(2)).toBe(palette.age(5));
    expect(inkOf(3)).toBe(palette.age(1));
    expect(inkOf(4)).toBe(palette.age(-1));
    expect(plan.small).toEqual([{ color: palette.age(4).fill, slots: [5] }]);
  });

  it("shows no type colour on the map", () => {
    const plan = buildPlan(layout, palette, "age");
    const typeFills = new Set(GROUP_KEYS.map((k) => palette.ink(k).fill));
    for (const b of plan.leaves) expect(typeFills.has(b.ink.fill)).toBe(false);
    for (const b of [...plan.small, ...plan.blocks]) expect(typeFills.has(b.color)).toBe(false);
  });

  it("fills a folder with no children on the map with its own age", () => {
    const flat = buildLayout({
      scanId: 1,
      rootId: 0,
      width: 100,
      height: 100,
      truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 100, 100, 0],
        [1, 0, 1, 1, -1, 0, 0, 100, 100, 5],
      ],
      labels: {},
    });
    expect(buildPlan(flat, palette, "age").blocks).toEqual([{ color: palette.age(5).fill, slots: [1] }]);
  });

  it("preserves the reported age of the folder as well as each file", () => {
    const plan = buildPlan(layout, palette, "age");
    expect(plan.main[1]).toBe(3);
    expect(plan.colouring.ink(plan.main[1]!)).toBe(palette.age(3));
  });

  it("keeps the same blocks in both modes", () => {
    const slots = (mode: "place" | "age") => {
      const p = buildPlan(layout, palette, mode);
      return [...p.blocks, ...p.leaves, ...p.small].flatMap((b) => b.slots).sort((a, b) => a - b);
    };
    expect(slots("age")).toEqual(slots("place"));
  });
});

describe("chainUp", () => {
  it("goes from a block up to its top-level region, without the root", () => {
    expect(chainUp(sampleLayout(), 5)).toEqual([5, 1]);
    expect(chainUp(sampleLayout(), 2)).toEqual([2]);
    expect(chainUp(sampleLayout(), 0)).toEqual([]);
  });
});

describe("paintLabels", () => {
  function fakeContext() {
    const texts: { text: string; x: number; y: number; font: string }[] = [];
    const transforms: number[][] = [];
    const ctx: LabelContext = {
      font: "",
      fillStyle: "",
      textAlign: "left",
      textBaseline: "alphabetic",
      globalAlpha: 1,
      setTransform: (...m: number[]) => void transforms.push(m),
      fillText(text, x, y) {
        texts.push({ text, x, y, font: this.font });
      },
      fillRect: () => undefined,
      measureText: (t) => ({ width: t.length * 6 }),
    };
    return { ctx, texts, transforms };
  }

  const tab: MapLabel = {
    type: "tab",
    slot: 1,
    level: 1,
    text: "dir",
    font: "600 12.5px serif",
    fig: "1.2 GB",
    figFont: "400 10.5px sans",
    box: { x: 2, y: 16, w: 80, h: 16 },
  };
  const figure: MapLabel = {
    type: "figure",
    slot: 3,
    text: "12 MB",
    font: "400 11px sans",
    x: 34,
    y: 68,
    box: { x: 20, y: 56, w: 28, h: 16 },
  };

  it("draws text at the device scale only", () => {
    const layout = sampleLayout();
    const { ctx, texts, transforms } = fakeContext();
    const n = paintLabels(ctx, layout, [tab, figure], palette, buildPlan(layout, palette), { sx: 1, sy: 1, ratio: 2 });
    expect(n).toBe(2);
    expect(transforms.at(-1)).toEqual([2, 0, 0, 2, 0, 0]);
    expect(texts.map((t) => t.text)).toEqual(["dir", "1.2 GB", "12 MB"]);
    expect(texts[0]!.font).toBe(tab.font);
  });

  it("puts a paper plate under a label on a block of the delete set, and only there", () => {
    const layout = sampleLayout();
    const rects: { x: number; y: number; w: number; h: number; style: string }[] = [];
    const { ctx } = fakeContext();
    ctx.fillRect = function (x, y, w, h) {
      rects.push({ x, y, w, h, style: String(this.fillStyle) });
    };
    const plate = palette.map.paperAlpha(PLATE_ALPHA);
    const marks = new Uint8Array(layout.count);
    marks[3] = SetMark.In;
    paintLabels(ctx, layout, [figure], palette, buildPlan(layout, palette, "place", marks), { sx: 1, sy: 1, ratio: 2 });
    expect(rects.filter((r) => r.style === plate)).toEqual([{ x: 20, y: 56, w: 28, h: 16, style: plate }]);
    rects.length = 0;
    paintLabels(ctx, layout, [figure], palette, buildPlan(layout, palette), { sx: 1, sy: 1, ratio: 2 });
    expect(rects.filter((r) => r.style === plate)).toEqual([]);
  });

  it("gives both kinds of file figure 4.5:1 contrast on every class, by day and night", () => {
    const file: MapLabel = { type: "file", slot: 3, lines: ["lib"], font: "12px serif", lineHeight: 15, fig: "12 MB", figFont: figure.font, x: 34, top: 40, box: figure.box };
    for (const scheme of ["light", "dark"] as const) {
      const p = createPalette(MOCK_GROUPS, scheme);
      for (const mode of ["place", "age"] as const) {
        const colours = colouring(p, mode);
        for (let cls = 0; cls < colours.count; cls++) {
          const layout = sampleLayout();
          const plan = buildPlan(layout, p, mode);
          plan.colouring = { ...colours, classOf: () => cls };
          const { ctx } = fakeContext();
          const styles: string[] = [];
          ctx.fillText = function (text) {
            if (text === "12 MB") styles.push(String(this.fillStyle));
          };
          paintLabels(ctx, layout, [figure, file], p, plan, { sx: 1, sy: 1, ratio: 1 });
          const fill = colours.ink(cls).fill;
          expect(styles).toHaveLength(2);
          for (const style of styles) expect(contrast(over(style, fill), fill), `${scheme} ${mode} ${cls}`).toBeGreaterThanOrEqual(4.5);
        }
      }
    }
  });

  it("keeps the label and its size readable on the plate of a hatched block", () => {
    for (const scheme of ["light", "dark"] as const) {
      const p = createPalette(MOCK_GROUPS, scheme);
      const layout = sampleLayout();
      const styles: string[] = [];
      const { ctx } = fakeContext();
      ctx.fillText = function () {
        styles.push(String(this.fillStyle));
      };
      const marks = new Uint8Array(layout.count);
      marks[3] = SetMark.In;
      const file: MapLabel = { type: "file", slot: 3, lines: ["a.bin"], font: "400 11px sans", lineHeight: 13, fig: "262 KB", figFont: "400 10px sans", x: 34, top: 40, box: { x: 10, y: 40, w: 48, h: 30 } };
      paintLabels(ctx, layout, [figure, file], p, buildPlan(layout, p, "place", marks), { sx: 1, sy: 1, ratio: 2 });
      expect(styles.length).toBe(3);
      for (const style of styles) expect(onPlate(p.map, style), `${scheme} ${style}`).toBeGreaterThanOrEqual(4.5);
    }
  });

  it("moves labels with a stretched layout but keeps their size", () => {
    // A resize shows the old layout stretched until the new one comes; the labels stay, and stay sharp.
    const layout = sampleLayout();
    const { ctx, texts, transforms } = fakeContext();
    paintLabels(ctx, layout, [tab], palette, buildPlan(layout, palette), { sx: 1.5, sy: 0.8, ratio: 2 });
    expect(transforms.at(-1)).toEqual([2, 0, 0, 2, 0, 0]);
    expect(texts[0]!.x).toBeCloseTo(2 * 1.5 + 5);
    expect(texts[1]!.x).toBeCloseTo(2 * 1.5 + 80 - 5);
  });
});

describe("deviceBoxes", () => {
  // Three columns in tenths, as the server sends them: edges at 33.3 and 66.7.
  const layout = buildLayout({
    scanId: 1,
    rootId: 0,
    width: 100,
    height: 50,
    truncated: false,
    rects: [
      [0, -1, 0, 1, -1, 0, 0, 100, 50],
      [1, 0, 1, 0, 1, 0, 0, 33.3, 50],
      [2, 0, 1, 0, 1, 33.3, 0, 33.4, 50],
      [3, 0, 1, 0, 1, 66.7, 0, 33.3, 25.5],
      [4, 0, 1, 0, 1, 66.7, 25.5, 33.3, 24.5],
    ],
    labels: {},
  });

  it("puts every edge on a whole device pixel, shared edges on the same one", () => {
    for (const [kx, ky] of [
      [1, 1],
      [2, 2],
      [1.5, 1.25],
      [0.913, 1.07],
    ] as const) {
      const box = deviceBoxes(layout, kx, ky);
      for (let i = 0; i < layout.count; i++) {
        for (const v of [box.x[i]!, box.y[i]!, box.w[i]!, box.h[i]!]) expect(Number.isInteger(v)).toBe(true);
      }
      expect(box.x[1]! + box.w[1]!).toBe(box.x[2]);
      expect(box.x[2]! + box.w[2]!).toBe(box.x[3]);
      expect(box.x[3]! + box.w[3]!).toBe(box.x[0]! + box.w[0]!);
      expect(box.y[3]! + box.h[3]!).toBe(box.y[4]);
      expect(box.y[4]! + box.h[4]!).toBe(box.h[0]);
    }
  });

  it("rounds to the nearest device pixel", () => {
    const box = deviceBoxes(layout, 2, 2);
    expect([box.x[2], box.w[2]]).toEqual([67, 66]);
    expect([box.y[4], box.h[4]]).toEqual([51, 49]);
  });
});

describe("paintName", () => {
  const name: RegionLabel = {
    type: "region",
    slot: 1,
    text: "stable",
    font: "400 44px serif",
    size: 44,
    x: 100,
    y: 60,
    fig: "24.5 GB",
    figFont: "400 17px sans",
    figY: 80,
    box: { x: 40, y: 20, w: 120, h: 66 },
  };

  function record() {
    const ops: { op: "stroke" | "fill"; text: string; width: number; blur: number; style: string }[] = [];
    const g: NameContext = {
      fillRect: () => undefined,
      font: "",
      fillStyle: "",
      strokeStyle: "",
      textAlign: "left",
      lineWidth: 1,
      lineJoin: "miter",
      shadowBlur: 0,
      shadowColor: "transparent",
      strokeText(text) {
        ops.push({ op: "stroke", text, width: this.lineWidth, blur: this.shadowBlur, style: String(this.strokeStyle) });
      },
      fillText(text) {
        ops.push({ op: "fill", text, width: 0, blur: this.shadowBlur, style: String(this.fillStyle) });
      },
    };
    return { g, ops };
  }

  it("prints names without a halo in Place and keeps a thin contour over mixed Age fills", () => {
    const {g,ops} = record();
    paintName(g, name, 100, 0, palette.map, 2);
    expect(ops.map(o => o.op)).toEqual(["fill", "fill"]);
    ops.length = 0;
    paintName(g, name, 100, 0, palette.map, 2, false, true);
    expect(ops.filter(o => o.op === "stroke").map(o => o.text)).toEqual(["stable","24.5 GB"]);
    expect(ops.every(o => o.blur === 0)).toBe(true);
  });

  it("puts a plate under a name on a hatched region, and keeps name and size readable on it", () => {
    for (const scheme of ["light", "dark"] as const) {
      const theme = createPalette(MOCK_GROUPS, scheme).map;
      const { g, ops } = record();
      const plates: { x: number; y: number; w: number; h: number; style: string }[] = [];
      g.fillRect = function (x, y, w, h) {
        plates.push({ x, y, w, h, style: String(this.fillStyle) });
      };
      paintName(g, name, 100, 0, theme, 2, true);
      expect(plates.length).toBe(1);
      const plate = plates[0]!;
      expect(plate.style).toBe(theme.paperAlpha(PLATE_ALPHA));
      expect(plate.x).toBeLessThanOrEqual(name.box.x);
      expect(plate.x + plate.w).toBeGreaterThanOrEqual(name.box.x + name.box.w);
      expect(plate.y).toBeLessThanOrEqual(name.box.y);
      expect(plate.y + plate.h).toBeGreaterThanOrEqual(name.box.y + name.box.h);
      expect(plate.x - (100 - name.box.w / 2)).toBeGreaterThanOrEqual(-haloReach(NAME_HALO[scheme], name.size));
      const fills = ops.filter((o) => o.op === "fill");
      expect(new Set(fills.map((o) => o.text))).toEqual(new Set(["stable", "24.5 GB"]));
      for (const o of fills) expect(onPlate(theme, o.style), `${scheme} ${o.text}`).toBeGreaterThanOrEqual(4.5);
    }
    const { g } = record();
    let plated = false;
    g.fillRect = () => void (plated = true);
    paintName(g, name, 100, 0, palette.map, 2);
    expect(plated).toBe(false);
  });

  it("finds a name that lies over a hatched block, also of a region that is not in the set", () => {
    const layout = sampleLayout();
    expect(overHatch(layout, [3], { x: 10, y: 40, w: 30, h: 20 })).toBe(true);
    expect(overHatch(layout, [3], { x: 50, y: 40, w: 30, h: 20 })).toBe(true);
    expect(overHatch(layout, [3], { x: 70, y: 40, w: 20, h: 20 })).toBe(false);
    expect(overHatch(layout, [], { x: 10, y: 40, w: 30, h: 20 })).toBe(false);
  });

  it("prints the night name and size once in the light sheet ink", () => {
    const night = createPalette(MOCK_GROUPS, "dark").map;
    const { g, ops } = record();
    paintName(g, name, 100, 0, night, 2);
    expect(ops.filter((o) => o.op === "stroke")).toEqual([]);
    expect(ops.map((o) => [o.text, o.blur, o.style])).toEqual([
      ["stable", 0, night.inkHex], ["24.5 GB", 0, night.inkHex],
    ]);
  });
});
