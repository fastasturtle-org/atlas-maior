// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { SearchItem, SearchPage } from "../src/api/search.ts";
import { Kind, type ChildItem, type NodeInfo } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore, type Store } from "../src/state/store.ts";
import { mountCommands } from "../src/views/commands.ts";
import { buildLayout } from "../src/model/layout.ts";
import type { MapLabel } from "../src/render/labels.ts";
import { pathChars } from "../src/views/found.ts";

const flush = () => new Promise<void>((resolve) => setImmediate(resolve));

const current: NodeInfo = {
  scanId: 1,
  id: 7,
  name: "dev",
  path: "/Users/x/dev",
  kind: Kind.Dir,
  allocated: 1000,
  logical: 1000,
  files: 2,
  dirs: 1,
  created: null,
  modified: null,
  deletable: false,
  protected: null,
  ancestors: [{ id: 0, name: "/Users/x" }],
};

const children: ChildItem[] = [
  { id: 8, name: "notes", kind: Kind.Dir, allocated: 900, logical: 900, files: 1, group: -1, created: null, modified: null },
];

function found(id: number, name: string, kind: Kind = Kind.File): SearchItem {
  return { id, name, kind, parentId: 3, parentPath: "/Users/x/work/a/b/c/d/e/f/g/h/i", allocated: 1_500_000, modified: null };
}

function setup(labels?: () => readonly MapLabel[]) {
  const store: Store<AppState> = createStore<AppState>({
    ...initialState("light"),
    phase: "ready",
    current,
    children: { dirId: 7, total: 1, items: children, loading: false },
  });
  const answers: { query: string; resolve: (p: SearchPage) => void; reject: (e: unknown) => void }[] = [];
  const controller = {
    setCommandsOpen: (open: boolean) => store.update({ commandsOpen: open }),
    searchNames: (query: string) => new Promise<SearchPage>((resolve, reject) => answers.push({ query, resolve, reject })),
    goToFound: vi.fn(),
    navigateTo: vi.fn(),
    select: vi.fn(),
  };
  const root = document.createElement("div");
  document.body.append(root);
  mountCommands(root, store, controller as unknown as Controller, () => undefined, true, labels);
  store.update({ commandsOpen: true });
  const input = root.querySelector<HTMLInputElement>(".commands-input")!;
  const type = (text: string) => {
    input.value = text;
    input.dispatchEvent(new Event("input"));
  };
  const key = (k: string) => input.dispatchEvent(new KeyboardEvent("keydown", { key: k }));
  const texts = (selector: string) => [...root.querySelectorAll(selector)].map((n) => n.textContent);
  const active = () => root.querySelector("[aria-selected=true]")?.textContent ?? null;
  return { store, root, controller, answers, type, key, texts, active };
}

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
});

afterEach(() => {
  vi.useRealTimers();
  document.body.replaceChildren();
});

describe("search in the command box", () => {
  it("reflects a late preview save or forget without reopening Find", () => {
    const t = setup();
    const saved = (lastScanSaved: boolean) => t.store.update({ status: { lastScanSaved } as AppState["status"] });
    t.type("forget");
    saved(false);
    expect(t.texts(".menu-label")).not.toContain("Forget the last scan");
    saved(true);
    expect(t.texts(".menu-label")).toContain("Forget the last scan");
    saved(false);
    expect(t.texts(".menu-label")).not.toContain("Forget the last scan");
    expect(t.root.querySelector<HTMLInputElement>(".commands-input")!.value).toBe("forget");
  });

  it("resolves checkout aliases locally without hiding disk search or showing Nothing found", async () => {
    const labels = ["main", "stable"].map((project, i) => ({
      type: "tab", slot: i + 1, text: `Bazel output · ${project}`,
    })) as MapLabel[];
    const t = setup(() => labels);
    const layout = buildLayout({
      rootId: 7, scanId: 1, width: 200, height: 100, truncated: false,
      rects: [
        [7, -1, 0, Kind.Dir, -1, 0, 0, 200, 100],
        [40, 7, 1, Kind.Dir, -1, 0, 0, 100, 100],
        [41, 7, 1, Kind.Dir, -1, 100, 0, 100, 100],
      ],
      labels: { 40: "8c1e5f02b7d94a3e6f1c0b9a2d7e4f13", 41: "f3a7c19e5b2d408a6c1e9b7d3f5a2c80" },
      values: { 40: 500, 41: 500 },
    });
    t.store.update({ layout });
    t.type("bazel output");
    vi.advanceTimersByTime(120);
    expect(t.answers[0]!.query).toBe("bazel output");
    t.answers[0]!.resolve({ scanId: 1, total: 0, truncated: false, items: [] });
    await flush();
    expect(t.texts(".commands-section")).toEqual(["On this map"]);
    expect(t.texts(".commands-note")).toEqual([]);
    expect(t.texts(".menu-label")).toEqual(["Bazel output · main", "Bazel output · stable"]);
    t.key("ArrowDown");
    t.key("Enter");
    expect(t.controller.select).toHaveBeenCalledWith(41);
  });

  it("adds the section On this disk under the commands and the children", async () => {
    const t = setup();
    t.type("no");
    expect(t.texts(".commands-section")).toEqual(["Go to"]);
    vi.advanceTimersByTime(120);
    expect(t.answers.map((a) => a.query)).toEqual(["no"]);
    t.answers[0]!.resolve({ scanId: 1, total: 2, truncated: false, items: [found(11, "Notes.txt"), found(12, "piano", Kind.Dir)] });
    await flush();
    expect(t.texts(".commands-section")).toEqual(["Go to", "On this disk"]);
    expect(t.texts(".commands-found .found-name")).toEqual(["Notes.txt", "piano/"]);
    expect(t.texts(".commands-found .found-match")).toEqual(["No", "no"]);
    const main = t.root.querySelector<HTMLElement>(".found-main")!;
    expect(main.title).toBe("/Users/x/work/a/b/c/d/e/f/g/h/i/Notes.txt");
    expect(t.texts(".commands-found .found-size")).toEqual(["1.50\u2009MB", "1.50\u2009MB"]);
    expect(t.root.querySelector<HTMLElement>(".commands-empty")!.hidden).toBe(true);
  });

  it("shows nothing, not \"Nothing matches\", when the server refuses the query", async () => {
    const t = setup();
    t.type("zz");
    vi.advanceTimersByTime(120);
    t.answers[0]!.reject(new Error("bad_parameter"));
    await flush();
    expect(t.root.querySelector<HTMLElement>(".commands-empty")!.hidden).toBe(true);
    expect(t.root.querySelectorAll(".commands-found")).toHaveLength(0);
  });

  it("sends no request for a letter and a combining mark (one letter for the server)", () => {
    const t = setup();
    t.type("e\u0301");
    vi.advanceTimersByTime(1000);
    expect(t.answers).toHaveLength(0);
  });

  it("shows folders relative to the scan root and tells same-named rows apart", async () => {
    const t = setup();
    t.store.update({ status: { rootPath: "/Users/x/work" } as unknown as AppState["status"] });
    t.type("lib");
    vi.advanceTimersByTime(120);
    const at = (id: number, parentPath: string) => ({ ...found(id, "libtess", Kind.Dir), parentPath });
    t.answers[0]!.resolve({
      scanId: 1,
      total: 4,
      truncated: false,
      items: [at(1, "/Users/x/work/main/src/glu"), at(2, "/Users/x/work/stable/src/glu"), at(3, "/Users/x/work"), at(4, "/opt/other")],
    });
    await flush();
    const paths = t.texts(".found-path") as string[];
    expect(new Set(paths).size).toBe(4);
    expect(paths[2]).toBe(".");
    expect(paths[3]).toBe("/opt/other");
    expect(paths[0]).toContain("main");
    expect(paths[0]).not.toContain("/Users");
    // A folder path breaks after "/" only: a break chance follows each "/", and no rule lets a line break inside a name.
    const first = t.root.querySelector(".found-path")!;
    expect([...first.childNodes].filter((n) => n.nodeName === "WBR").length).toBe(paths[0]!.split(/(?<=\/)/).length);
    expect(first.innerHTML).toContain("/<wbr>");
    expect(t.texts(".found-main").length).toBe(4);
    expect([...t.root.querySelectorAll<HTMLElement>(".found-main")].map((n) => n.title)).toEqual([
      "/Users/x/work/main/src/glu/libtess",
      "/Users/x/work/stable/src/glu/libtess",
      "/Users/x/work/libtess",
      "/opt/other/libtess",
    ]);
  });

  it("ends a folder name with a slash and writes sizes as the index does", () => {
    const t = setup();
    const rows = [...t.root.querySelectorAll(".commands-item")];
    expect(rows.length).toBeGreaterThan(0);
    t.type("note");
    expect(t.texts(".commands-item .menu-label")).toEqual(["notes/"]);
    expect(t.texts(".commands-item .commands-detail")).toEqual(["900\u2009B"]);
  });

  it("moves through all sections with the arrow keys and runs a result with Enter", async () => {
    const t = setup();
    t.type("no");
    vi.advanceTimersByTime(120);
    const item = found(11, "Notes.txt");
    t.answers[0]!.resolve({ scanId: 4, total: 1, truncated: false, items: [item] });
    await flush();
    expect(t.active()).toContain("notes");
    t.key("ArrowDown");
    expect(t.active()).toContain("Notes.txt");
    t.key("ArrowDown");
    expect(t.active()).toContain("Notes.txt");
    t.key("ArrowUp");
    expect(t.active()).toContain("notes");
    t.key("ArrowDown");
    t.key("Enter");
    expect(t.controller.goToFound).toHaveBeenCalledWith(item, 4);
    expect(t.store.get().commandsOpen).toBe(false);
  });

  it("waits for the edited search before acting on Enter, including a slow response", async () => {
    const t = setup();
    t.type("Clip 014");
    vi.advanceTimersByTime(120);
    t.answers[0]!.resolve({ scanId: 1, total: 1, truncated: false, items: [found(14, "Clip 014.mov")] });
    await flush();
    t.type("Clip 015");
    const placeholder = t.root.querySelector<HTMLElement>(".commands-found")!;
    expect(placeholder.getAttribute("aria-disabled")).toBe("true");
    placeholder.click();
    expect(t.store.get().commandsOpen).toBe(true);
    t.key("Enter");
    vi.advanceTimersByTime(350);
    expect(t.controller.goToFound).not.toHaveBeenCalled();
    const next = found(15, "Clip 015.mov");
    t.answers[1]!.resolve({ scanId: 1, total: 1, truncated: false, items: [next] });
    await flush();
    expect(t.controller.goToFound).toHaveBeenCalledExactlyOnceWith(next, 1);
    expect(t.store.get().commandsOpen).toBe(false);
  });

  it("drops a pending Enter when the query changes, on close, or when there are no results", async () => {
    const t = setup();
    t.type("Clip 01");
    t.key("Enter");
    t.type("Clip 013");
    vi.advanceTimersByTime(120);
    t.answers[0]!.resolve({ scanId: 1, total: 1, truncated: false, items: [found(13, "Clip 013.mov")] });
    await flush();
    t.type("Clip 014");
    t.key("Enter");
    vi.advanceTimersByTime(120);
    t.answers[1]!.resolve({ scanId: 1, total: 0, truncated: false, items: [] });
    await flush();
    expect(t.texts(".commands-note")).toEqual(["Nothing found"]);
    t.type("Clip 015");
    t.key("Enter");
    vi.advanceTimersByTime(120);
    t.store.update({ commandsOpen: false });
    t.answers[2]!.resolve({ scanId: 1, total: 1, truncated: false, items: [found(15, "Clip 015.mov")] });
    await flush();
    expect(t.controller.goToFound).not.toHaveBeenCalled();
  });

  it("keeps the active row when the answer comes", async () => {
    const t = setup();
    t.type("the");
    const first = t.active();
    t.key("ArrowDown");
    const second = t.active();
    expect(second).not.toBe(first);
    vi.advanceTimersByTime(120);
    t.answers[0]!.resolve({ scanId: 1, total: 1, truncated: false, items: [found(11, "the.mod")] });
    await flush();
    expect(t.texts(".commands-found")).toHaveLength(1);
    expect(t.active()).toBe(second);
  });

  it("says Nothing found, and and N more past the shown rows", async () => {
    const t = setup();
    t.type("zzz");
    vi.advanceTimersByTime(120);
    t.answers[0]!.resolve({ scanId: 1, total: 0, truncated: false, items: [] });
    await flush();
    expect(t.texts(".commands-section")).toEqual(["On this disk"]);
    expect(t.texts(".commands-note")).toEqual(["Nothing found"]);
    expect(t.texts("[role=option]")).toEqual([]);

    t.type("zzzz");
    vi.advanceTimersByTime(120);
    const many = Array.from({ length: 50 }, (_, i) => found(100 + i, `zzzz${i}`));
    t.answers[1]!.resolve({ scanId: 1, total: 75, truncated: true, items: many });
    await flush();
    expect(t.texts(".commands-found")).toHaveLength(50);
    expect(t.texts(".commands-note")).toEqual(["and 25 more"]);
  });

  it("shows Searching only after 200 ms, and starts empty when opened again", async () => {
    const t = setup();
    t.type("abc");
    vi.advanceTimersByTime(120 + 199);
    expect(t.texts(".commands-note")).toEqual([]);
    vi.advanceTimersByTime(1);
    expect(t.texts(".commands-note")).toEqual(["Searching…"]);
    t.store.update({ commandsOpen: false });
    t.answers[0]!.resolve({ scanId: 1, total: 1, truncated: false, items: [found(1, "abc")] });
    await flush();
    t.store.update({ commandsOpen: true });
    expect(t.texts(".commands-found")).toEqual([]);
    expect(t.texts(".commands-note")).toEqual([]);
  });

  it("fits the path to the width of the list", () => {
    expect(pathChars(0)).toBe(64);
    expect(pathChars(560)).toBe(65);
    expect(pathChars(300)).toBe(25);
    expect(pathChars(100)).toBe(16);
  });
});

describe("the folder path in a result", () => {
  it("wraps without breaking inside a name", async () => {
    const { readFileSync } = await import("node:fs");
    const css = readFileSync("src/styles/layout.css", "utf8");
    const rule = css.match(/\.found-path\.found-path-wrap \{[^}]*\}/)![0];
    expect(rule).not.toMatch(/anywhere|break-all/);
  });
});

describe("set actions in the open command box", () => {
  it("follow a set change made while the box is open", () => {
    const t = setup();
    const notes = { ...current, id: 8, name: "notes", path: "/Users/x/dev/notes", deletable: true, ancestors: [...current.ancestors, { id: 7, name: "dev" }] };
    const set = (members: number) => ({
      scanId: 1, revision: members + 1, places: members, present: members, allocated: 900 * members, files: members, kept: 0, warnings: [],
      members: members ? [{ entry: 1, path: notes.path, id: 8, isDir: true, allocated: 900, files: 1, keptAllocated: 0, changed: null, kept: [] }] : [],
    });
    t.store.update({ status: { deleteEnabled: true, scanId: 1 } as AppState["status"], selection: 8, selectionInfo: notes, deleteSet: set(0) });
    t.type("notes");
    expect(t.texts(".menu-label")).toContain("Mark notes to delete");
    t.store.update({ deleteSet: set(1) });
    expect(t.texts(".menu-label")).toContain("Unmark notes");
  });
});
