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
import { folderCaption } from "../src/render/labels.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { ENTITY_RULES, entityLayout } from "./helpers.ts";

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

describe("hover on a named folder", () => {
  const layout = entityLayout();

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
  it("keeps the entity on its folder and shows the hovered file name and size separately", () => {
    const s = state({ hover: { id: 13, slot: 5, source: "map", pointer: { x: 0, y: 0 } }, hoverInfo: ao });
    const line = locatorModel(s) as LocatorModel;
    expect(line.mode).toBe("hover");
    expect(line.name).toMatchObject({ text: "a.o", tag: null });
    expect(line.size).toBe(formatFigure(ao.allocated));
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
