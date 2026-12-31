import { describe, expect, it } from "vitest";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import type { Place, PlaceRule } from "../src/api/rules.ts";
import { entityName, placeFolderName, saysLittle } from "../src/model/entity.ts";
import { subjectLine } from "../src/model/locator.ts";
import { initialState } from "../src/state/app-state.ts";
import { buildLayout, entityOfSlot } from "../src/model/layout.ts";
import { folderCaption } from "../src/render/labels.ts";
import { ENTITY_RULES } from "./helpers.ts";

const bazel = ENTITY_RULES[0];
const checkout = ENTITY_RULES[1];
const packages = ENTITY_RULES[2];

describe("names that say little", () => {
  it("takes hashes, ids and one or two letters as saying little", () => {
    for (const name of ["3f9a0c21d8e4b7aa", "0a1b2c3d-4e5f-6789-abcd-ef0123456789", "T", "aB3xY9zQ7wE2rT5uI8oP", ".ab", "x1"]) {
      expect(saysLittle(name), name).toBe(true);
    }
  });

  it("takes words, versions and names with a separator as saying enough", () => {
    for (const name of ["node_modules", "IntelliJIdea2026.1", "dirtree-cpp", "com.apple.Safari", "deadbeef", ".git2", "aB3xY9zQ7wE2rT5uI8o"]) {
      expect(saysLittle(name), name).toBe(false);
    }
  });
});

function caption(name: string, rule: PlaceRule): string {
  const layout = buildLayout({
    scanId: 1, rootId: 0, width: 100, height: 100, truncated: false,
    rects: [[0, -1, 0, 1, -1, 0, 0, 100, 100], [5, 0, 1, 1, -1, 0, 0, 100, 100]],
    labels: { 5: name, 6: "3f9a0c21d8e4b7aa" },
    chains: { 5: [6] },
    places: new Map([[6, rule]]),
    placesStamp: { state: "ready", revision: 1 },
  });
  return folderCaption(layout, 1);
}

describe("folder captions on collapsed chains", () => {
  it("uses the rule of a chain member only when the folder name says little", () => {
    expect(caption("3f9a0c21d8e4b7aa", bazel)).toBe("Bazel output base");
    expect(caption("_bazel_x", bazel)).toBe("_bazel_x");
    expect(caption("node_modules", { ...packages, label: "title" })).toBe("node_modules");
  });

  it("escapes hidden characters in a rule title", () => {
    expect(caption("ab", { ...bazel, title: "A\u202Eb" })).toBe("A¤b");
  });

  it("takes the first named place, including the folder itself", () => {
    const place = (name: string) => ({ name, key: name, total: 1, places: 1 });
    const layout = buildLayout({
      scanId: 1, rootId: 0, width: 100, height: 100, truncated: false,
      rects: [[0, -1, 0, 1, -1, 0, 0, 100, 100], [5, 0, 1, 1, -1, 0, 0, 50, 100], [8, 0, 1, 1, -1, 50, 0, 50, 100]],
      labels: { 5: "ab", 8: "cd" },
      chains: { 5: [6, 7], 8: [9] },
      entities: { 6: place("A\u202Eb"), 7: place("inner"), 8: place("own"), 9: place("nested") },
    });
    expect(entityOfSlot(layout, 0)).toBeUndefined();
    expect(entityOfSlot(layout, 1)?.name).toBe("A¤b");
    expect(folderCaption(layout, 1)).toBe("A¤b");
    expect(folderCaption(layout, 2)).toBe("own");
  });
});

function info(id: number, places: Place[], partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id,
    name: "a.o",
    path: "/x/a.o",
    kind: Kind.File,
    allocated: 1,
    logical: 1,
    files: 1,
    dirs: 0,
    created: null,
    modified: null,
    deletable: false,
    protected: null,
    ancestors: [{ id: 0, name: "/x" }],
    rules: { state: "ready", rule: null, inside: null, places },
    ...partial,
  };
}

function hovered(item: NodeInfo, small = false) {
  const current = info(0, [], { name: "/x", path: "/x", ancestors: [], kind: Kind.Dir });
  return subjectLine({ ...initialState("light"), current }, { info: item, mode: "hover", extra: [], small });
}

describe("entities along the hovered path", () => {
  const base: Place = { id: 11, ...bazel, allocated: 41e9, files: 9 };
  const outer: Place = { id: 21, ...packages, allocated: 20e9, files: 9 };
  const inner: Place = { id: 27, ...packages, allocated: 2e9, files: 3 };

  const inBase = [{ id: 0, name: "/x" }, { id: 10, name: "_bazel_x" }, { id: 11, name: "3f9a0c21d8e4b7aa" }];

  it("names the nearest entity above an item, with its folder and its size", () => {
    const line = hovered(info(13, [base], { ancestors: inBase }));
    expect(line.segments.at(-1)).toMatchObject({ text: "3f9a0c21d8e4b7aa", tag: { hint: "Bazel output base · 41 GB" } });
    expect(line.name.tag).toBeNull();
  });

  it("names an entity by itself", () => {
    const line = hovered(info(11, [base], { name: "3f9a0c21d8e4b7aa", ancestors: inBase.slice(0, 2) }));
    expect(line.name.tag?.text).toBe("Bazel output base");
  });

  it("uses node details for the hovered folder and map rules for the chain below it", () => {
    const current = info(0, [], { name: "/x", path: "/x", ancestors: [], kind: Kind.Dir });
    const node = info(11, [base], { name: "work", path: "/x/work", kind: Kind.Dir });
    const layout = buildLayout({
      scanId: 1, rootId: 0, width: 100, height: 100, truncated: false,
      rects: [[0, -1, 0, 1, -1, 0, 0, 100, 100], [11, 0, 1, 1, -1, 0, 0, 100, 100]],
      labels: { 11: "work", 12: "repo", 13: "apps" },
      chains: { 11: [12, 13] },
      places: new Map([[11, checkout], [12, checkout], [13, checkout]]),
      entities: {
        11: { name: "old", key: "old", total: 99e9, places: 1 },
        12: { name: "repo\u202E", key: "id", total: 22e9, places: 1 },
      },
    });
    const extra = [{ id: 12, text: "repo" }, { id: 13, text: "apps" }];
    const line = subjectLine({ ...initialState("light"), current, layout }, { info: node, mode: "hover", extra, small: false });
    expect(line.segments.at(-2)?.tag?.hint).toBe("Bazel output base · 41 GB");
    expect(line.segments.at(-1)?.tag?.hint).toBe("repo¤ · 22 GB");
    expect(line.name.tag).toEqual({ text: "Git checkout", hint: "Git checkout" });
  });

  it("names the folder of small items when it is an entity", () => {
    const line = hovered(info(11, [base], { name: "3f9a0c21d8e4b7aa", ancestors: inBase.slice(0, 2) }), true);
    expect(line.segments.at(-1)?.tag?.hint).toBe("Bazel output base · 41 GB");
    expect(line.name).toMatchObject({ text: "small items", tag: null });
  });

  it("names the place above a nested place", () => {
    const ancestors = [{ id: 0, name: "/x" }, { id: 21, name: "node_modules" }, { id: 25, name: "x" }];
    const line = hovered(info(27, [outer, inner], { name: "node_modules", ancestors }));
    expect(line.segments[1]?.tag?.hint).toBe("Packages of a Node project · 20 GB");
    expect(line.name.tag?.hint).toBe("Packages of a Node project · 2 GB");
  });

  it("names a checkout by the last part of its folder, also at the scan root, and only as text", () => {
    const home: Place = { id: 0, ...checkout, allocated: 304e9, files: 9 };
    const leaf = info(5, [home], { ancestors: [{ id: 0, name: "C:/Users/demo" }], path: "C:/Users/demo/a.o" });
    expect(placeFolderName(leaf, home.id)).toBe("demo");
    expect(hovered(leaf).segments.at(-1)).toMatchObject({ text: "demo", tag: { hint: "Git checkout · 304 GB" } });
    const app: Place = { id: 4, ...checkout, allocated: 2e9, files: 9 };
    const nested = info(5, [app], { ancestors: [{ id: 0, name: "/x" }, { id: 4, name: "a\u202Eb" }] });
    expect(placeFolderName(nested, app.id)).toBe("a¤b");
    expect(hovered(nested).segments.at(-1)).toMatchObject({ text: "a¤b", tag: { hint: "Git checkout · 2 GB" } });
  });

  it("leaves out a folder that is not on the way", () => {
    const leaf = info(13, [base]);
    expect(placeFolderName(leaf, base.id)).toBe("");
    expect(hovered(leaf).segments.every((s) => !s.tag)).toBe(true);
  });

  it("is empty without places and while the rules match", () => {
    expect(hovered(info(3, [])).name.tag).toBeNull();
    const matching = info(13, [base], { ancestors: inBase });
    matching.rules = { ...matching.rules!, state: "matching" };
    expect(hovered(matching).segments.every((s) => !s.tag)).toBe(true);
  });
});

describe("a place of an untitled rule", () => {
  const caches = { rule: "macos/app-cache", title: "App caches (per user)", untitled: true, label: "auto" } as const;

  it("keeps the folder caption even for a short name", () => {
    expect(entityName(caches)).toBe("");
    expect(caption("ab", caches)).toBe("ab");
  });

  it("shows the folder name without repeating it as a rule of the path", () => {
    const place: Place = { id: 11, ...caches, allocated: 2e9, files: 3 };
    const ancestors = [{ id: 0, name: "/x" }, { id: 10, name: "Caches" }, { id: 11, name: "com.apple.Safari" }];
    expect(hovered(info(13, [place], { ancestors })).segments.at(-1)).toMatchObject({ text: "com.apple.Safari", tag: null });
  });
});
