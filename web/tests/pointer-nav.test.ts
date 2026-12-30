import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import { formatFigure } from "../src/format/format.ts";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { chainItem, chainRows, deeperTarget, descentTo, placeMenu, sameMap, upTarget, type ChainRow } from "../src/model/chain.ts";
import { buildLayout, type WireRect } from "../src/model/layout.ts";
import { middleElide } from "../src/format/names.ts";
import { chooseHoverTab, fitHoverTab, labelBoxes, overlayTabs } from "../src/render/hovertabs.ts";
import type { TabLabel } from "../src/render/labels.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { chainBarShare, chainRowText } from "../src/views/chainmenu.ts";
import { keyAction, shortcutLabel } from "../src/views/keys.ts";
import { highlightFor, rehoverPoint } from "../src/views/mapview.ts";
import { makeServer } from "./helpers.ts";

/**
 * root 0
 *   chain rect 10 (a → b 11 → c 12), level 1
 *     file 20, level 2
 *     dir 30 "d", level 2
 *       dir 40 "e", level 3
 *         file 41, level 4
 *       file 31, level 3
 *   file 50, level 1
 *   small items of root, level 1
 */
function chainLayout() {
  const rects: WireRect[] = [
    [0, -1, 0, Kind.Dir, -1, 0, 0, 400, 200],
    [10, 0, 3, Kind.Dir, -1, 0, 0, 300, 200],
    [20, 10, 4, Kind.File, 1, 0, 0, 100, 200],
    [30, 10, 4, Kind.Dir, -1, 100, 0, 200, 200],
    [40, 30, 5, Kind.Dir, -1, 100, 0, 200, 100],
    [41, 40, 6, Kind.File, 1, 100, 0, 200, 100],
    [31, 30, 5, Kind.File, 1, 100, 100, 200, 100],
    [50, 0, 1, Kind.File, 2, 300, 0, 100, 150],
    [-1, 0, 1, Kind.Other, -1, 300, 150, 100, 50],
  ];
  return buildLayout({
    scanId: 1,
    rootId: 0,
    width: 400,
    height: 200,
    truncated: false,
    rects,
    labels: { "0": "/Users/x", "10": "a", "11": "b", "12": "c", "30": "d" },
    chains: { "10": [11, 12] },
    values: { "10": 1000, "11": 990, "12": 980, "30": 400 },
  });
}

function node(partial: Partial<NodeInfo>): NodeInfo {
  return {
    scanId: 1,
    id: 0,
    name: "x",
    path: "/x",
    kind: Kind.Dir,
    allocated: 100,
    logical: 100,
    files: 1,
    dirs: 0,
    created: null,
    modified: null,
    deletable: false,
    protected: null,
    ancestors: [],
    ...partial,
  };
}

const root = node({ id: 0, name: "/Users/x", path: "/Users/x", allocated: 2000 });
const up = [
  { id: 0, name: "/Users/x" },
  { id: 10, name: "a" },
  { id: 11, name: "b" },
  { id: 12, name: "c" },
];
const file41 = node({
  id: 41,
  name: "f41.bin",
  kind: Kind.File,
  allocated: 50,
  path: "/Users/x/a/b/c/d/e/f41.bin",
  ancestors: [...up, { id: 30, name: "d" }, { id: 40, name: "e" }],
});

describe("chain rows", () => {
  const layout = chainLayout();

  it("lists every folder from the shown one down to the item, members of a collapsed chain one by one", () => {
    const rows = chainRows(layout, root, file41)!;
    expect(rows.map((r) => r.name)).toEqual(["x", "a", "b", "c", "d", "e", "f41.bin"]);
    expect(rows.map((r) => r.current)).toEqual([true, false, false, false, false, false, false]);
    expect(rows.map((r) => r.item)).toEqual([false, false, false, false, false, false, true]);
    expect(rows.map((r) => r.isDir)).toEqual([true, true, true, true, true, true, false]);
    // The chain members share the slot of their block; a folder without a label has no size yet.
    expect(rows.map((r) => r.slot)).toEqual([0, 1, 1, 1, 3, 4, 5]);
    expect(rows.map((r) => r.size)).toEqual([2000, 1000, 990, 980, 400, null, 50]);
  });

  it("keeps the clicked folder as the item and lists every deeper member of a collapsed chain", () => {
    const a = node({ id: 10, name: "a", path: "/Users/x/a", allocated: 1000, ancestors: [{ id: 0, name: "/Users/x" }] });
    const rows = chainRows(layout, root, a)!;
    expect(rows.map((r) => r.name)).toEqual(["x", "a", "b", "c"]);
    expect(rows.map((r) => r.item)).toEqual([false, true, false, false]);
  });

  it("starts at the shown folder, and has nothing for an item outside it", () => {
    const c = node({ id: 12, name: "c", path: "/Users/x/a/b/c", ancestors: up.slice(0, 3) });
    const rows = chainRows(null, c, file41)!;
    expect(rows.map((r) => r.name)).toEqual(["c", "d", "e", "f41.bin"]);
    expect(rows[0]!.size).toBe(c.allocated);
    expect(chainRows(layout, node({ id: 99, name: "y", ancestors: [{ id: 0, name: "/Users/x" }] }), file41)).toBeNull();
  });

  it("starts the chain of small items at their folder", () => {
    expect(chainItem(layout, 8)).toBe(0);
    expect(chainItem(layout, 5)).toBe(41);
    expect(chainItem(layout, 0)).toBe(-1);
  });

  it("writes folders with a slash, the size and the share of the shown folder", () => {
    const rows = chainRows(layout, root, file41)!;
    expect(chainRowText(rows[1]!, 2000)).toEqual({ name: "a/", size: formatFigure(1000), share: "50\u2009%" });
    expect(chainRowText(rows[0]!, 2000).share).toBe("100\u2009%");
    expect(chainRowText(rows[5]!, 2000)).toEqual({ name: "e/", size: "", share: "" });
    expect(chainRowText(rows[6]!, 2000).name).toBe("f41.bin");
  });

  it("keeps the scan root as a single slash, and never doubles a slash", () => {
    const rootRow = { id: 0, name: "/", isDir: true, slot: 0, size: 10, current: true, item: false, entity: null, deletable: false };
    expect(chainRowText(rootRow, 10).name).toBe("/");
    expect(chainRowText({ ...rootRow, name: "dev/", current: false }, 10).name).toBe("dev/");
    expect(chainRowText({ ...rootRow, name: "dev", current: false }, 10).name).toBe("dev/");
  });

  it("sizes the share bar by the share of the shown folder; the shown folder is full", () => {
    const rows = chainRows(layout, root, file41)!;
    expect(rows.map((r) => chainBarShare(r, 2000))).toEqual([1, 0.5, 0.495, 0.49, 0.2, 0, 0.025]);
    expect(chainBarShare({ ...rows[1]!, size: 5000 }, 2000)).toBe(1);
    expect(chainBarShare(rows[1]!, 0)).toBe(0);
  });
});

describe("one level deeper", () => {
  const layout = chainLayout();

  it("goes to the child folder of the shown folder that holds the block", () => {
    expect(descentTo(layout, 5, null)).toEqual({ id: 12, keep: null });
    expect(descentTo(layout, 3, null)).toEqual({ id: 12, keep: null });
    expect(descentTo(layout, 1, null)).toEqual({ id: 12, keep: null });
  });

  it("does nothing for a file or small items directly in the shown folder", () => {
    expect(descentTo(layout, 7, null)).toBeNull();
    expect(descentTo(layout, 8, null)).toBeNull();
    expect(descentTo(layout, 0, null)).toBeNull();
  });

  it("keeps the selection when it lies inside the folder that opens", () => {
    expect(descentTo(layout, 5, 41)).toEqual({ id: 12, keep: 41 });
    expect(descentTo(layout, 5, 10)).toEqual({ id: 12, keep: null });
    expect(descentTo(layout, 5, 50)).toEqual({ id: 12, keep: null });
  });

  it("goes towards the selection, else towards the block under the pointer", () => {
    const base = { layout, current: root, selection: null, selectionInfo: null, hover: null };
    expect(deeperTarget(base)).toBeNull();
    expect(deeperTarget({ ...base, hover: { slot: 4, source: "map" } })).toEqual({ id: 12, keep: null });
    expect(deeperTarget({ ...base, hover: { slot: 4, source: "list" } })).toBeNull();
    expect(deeperTarget({ ...base, selection: 41, selectionInfo: file41, hover: { slot: 7, source: "map" } })).toEqual({ id: 12, keep: 41 });
  });

  it("goes by the ancestors for a selection without a block", () => {
    const c = node({ id: 12, name: "c", ancestors: up.slice(0, 3) });
    const base = { layout: null, current: c, selection: 41, selectionInfo: file41, hover: null };
    expect(deeperTarget(base)).toEqual({ id: 30, keep: 41 });
    const e = node({ id: 40, name: "e", ancestors: file41.ancestors.slice(0, -1) });
    expect(deeperTarget({ ...base, current: node({ id: 30, ancestors: up }), selection: 40, selectionInfo: e })).toEqual({ id: 40, keep: null });
    expect(deeperTarget({ ...base, current: node({ id: 40 }), selection: 41 })).toBeNull();
  });
});

/**
 * The shown folder 100 holds only a → b → c → d (101 to 103): the root slot
 * carries the chain, and the blocks of d have 100 as parent.
 *   file 110 in d, level 1
 *   dir 120 in d, level 1
 *     file 121, level 2
 *   chain rect 130 (→ 131) in d, level 1
 *     file 132, level 2
 */
function rootChainLayout() {
  const rects: WireRect[] = [
    [100, 99, 0, Kind.Dir, -1, 0, 0, 400, 200],
    [110, 100, 5, Kind.File, 1, 0, 0, 100, 200],
    [120, 100, 5, Kind.Dir, -1, 100, 0, 150, 200],
    [121, 120, 6, Kind.File, 1, 100, 0, 150, 200],
    [130, 100, 5, Kind.Dir, -1, 250, 0, 150, 200],
    [132, 130, 7, Kind.File, 1, 250, 0, 150, 200],
  ];
  return buildLayout({
    scanId: 1,
    rootId: 100,
    width: 400,
    height: 200,
    truncated: false,
    rects,
    labels: { "100": "chain", "101": "a", "102": "b", "103": "d", "120": "f1", "130": "f2", "131": "g" },
    chains: { "100": [101, 102, 103], "130": [131] },
  });
}

describe("one level deeper from a folder that holds only one folder", () => {
  const layout = rootChainLayout();
  const scan = { id: 0, name: "/Users/x" };
  const chainUp = [scan, { id: 100, name: "chain" }, { id: 101, name: "a" }, { id: 102, name: "b" }, { id: 103, name: "d" }];
  const current = node({ id: 100, name: "chain", ancestors: [scan] });
  const base = { layout, current, selection: null, selectionInfo: null, hover: null };

  it("enters the first folder below the whole chain that holds the block", () => {
    expect(descentTo(layout, 3, null)).toEqual({ id: 120, keep: null });
    expect(descentTo(layout, 3, 121)).toEqual({ id: 120, keep: 121 });
    expect(descentTo(layout, 5, null)).toEqual({ id: 131, keep: null });
    expect(deeperTarget({ ...base, hover: { slot: 5, source: "map" } })).toEqual({ id: 131, keep: null });
  });

  it("only selects a file that lies in the last member of the chain", () => {
    expect(descentTo(layout, 1, null)).toBeNull();
    const file = node({ id: 110, kind: Kind.File, ancestors: chainUp });
    expect(deeperTarget({ ...base, selection: 110, selectionInfo: file })).toBeNull();
    expect(deeperTarget({ ...base, hover: { slot: 1, source: "map" } })).toBeNull();
  });

  it("does not go into a member of the chain of the shown folder: its map is the same", () => {
    const d = node({ id: 103, name: "d", ancestors: chainUp.slice(0, -1) });
    expect(deeperTarget({ ...base, selection: 103, selectionInfo: d })).toBeNull();
    const b = node({ id: 102, name: "b", ancestors: chainUp.slice(0, -2) });
    expect(deeperTarget({ ...base, selection: 102, selectionInfo: b })).toBeNull();
  });

  it("passes by the chain for a selection without a block", () => {
    const deep = node({ id: 140, kind: Kind.File, ancestors: [...chainUp, { id: 120, name: "f1" }, { id: 141, name: "h" }] });
    expect(deeperTarget({ ...base, selection: 140, selectionInfo: deep })).toEqual({ id: 120, keep: 140 });
    const dir = node({ id: 160, kind: Kind.Dir, ancestors: chainUp });
    expect(deeperTarget({ ...base, selection: 160, selectionInfo: dir })).toEqual({ id: 160, keep: null });
  });
});

describe("up to the nearest folder whose map differs", () => {
  const scan = { id: 0, name: "/Users/x" };
  /** scan root 0 holds 1 and a file; 1 holds only 2; 2 holds only 3; 3 holds files and folder 4. */
  const infos = new Map<number, NodeInfo>([
    [0, node({ id: 0, files: 31, dirs: 4 })],
    [1, node({ id: 1, files: 30, dirs: 3, ancestors: [scan] })],
    [2, node({ id: 2, files: 30, dirs: 2, ancestors: [scan, { id: 1, name: "a" }] })],
    [3, node({ id: 3, files: 30, dirs: 1, ancestors: [scan, { id: 1, name: "a" }, { id: 2, name: "b" }] })],
    [4, node({ id: 4, files: 5, dirs: 0, ancestors: [scan, { id: 1, name: "a" }, { id: 2, name: "b" }, { id: 3, name: "c" }] })],
  ]);
  const asked: number[] = [];
  const get = (id: number) => {
    asked.push(id);
    return Promise.resolve(infos.get(id)!);
  };

  it("tells a folder that holds only its child folder", () => {
    expect(sameMap(infos.get(2)!, infos.get(3)!)).toBe(true);
    expect(sameMap(infos.get(1)!, infos.get(2)!)).toBe(true);
    expect(sameMap(infos.get(3)!, infos.get(4)!)).toBe(false);
    expect(sameMap(infos.get(0)!, infos.get(1)!)).toBe(false);
    expect(sameMap(infos.get(2)!, node({ ...infos.get(3)!, kind: Kind.File }))).toBe(false);
  });

  it("goes to the parent when its map differs, with one look at it", async () => {
    asked.length = 0;
    expect(await upTarget(infos.get(4)!, get)).toBe(3);
    expect(asked).toEqual([3]);
  });

  it("passes by the folders of a chain", async () => {
    expect(await upTarget(infos.get(3)!, get)).toBe(0);
    expect(await upTarget(infos.get(2)!, get)).toBe(0);
  });

  it("stops at the scan root, and has no target there", async () => {
    asked.length = 0;
    expect(await upTarget(infos.get(1)!, get)).toBe(0);
    expect(asked).toEqual([]);
    expect(await upTarget(infos.get(0)!, get)).toBeNull();
  });

  it("goes to a chain folder that holds a file beside its child", async () => {
    const withFile = new Map(infos);
    withFile.set(2, { ...infos.get(2)!, files: 31 });
    expect(await upTarget(infos.get(3)!, (id) => Promise.resolve(withFile.get(id)!))).toBe(2);
  });
});

describe("menu placement", () => {
  const view = { width: 1000, height: 800 };
  const box = { width: 300, height: 200 };

  it("opens right of and below the point", () => {
    expect(placeMenu({ x: 100, y: 100 }, box, view)).toEqual({ left: 100, top: 100 });
  });

  it("flips to the left and up near the edges", () => {
    expect(placeMenu({ x: 900, y: 700 }, box, view)).toEqual({ left: 600, top: 500 });
  });

  it("stays inside the window when it fits on neither side", () => {
    expect(placeMenu({ x: 150, y: 100 }, { width: 300, height: 790 }, view)).toEqual({ left: 150, top: 6 });
    expect(placeMenu({ x: 500, y: 10 }, { width: 1200, height: 100 }, view).left).toBe(4);
  });
});

describe("hover tabs", () => {
  const layout = chainLayout();
  type Fit = "full" | "short" | null;
  const walk = (hover: number, shown: number[], fits: Record<number, Fit>, l = layout) => {
    const seen: number[] = [];
    const choice = chooseHoverTab(
      l,
      hover,
      (s) => shown.includes(s),
      (s) => {
        seen.push(s);
        return fits[s] ?? null;
      },
    );
    return { choice, seen };
  };

  it("walks from the folder that holds the item up to the top-level folder", () => {
    expect(walk(5, [], {}).seen).toEqual([4, 3, 1]);
    expect(walk(6, [], {}).seen).toEqual([3, 1]);
    // On the name of a folder: the folder itself.
    expect(walk(4, [], {}).seen).toEqual([4, 3, 1]);
    expect(walk(7, [], {}).choice).toBeNull();
    expect(walk(0, [], {}).choice).toBeNull();
    expect(walk(5, [], {}).choice).toBeNull();
  });

  it("stops at a folder that shows a tab and draws no hover tab", () => {
    expect(walk(5, [3], { 1: "full" })).toEqual({ choice: { slot: 3, shown: true }, seen: [4] });
    expect(walk(5, [4], { 4: "full" }).choice).toEqual({ slot: 4, shown: true });
  });

  it("takes the first folder where the whole name fits, over a shortened fit deeper", () => {
    expect(walk(5, [], { 4: "full", 3: "full" }).choice).toEqual({ slot: 4, shown: false, fit: "full" });
    expect(walk(5, [], { 4: "short", 3: "full" }).choice).toEqual({ slot: 3, shown: false, fit: "full" });
    expect(walk(5, [], { 4: "short", 3: "short" }).choice).toEqual({ slot: 4, shown: false, fit: "short" });
  });

  it("prefers a shown tab near above a shortened fit, not a far one", () => {
    expect(walk(5, [3], { 4: "short" }).choice).toEqual({ slot: 3, shown: true });
    expect(walk(5, [1], { 4: "short" }).choice).toEqual({ slot: 1, shown: true });
    // root → a → b → c → d → file: d fits short, a shows a tab 3 levels above.
    const deep = buildLayout({
      scanId: 1,
      rootId: 0,
      width: 400,
      height: 200,
      truncated: false,
      rects: [
        [0, -1, 0, Kind.Dir, -1, 0, 0, 400, 200],
        [1, 0, 1, Kind.Dir, -1, 0, 0, 400, 200],
        [2, 1, 2, Kind.Dir, -1, 0, 0, 400, 200],
        [3, 2, 3, Kind.Dir, -1, 0, 0, 400, 200],
        [4, 3, 4, Kind.Dir, -1, 0, 0, 400, 200],
        [5, 4, 5, Kind.File, 1, 0, 0, 400, 200],
      ],
      labels: {},
      chains: {},
      values: {},
    });
    expect(walk(5, [1], { 4: "short" }, deep).choice).toEqual({ slot: 4, shown: false, fit: "short" });
    expect(walk(5, [2], { 4: "short" }, deep).choice).toEqual({ slot: 2, shown: true });
  });

  it("gives the same folder for every item inside it", () => {
    const fits = { 3: "full" as const };
    expect(walk(5, [], fits).choice).toEqual(walk(6, [], fits).choice);
    expect(walk(4, [], fits).choice).toEqual(walk(6, [], fits).choice);
  });

  const width = (_font: string, s: string) => Array.from(s).length * 6;
  const spec = (names: string[], fig: string | null = "30 MB") => ({ names: names.map((name) => ({ name, tail: "" })), fig, font: "f", figFont: "g", h: 14, inset: 0 });
  const folder = { x: 100, y: 50, w: 200, h: 100 };

  it("puts the tab at the top left corner of the folder, on its border", () => {
    expect(fitHoverTab(folder, spec(["documents"]), width, [])).toEqual({
      text: "documents",
      box: { x: 100, y: 50, w: 9 * 6 + 11 + 5 * 6 + 7, h: 14 },
      fit: "full",
    });
    expect(fitHoverTab(folder, { ...spec(["documents"]), h: 16, inset: 1 }, width, [])?.box).toMatchObject({ x: 101, y: 51 });
    expect(fitHoverTab(folder, spec(["a", "b", "c"]), width, [])?.text).toBe("a / b / c");
  });

  it("needs room: 60 % of the width and 35 % of the height", () => {
    // 20 characters, 120 px, with the size 168 px: the whole name needs a folder of 280 px.
    const name = ["abcdefghijklmnopqrst"];
    expect(fitHoverTab({ ...folder, w: 280 }, spec(name), width, [])?.fit).toBe("full");
    expect(fitHoverTab({ ...folder, w: 300, h: 39 }, spec(name), width, [])).toBeNull();
    expect(fitHoverTab({ ...folder, w: 300, h: 40 }, spec(name), width, [])?.fit).toBe("full");
  });

  it("shortens the name a little, never the size", () => {
    const name = ["abcdefghijklmnopqrst"];
    const short = fitHoverTab({ ...folder, w: 250 }, spec(name), width, [])!;
    expect(short.fit).toBe("short");
    expect(short.text).toBe("abcdefgh…mnopqrst");
    expect(short.box.w).toBeLessThanOrEqual(150);
    expect(short.box.w).toBe(17 * 6 + 11 + 37);
    // 12 of 20 characters must stay: at 200 px only 11 would.
    expect(fitHoverTab({ ...folder, w: 200 }, spec(name), width, [])).toBeNull();
    // A name of 6 characters or less is never cut.
    expect(fitHoverTab({ ...folder, w: 130 }, spec(["abcdef"]), width, [])).toBeNull();
    // The name alone would fit, but the size is never dropped.
    expect(fitHoverTab({ ...folder, w: 100 }, spec(["abcdef"], "123.4 GB"), width, [])).toBeNull();
    expect(fitHoverTab({ ...folder, w: 140 }, spec(["abcdef"], "1 GB"), width, [])?.fit).toBe("full");
    // No size known: no hover tab.
    expect(fitHoverTab({ ...folder, w: 400 }, spec(["abcdef"], null), width, [])).toBeNull();
  });

  it("keeps whole names of a chain when that cuts little enough", () => {
    // "alpha / beta / gamma / longest": 30 characters, 18 must stay; the size takes 31 px.
    const names = ["alpha", "beta", "gamma", "longest"];
    expect(fitHoverTab({ ...folder, w: 400 }, spec(names, "1 GB"), width, [])?.text).toBe(names.join(" / "));
    expect(fitHoverTab({ ...folder, w: 280 }, spec(names, "1 GB"), width, [])).toMatchObject({ text: "alpha / … / longest", fit: "short" });
    // Shorter: "alpha / …" keeps too little, a middle cut too.
    expect(fitHoverTab({ ...folder, w: 250 }, spec(names, "1 GB"), width, [])).toBeNull();
  });

  it("covers no label of the map", () => {
    const docs = spec(["documents"]);
    expect(fitHoverTab(folder, docs, width, [{ x: 150, y: 55, w: 60, h: 14 }])).toBeNull();
    expect(fitHoverTab(folder, docs, width, [{ x: 100, y: 64, w: 60, h: 14 }])?.fit).toBe("full");
  });

  it("gives at most one hover tab, and keeps the shown tab of the folder the veil keeps clear", () => {
    const fonts = { tab1: "t1", tab2: "t2", fig: "fig" };
    const one = { sx: 1, sy: 1 };
    // Folder d (slot 3) has room; e (4) is 100 px high with its own size: a tab on d's corner.
    const tabs = overlayTabs(layout, 5, one, new Map(), [], fonts, width);
    expect(tabs.filter((t) => !t.shown)).toHaveLength(1);
    const tab: TabLabel = { type: "tab", slot: 3, level: 2, text: "d", font: "t2", fig: null, figFont: "fig", box: { x: 100, y: 0, w: 30, h: 14 } };
    const shown = overlayTabs(layout, 5, one, new Map([[3, tab]]), [], fonts, width);
    expect(shown.map((t) => [t.slot, t.shown])).toEqual([[3, true]]);
    // Each slot inside the chosen folder gives the same tabs.
    expect(overlayTabs(layout, 6, one, new Map(), [], fonts, width)).toEqual(tabs);
    expect(tabs[0]).toMatchObject({ slot: 3, box: { x: 100, y: 0 }, text: "d" });
  });

  it("finds the boxes of the labels on a stretched surface", () => {
    const tab: TabLabel = { type: "tab", slot: 3, level: 2, text: "d", font: "", fig: null, figFont: "", box: { x: 10, y: 20, w: 30, h: 14 } };
    const boxes = labelBoxes([tab], { sx: 2, sy: 1.5 });
    expect(boxes[0]).toEqual({ slot: 3, type: "tab", box: { x: 20, y: 30, w: 30, h: 14 }, full: false });
  });

  it("cuts a long name in the middle", () => {
    const width = (s: string) => s.length;
    expect(middleElide("node_modules", 20, width)).toBe("node_modules");
    const cut = middleElide("node_modules", 7, width);
    expect(cut).toBe("nod…les");
    expect(middleElide("abcdef", 1, width)).toBe("a…f");
  });
});

describe("hover under a still pointer", () => {
  const before = { ...initialState("light"), layout: chainLayout() };
  const after = { ...before, layout: chainLayout(), hover: null };
  const p = { x: 120, y: 80 };

  it("hovers again at the last pointer when a new layout lands", () => {
    expect(rehoverPoint(after, before, p)).toEqual(p);
  });

  it("does nothing without a pointer over the map, or with the same layout", () => {
    expect(rehoverPoint(after, before, null)).toBeNull();
    expect(rehoverPoint({ ...before, selection: 3 }, before, p)).toBeNull();
    expect(rehoverPoint({ ...after, layout: null }, before, p)).toBeNull();
  });

  it("does nothing while a menu or the command box is open, or a list row holds the hover", () => {
    const menu = { kind: "chain" as const, key: 1, itemId: 41, info: null, rows: [], hot: 0, x: 0, y: 0 };
    expect(rehoverPoint({ ...after, menu }, before, p)).toBeNull();
    expect(rehoverPoint({ ...after, commandsOpen: true }, before, p)).toBeNull();
    const deletion = { phase: "asking" as const, name: "d", path: "/d", progress: null, message: null };
    expect(rehoverPoint({ ...after, deletion }, before, p)).toBeNull();
    expect(rehoverPoint({ ...after, deletion: { ...deletion, phase: "done" as const } }, before, p)).toEqual(p);
    expect(rehoverPoint({ ...after, hover: { id: 50, slot: 7, source: "list", pointer: null } }, before, p)).toBeNull();
  });
});

describe("map marks with the chain menu", () => {
  it("outlines the hot row of the chain menu in place of the hover", () => {
    const layout = chainLayout();
    const rows = chainRows(layout, root, file41)!;
    const s = { ...initialState("light"), layout, hover: { id: 50, slot: 7, source: "map" as const, pointer: null } };
    expect(highlightFor(s).hover).toBe(7);
    const menu = { kind: "chain" as const, key: 1, itemId: 41, info: null, rows, hot: 4, x: 0, y: 0 };
    expect(highlightFor({ ...s, menu }).hover).toBe(3);
    expect(highlightFor({ ...s, menu: { ...menu, hot: 0 } }).hover).toBe(7);
  });
});

describe("keys for deeper and up", () => {
  const key = (k: string, mods: Partial<KeyboardEvent> = {}) =>
    keyAction({ key: k, code: "", altKey: false, metaKey: false, ctrlKey: false, shiftKey: false, ...mods } as KeyboardEvent, true);

  it("maps Right to deeper and Left to up, without modifiers only", () => {
    expect(key("ArrowRight")).toBe("deeper");
    expect(key("ArrowLeft")).toBe("up");
    expect(key("ArrowLeft", { altKey: true })).toBeNull();
    expect(key("ArrowLeft", { metaKey: true })).toBeNull();
    expect(key("ArrowRight", { shiftKey: true })).toBeNull();
    expect(key("ArrowUp")).toBe("widen");
    expect(key("ArrowDown")).toBe("narrow");
    expect(key("ArrowUp", { shiftKey: true })).toBeNull();
    expect(key("ArrowDown", { shiftKey: true })).toBeNull();
  });

  it("labels the key", () => {
    expect(shortcutLabel("deeper", true)).toBe("→");
    expect(shortcutLabel("deeper", false)).toBe("Right");
  });
});

describe("Controller: chain menu and descent", () => {
  beforeEach(() => vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] }));
  afterEach(() => vi.useRealTimers());

  async function ready() {
    const { server, api } = makeServer({ tree: { nodes: 1500, seed: 5 } });
    const store = createStore(initialState("light"));
    let hash = "";
    const history: HashHistory = { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
    const controller = new Controller(api, store, history, DEFAULT_TIMING);
    controller.resize(1000, 700, 1);
    await controller.start();
    server.finishScan();
    await controller.poll();
    return { server, store, controller };
  }

  /** The deepest file block on the map. */
  function deepFile(store: ReturnType<typeof createStore<ReturnType<typeof initialState>>>) {
    const layout = store.get().layout!;
    let best = -1;
    for (let s = 1; s < layout.count; s++) {
      if (layout.kind[s] === Kind.File && (best < 0 || layout.level[s]! > layout.level[best]!)) best = s;
    }
    return best;
  }

  it("opens the chain of a deep block, fills the sizes and enters a middle folder with the item kept selected", async () => {
    const { store, controller } = await ready();
    const slot = deepFile(store);
    const layout = store.get().layout!;
    expect(layout.level[slot]).toBeGreaterThanOrEqual(3);
    await controller.openChainMenu(chainItem(layout, slot), 10, 10);
    const menu = store.get().menu;
    expect(menu?.kind).toBe("chain");
    if (menu?.kind !== "chain") return;
    expect(menu.rows[0]!.current).toBe(true);
    expect(menu.rows.at(-1)!.id).toBe(layout.id[slot]);
    expect(menu.hot).toBe(menu.rows.length - 1);
    expect(menu.rows.every((r) => r.size !== null)).toBe(true);
    const middle = Math.floor(menu.rows.length / 2);
    const target = menu.rows[middle]!;
    await controller.chooseChainRow(middle);
    expect(store.get().menu).toBeNull();
    expect(store.get().current?.id).toBe(target.id);
    expect(store.get().selection).toBe(layout.id[slot]);
  });

  it("does nothing on the row of the shown folder; selects the item file", async () => {
    const { store, controller } = await ready();
    const slot = deepFile(store);
    const layout = store.get().layout!;
    await controller.openChainMenu(layout.id[slot]!, 10, 10);
    await controller.chooseChainRow(0);
    expect(store.get().menu?.kind).toBe("chain");
    const last = (store.get().menu as { rows: unknown[] }).rows.length - 1;
    await controller.chooseChainRow(last);
    expect(store.get().menu).toBeNull();
    expect(store.get().current?.id).toBe(0);
    expect(store.get().selection).toBe(layout.id[slot]);
  });

  it("selects a row and keeps the menu open; the row of the shown folder selects nothing", async () => {
    const { store, controller } = await ready();
    const slot = deepFile(store);
    await controller.openChainMenu(store.get().layout!.id[slot]!, 10, 10);
    const rows = (store.get().menu as { rows: ChainRow[] }).rows;
    const middle = Math.floor(rows.length / 2);
    controller.selectChainRow(middle);
    expect(store.get().selection).toBe(rows[middle]!.id);
    expect(store.get().menu).toMatchObject({ kind: "chain", hot: middle });
    controller.selectChainRow(0);
    expect(store.get().selection).toBeNull();
    expect(store.get().current?.id).toBe(0);
  });

  it("knows for every row whether the server may delete it", async () => {
    const { store, controller } = await ready();
    const slot = deepFile(store);
    await controller.openChainMenu(store.get().layout!.id[slot]!, 10, 10);
    for (let i = 0; i < 5; i++) await Promise.resolve();
    const rows = (store.get().menu as { rows: ChainRow[] }).rows;
    expect(rows.every((r) => r.deletable !== null)).toBe(true);
  });

  it("Delete of a row selects it and starts the same delete as the place block, with the id of the row", async () => {
    const { store, controller } = await ready();
    const slot = deepFile(store);
    await controller.openChainMenu(store.get().layout!.id[slot]!, 10, 10);
    const rows = (store.get().menu as { rows: ChainRow[] }).rows;
    const calls: unknown[][] = [];
    controller.itemDelete.start = (...args: unknown[]) => (calls.push(args), Promise.resolve());
    await controller.deleteChainRow(1);
    expect(store.get().menu).toBeNull();
    expect(store.get().selection).toBe(rows[1]!.id);
    await controller.openChainMenu(rows.at(-1)!.id, 10, 10);
    await controller.deleteChainRow(0);
    expect(store.get().selection).toBeNull();
    expect(calls).toEqual([[rows[1]!.id], [rows[0]!.id]]);
  });

  it("goes one level deeper per double click, keeping the selected item, until the item is in view", async () => {
    const { store, controller } = await ready();
    const slot = deepFile(store);
    const id = store.get().layout!.id[slot]!;
    controller.select(id);
    const seen: number[] = [];
    for (let i = 0; i < 10; i++) {
      const layout = store.get().layout!;
      const s = layout.slotOf.get(id)!;
      const before = store.get().current!.id;
      await controller.descend(s, -1);
      if (store.get().current!.id === before) break;
      seen.push(store.get().current!.id);
      expect(store.get().selection).toBe(id);
    }
    expect(seen.length).toBeGreaterThanOrEqual(2);
    const layout = store.get().layout!;
    expect(layout.parent[layout.slotOf.get(id)!]).toBe(0);
  });

  it("keeps the selection on the first click after a change of folder; a repeat click clears it", async () => {
    const { store, controller } = await ready();
    const slot = deepFile(store);
    const id = store.get().layout!.id[slot]!;
    controller.clickSlot(slot);
    expect(store.get().selection).toBe(id);
    await controller.descend(slot, -1);
    const layout = store.get().layout!;
    const s = layout.slotOf.get(id)!;
    controller.clickSlot(s);
    expect(store.get().selection).toBe(id);
    controller.clickSlot(s);
    expect(store.get().selection).toBeNull();
  });

  it("goes deeper with the key towards the selection, and up again", async () => {
    const { store, controller } = await ready();
    const slot = deepFile(store);
    const id = store.get().layout!.id[slot]!;
    controller.select(id);
    await flushSelect();
    await controller.deeper();
    const first = store.get().current!.id;
    expect(first).not.toBe(0);
    expect(store.get().selection).toBe(id);
    await controller.goUp();
    expect(store.get().current!.id).toBe(0);
  });

  it("goes up past the folders of a chain; the parent row of the index stops at each", async () => {
    const { server, api } = makeServer({ tree: { nodes: 1500, seed: 5, chainShare: 0.5 } });
    const store = createStore(initialState("light"));
    let hash = "";
    const history: HashHistory = { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
    const controller = new Controller(api, store, history, DEFAULT_TIMING);
    controller.resize(1000, 700, 1);
    await controller.start();
    server.finishScan();
    await controller.poll();
    const tree = server.currentTree!;
    type N = (typeof tree)["root"];
    const only = (n: N) => n.children.length === 1 && n.children[0]!.kind === Kind.Dir;
    // The deepest member of a chain that starts below the scan root.
    const find = (n: N): N | null => {
      if (n.parent?.parent && only(n.parent) && !only(n)) return n;
      for (const c of n.children) {
        const hit = c.kind === Kind.Dir ? find(c) : null;
        if (hit) return hit;
      }
      return null;
    };
    const end = find(tree.root)!;
    expect(end).not.toBeNull();
    let stop = end.parent!;
    while (stop.parent && only(stop)) stop = stop.parent;
    await controller.navigateTo(end.id);
    await controller.goUp();
    expect(store.get().current!.id).toBe(stop.id);
    await controller.navigateTo(end.id);
    await controller.goToParent();
    expect(store.get().current!.id).toBe(end.parent!.id);
    // The parent shows the same map: its root slot carries the chain down to the folder.
    expect(store.get().layout!.chains.get(end.parent!.id)?.at(-1)).toBe(end.id);
  });
});

function flushSelect() {
  return new Promise<void>((resolve) => setImmediate(resolve));
}
