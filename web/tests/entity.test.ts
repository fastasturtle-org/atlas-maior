import { describe, expect, it } from "vitest";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import type { Place } from "../src/api/rules.ts";
import { clearSlot } from "../src/hit/focus.ts";
import { entityLine, entityName, entitySlot, saysLittle, tabName } from "../src/model/entity.ts";
import { buildLayout, chainNames } from "../src/model/layout.ts";
import { ENTITY_RULES, entityLayout } from "./helpers.ts";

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

describe("tab text by the label of the rule", () => {
  it("auto: the entity name only for a name that says little", () => {
    expect(tabName("3f9a0c21d8e4b7aa", bazel)).toEqual({ name: "Bazel output base", tail: "" });
    expect(tabName("node_modules", packages)).toEqual({ name: "node_modules", tail: "" });
  });

  it("name, title and both", () => {
    expect(tabName("a1", checkout)).toEqual({ name: "a1", tail: "" });
    expect(tabName("node_modules", { ...packages, label: "title" })).toEqual({ name: "Packages of a Node project", tail: "" });
    expect(tabName("DerivedData", { ...packages, title: "Xcode build data", label: "both" })).toEqual({ name: "DerivedData", tail: " · Xcode build data" });
    expect(tabName("plain", undefined)).toEqual({ name: "plain", tail: "" });
  });

  it("gives the rule title only as text", () => {
    expect(tabName("ab", { ...bazel, title: "A‮b" }).name).toBe("A¤b");
  });

  it("names the places of a chain by their tab text", () => {
    const layout = buildLayout({
      scanId: 1,
      rootId: 0,
      width: 100,
      height: 100,
      truncated: false,
      rects: [[0, -1, 0, 1, -1, 0, 0, 100, 100], [5, 0, 1, 1, -1, 0, 0, 100, 100]],
      labels: { "0": "r", "5": "_bazel_x", "6": "3f9a0c21d8e4b7aa" },
      chains: { "5": [6] },
      places: { stamp: { state: "ready", revision: 1 }, ids: { "6": 0 }, rules: [bazel] },
    });
    expect(chainNames(layout, 1).map((t) => t.name)).toEqual(["_bazel_x", "Bazel output base"]);
    expect(entitySlot(layout, 1)).toBe(1);
  });
});

describe("the nearest entity of a slot", () => {
  const layout = entityLayout();

  it("is the nearest folder place at or above the slot, below the shown folder", () => {
    expect(entitySlot(layout, 5)).toBe(2); // a.o in the Bazel output base
    expect(entitySlot(layout, 2)).toBe(2);
    expect(entitySlot(layout, 10)).toBe(8); // a.js: node_modules, not the checkout
    expect(entitySlot(layout, 13)).toBe(7); // main.c: the checkout
    expect(entitySlot(layout, 3)).toBe(-1); // install.bin: no place above
    expect(entitySlot(layout, 0)).toBe(-1);
  });

  it("leaves a file place to the tooltip", () => {
    expect(entitySlot(layout, 14)).toBe(-1);
  });

  it("is none on a map without places", () => {
    expect(entitySlot(entityLayout(false), 5)).toBe(-1);
  });

  it("is the area the veil keeps clear; else the folder at level 2 as before", () => {
    expect(clearSlot(layout, 5)).toBe(2);
    expect(clearSlot(layout, 13)).toBe(7);
    expect(clearSlot(layout, 3)).toBe(1);
    expect(clearSlot(entityLayout(false), 13)).toBe(12);
    expect(clearSlot(entityLayout(false), 5)).toBe(2);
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

describe("the entity line of the tooltip", () => {
  const base: Place = { id: 11, ...bazel, allocated: 41e9, files: 9 };
  const outer: Place = { id: 21, ...packages, allocated: 20e9, files: 9 };
  const inner: Place = { id: 27, ...packages, allocated: 2e9, files: 3 };

  const inBase = [{ id: 0, name: "/x" }, { id: 10, name: "_bazel_x" }, { id: 11, name: "3f9a0c21d8e4b7aa" }];

  it("names the nearest entity above an item, with its folder and its size", () => {
    expect(entityLine(info(13, [base], { ancestors: inBase }))).toBe("in: Bazel output base · 3f9a0c21d8e4b7aa · 41 GB");
  });

  it("names an entity by itself", () => {
    expect(entityLine(info(11, [base], { name: "3f9a0c21d8e4b7aa", ancestors: inBase.slice(0, 2) }))).toBe("Bazel output base");
  });

  it("names the folder of small items when it is an entity", () => {
    expect(entityLine(info(11, [base], { name: "3f9a0c21d8e4b7aa", ancestors: inBase.slice(0, 2) }), true)).toBe(
      "in: Bazel output base · 3f9a0c21d8e4b7aa · 41 GB",
    );
  });

  it("names the place above a nested place", () => {
    const ancestors = [{ id: 0, name: "/x" }, { id: 21, name: "node_modules" }, { id: 25, name: "x" }];
    expect(entityLine(info(27, [outer, inner], { name: "node_modules", ancestors }))).toBe("in: Packages of a Node project · node_modules · 20 GB");
  });

  it("names a checkout by the last part of its folder, also at the scan root, and only as text", () => {
    const home: Place = { id: 0, ...checkout, allocated: 304e9, files: 9 };
    expect(entityLine(info(5, [home], { ancestors: [{ id: 0, name: "C:/Users/demo" }] }))).toBe("in: Git checkout · demo · 304 GB");
    const app: Place = { id: 4, ...checkout, allocated: 2e9, files: 9 };
    expect(entityLine(info(5, [app], { ancestors: [{ id: 0, name: "/x" }, { id: 4, name: "a\u202Eb" }] }))).toBe("in: Git checkout · a¤b · 2 GB");
  });

  it("leaves out a folder that is not on the way", () => {
    expect(entityLine(info(13, [base]))).toBe("in: Bazel output base · 41 GB");
  });

  it("is empty without places and while the rules match", () => {
    expect(entityLine(info(3, []))).toBe("");
    const matching = info(13, [base]);
    matching.rules = { ...matching.rules!, state: "matching" };
    expect(entityLine(matching)).toBe("");
  });
});

describe("a place of an untitled rule", () => {
  const caches = { rule: "macos/app-cache", title: "App caches (per user)", untitled: true, label: "auto" } as const;

  it("has no entity name: its tab is its folder name, even a name that says little", () => {
    expect(entityName(caches)).toBe("");
    expect(tabName("0a1b2c3d-4e5f-6789-abcd-ef0123456789", caches)).toEqual({ name: "0a1b2c3d-4e5f-6789-abcd-ef0123456789", tail: "" });
  });

  it("is named by its folder in the entity line", () => {
    const place: Place = { id: 11, ...caches, allocated: 2e9, files: 3 };
    const ancestors = [{ id: 0, name: "/x" }, { id: 10, name: "Caches" }, { id: 11, name: "com.apple.Safari" }];
    expect(entityLine(info(13, [place], { ancestors }))).toBe("in: com.apple.Safari · 2 GB");
  });
});
