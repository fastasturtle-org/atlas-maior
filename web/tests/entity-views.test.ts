// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import type { Place } from "../src/api/rules.ts";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import { formatFigure } from "../src/format/format.ts";
import { glowFolder } from "../src/model/regions.ts";
import { chainRows } from "../src/model/chain.ts";
import { locatorModel, type LocatorModel } from "../src/model/locator.ts";
import { createStore } from "../src/state/store.ts";
import { mountLocator } from "../src/views/locator.ts";
import { chooseHoverTab, fitHoverTab, overlayTabs } from "../src/render/hovertabs.ts";
import { labelFonts, placeLabels, folderCaption, type TabLabel } from "../src/render/labels.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { tooltipModel } from "../src/views/tooltip.ts";
import { ENTITY_RULES, entityLayout } from "./helpers.ts";

const fonts = { serif: "serif", sans: "sans" };
const measure = (font: string, text: string) => [...text].length * Number.parseFloat(/(\d+(?:\.\d+)?)px/.exec(font)![1]!) * 0.55;

const [bazel, checkout, packages] = ENTITY_RULES;

function info(id: number, name: string, ancestors: { id: number; name: string }[], places: Place[], partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id,
    name,
    path: ["", ...ancestors.slice(1).map((a) => a.name), name].join("/").replace(/^/, "/x"),
    kind: Kind.File,
    allocated: 30e9,
    logical: 30e9,
    files: 1,
    dirs: 0,
    created: null,
    modified: null,
    deletable: false,
    protected: null,
    ancestors,
    rules: { state: "ready", rule: null, inside: null, places },
    ...partial,
  };
}

const root = info(0, "/x", [], [], { kind: Kind.Dir, allocated: 100e9 });
const base: Place = { id: 11, ...bazel, allocated: 41e9, files: 9 };
const app: Place = { id: 20, ...checkout, allocated: 30e9, files: 9 };
const nm: Place = { id: 21, ...packages, allocated: 20e9, files: 9 };
const ao = info(13, "a.o", [{ id: 0, name: "/x" }, { id: 10, name: "_bazel_x" }, { id: 11, name: "3f9a0c21d8e4b7aa" }, { id: 12, name: "execroot" }], [base]);
const ajs = info(23, "a.js", [{ id: 0, name: "/x" }, { id: 20, name: "app" }, { id: 21, name: "node_modules" }, { id: 22, name: "x" }], [app, nm]);

const state = (patch: Partial<AppState>): AppState => ({ ...initialState("light"), current: root, layout: entityLayout(), ...patch });

describe("map tabs of entities", () => {
  it("names a hash-named place by its entity, with its size", () => {
    const layout = entityLayout();
    expect(folderCaption(layout, 2)).toBe("Bazel output base");
    expect(formatFigure(layout.values.get(layout.id[2]!)!)).toBe(formatFigure(41e9));
    expect(folderCaption(layout, 8)).toBe("node_modules");
  });

  it("keeps folder names on a map without places", () => {
    expect(folderCaption(entityLayout(false), 2)).toBe("3f9a0c21d8e4b7aa");
  });
});

describe("hover tab of the nearest entity", () => {
  const layout = entityLayout();
  const walk = (hover: number, shown: number[], fits: Record<number, "full" | "short" | null>, entity: number) =>
    chooseHoverTab(layout, hover, (s) => shown.includes(s), (s) => fits[s] ?? null, entity);

  it("takes the entity above a shown tab", () => {
    expect(walk(13, [12], { 7: "full" }, 7)).toEqual({ slot: 7, shown: false, fit: "full" });
    expect(walk(13, [12], { 7: "short" }, 7)).toEqual({ slot: 7, shown: false, fit: "short" });
    expect(walk(13, [7, 12], {}, 7)).toEqual({ slot: 7, shown: true });
  });

  it("walks as before when the entity has no room", () => {
    expect(walk(13, [12], {}, 7)).toEqual({ slot: 12, shown: true });
    expect(walk(13, [12], { 7: "full" }, -1)).toEqual({ slot: 12, shown: true });
  });

  it("fits the entity text in the same limits, and cuts the folder name of a label both first", () => {
    const folder = { x: 0, y: 0, w: 80, h: 100 };
    const spec = { names: [{ name: "Bazel output base", tail: "" }], fig: "41 GB", font: "11px f", figFont: "10px g", h: 14, inset: 0 };
    expect(fitHoverTab(folder, spec, measure, [])).toBeNull();
    const both = { ...spec, names: [{ name: "DerivedData", tail: " · Xcode build data" }] };
    const wide = fitHoverTab({ ...folder, w: 400 }, both, measure, [])!;
    expect(wide.text).toBe("DerivedData · Xcode build data");
    expect(fitHoverTab({ ...folder, w: 300 }, both, measure, [])).toMatchObject({ text: "D…a · Xcode build data", fit: "short" });
  });

  it("lights the same labelled folder for its title and files even over an unlabelled inner rule", () => {
    const labelled = new Set([1, 7]);
    expect(glowFolder(layout, labelled, 1)).toBe(1);
    expect(glowFolder(layout, labelled, 5)).toBe(1);
    expect(glowFolder(layout, labelled, 6)).toBe(1);
    expect(glowFolder(layout, labelled, 10)).toBe(7);
    expect(glowFolder(layout, new Set([1, 2]), 5)).toBe(2);
    expect(glowFolder(layout, labelled, -1)).toBe(-1);
  });
});

describe("an item inside an entity under the pointer", () => {
  it("has the entity on its folder in the path line, and only the name and the size in the tooltip", () => {
    const s = state({ hover: { id: 13, slot: 5, source: "map", pointer: { x: 0, y: 0 } }, hoverInfo: ao });
    expect(Object.keys(tooltipModel(s)!)).toEqual(["title", "size"]);
    expect(tooltipModel(s)!.title).toBe("a.o");
    const line = locatorModel(s) as LocatorModel;
    expect(line.mode).toBe("hover");
    expect(line.segments.some((seg) => seg.tag?.text === "Bazel output base")).toBe(true);
  });
});

describe("entities in the locator", () => {
  it("tags each folder that is a place, with a hint of its size", () => {
    const m = locatorModel(state({ selection: 23, selectionInfo: ajs })) as LocatorModel;
    const tags = m.segments.map((s) => s.tag?.text ?? null);
    expect(tags).toEqual([null, "Git checkout", "Packages of a Node project", null]);
    expect(m.segments[2]!.tag!.hint).toBe("Packages of a Node project · 20 GB");
    expect(m.name.tag).toBeNull();
  });

  it("gives a place of an untitled rule no tag: its folder name is its name", () => {
    const plain = { ...ajs, rules: { ...ajs.rules!, places: ajs.rules!.places.map((p) => (p.id === 21 ? { ...p, untitled: true } : p)) } };
    const m = locatorModel(state({ selection: 23, selectionInfo: plain })) as LocatorModel;
    expect(m.segments.map((s) => s.tag?.text ?? null)).toEqual([null, "Git checkout", null, null]);
  });

  it("sets each folder that is a place apart by weight in the line, with its rule in the hint and no tag text", () => {
    const store = createStore(state({ selection: 23, selectionInfo: ajs }));
    const nav = document.createElement("nav");
    mountLocator(nav, store, { navigateTo: async () => undefined } as never);
    const named = [...nav.querySelectorAll<HTMLElement>(".loc-seg.is-named")];
    expect(named.map((e) => e.textContent)).toEqual([ajs.ancestors[1]!.name, ajs.ancestors[2]!.name]);
    expect(named[0]!.title).toContain("Git checkout");
    expect(nav.textContent).not.toContain("Git checkout");
  });
});

describe("entities in the chain menu", () => {
  it("names each row of a place by its entity", () => {
    const rows = chainRows(entityLayout(), root, ajs)!;
    expect(rows.map((r) => [r.name, r.entity])).toEqual([
      ["x", null],
      ["app", "Git checkout"],
      ["node_modules", "Packages of a Node project"],
      ["x", null],
      ["a.js", null],
    ]);
  });
});
