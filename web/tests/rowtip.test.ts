// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { Kind, type ChildItem, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import { keyTarget } from "../src/model/keytarget.ts";
import { initialState, type AppState, type Hover } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountChildList } from "../src/views/childlist.ts";
import { hoverKeyHints } from "../src/views/keyhints.ts";
import { placeRowTip, rowTipModel } from "../src/views/rowtip.ts";
import { mountTooltip, tipHover } from "../src/views/tooltip.ts";
import { entityLayout } from "./helpers.ts";

const root = { scanId: 1, id: 0, name: "/Users/x", path: "/Users/x", kind: Kind.Dir, allocated: 100e9, logical: 100e9, files: 900, dirs: 40, created: null, modified: null, deletable: false, protected: null, ancestors: [] } as NodeInfo;
const node = (id: number, name: string, kind: Kind = Kind.Dir): NodeInfo => ({ ...root, id, name, path: `/Users/x/${name}`, kind, allocated: 30e9, deletable: true, ancestors: [{ id: 0, name: "/Users/x" }] });
const item = (id: number, name: string, kind: Kind = Kind.Dir, files = 1204): ChildItem => ({ id, name, kind, allocated: 30e9, logical: 29e9, files, group: -1, created: null, modified: null });
const items = [item(10, "_bazel_x"), item(20, "app"), item(30, "Docker.raw", Kind.File, 1)];
const row = (id: number): Hover => ({ id, slot: -1, source: "list", pointer: null, row: true });
const status = { deleteEnabled: true, state: "ready" } as ScanStatus;
const set = { scanId: 1, revision: 1, places: 0, present: 0, allocated: 0, files: 0, kept: 0, members: [], warnings: [] } as never;
const at = (patch: Partial<AppState> = {}): AppState => ({
  ...initialState("light"),
  phase: "ready",
  status,
  deleteSet: set,
  current: root,
  layout: entityLayout(),
  children: { dirId: 0, total: items.length, items, loading: false },
  ...patch,
});

describe("rowTipModel", () => {
  it("has the whole name, the size with the files, and the name of the recognized folder", () => {
    expect(rowTipModel(at({ hover: row(20), hoverInfo: node(20, "app") }))).toEqual({
      id: 20,
      title: "app/",
      size: "30.0 GB · 1,204 files",
      rule: { title: "Git checkout" },
    });
    expect(rowTipModel(at({ hover: row(30), hoverInfo: node(30, "Docker.raw", Kind.File) }))).toMatchObject({ title: "Docker.raw", size: "30.0 GB · 29 GB file size", rule: { title: "Docker disk image" } });
    expect(rowTipModel(at({ hover: row(10), hoverInfo: node(10, "_bazel_x") }))!.rule).toBeNull();
  });

  it("waits for the details of the row, and is not for the path line or another list", () => {
    expect(rowTipModel(at({ hover: row(20), hoverInfo: null }))).toBeNull();
    expect(rowTipModel(at({ hover: row(20), hoverInfo: node(10, "_bazel_x") }))).toBeNull();
    expect(rowTipModel(at({ hover: { ...row(20), row: false }, hoverInfo: node(20, "app") }))).toBeNull();
    expect(rowTipModel(at({ hover: { id: 20, slot: 7, source: "map", pointer: { x: 1, y: 1 } }, hoverInfo: node(20, "app") }))).toBeNull();
  });
});

describe("tipHover", () => {
  it("is a block of the map or a row of the folder list under a mouse", () => {
    expect(tipHover({ hover: { id: 20, slot: 7, source: "map", pointer: { x: 1, y: 1 } } })).toBe(true);
    expect(tipHover({ hover: row(20) })).toBe(true);
    expect(tipHover({ hover: row(20) }, true)).toBe(false);
    expect(tipHover({ hover: { ...row(20), row: false } })).toBe(false);
    expect(tipHover({ hover: null })).toBe(false);
  });
});

describe("placeRowTip", () => {
  const view = { x: 0, y: 0, width: 1280, height: 800 };
  const panel = { x: 900, y: 52, width: 380, height: 700 };
  const box = { width: 300, height: 60 };

  it("goes left of the side panel, level with the row, so it covers neither the row nor its signs", () => {
    const r = placeRowTip({ x: 910, y: 400, width: 360, height: 26 }, panel, box, view);
    expect(r).toEqual({ left: 592, top: 383, side: "left" });
    expect(r.left + box.width).toBeLessThan(panel.x);
  });

  it("stays inside the window at the top and the bottom", () => {
    expect(placeRowTip({ x: 910, y: 0, width: 360, height: 26 }, panel, box, view).top).toBe(4);
    expect(placeRowTip({ x: 910, y: 790, width: 360, height: 26 }, panel, box, view).top).toBe(736);
  });

  it("goes above the row in a bottom sheet, else below it, never off the window", () => {
    const phone = { x: 0, y: 0, width: 390, height: 844 };
    const sheet = { x: 0, y: 400, width: 390, height: 444 };
    const above = placeRowTip({ x: 0, y: 500, width: 390, height: 44 }, sheet, { width: 382, height: 60 }, phone);
    expect(above).toEqual({ left: 4, top: 432, side: "above" });
    const below = placeRowTip({ x: 0, y: 30, width: 390, height: 44 }, sheet, { width: 382, height: 60 }, phone);
    expect(below).toEqual({ left: 4, top: 82, side: "below" });
  });
});

describe("keys on a hovered row", () => {
  it("act on the row with its details, and the keys line says so", () => {
    const state = at({ hover: row(20), hoverInfo: node(20, "app") });
    expect(keyTarget(state)).toMatchObject({ id: 20, from: "pointer", info: { id: 20 } });
    expect(hoverKeyHints(state, true, () => null).map((k) => `${k.key} ${k.word}`)).toEqual(["M mark", "⌘⌫ delete"]);
    expect(hoverKeyHints({ ...state, selection: 10 }, true, () => null)).toEqual([]);
    expect(hoverKeyHints({ ...state, status: { ...status, deleteEnabled: false } }, true, () => null)).toEqual([]);
  });
});

describe("tooltip of a row", () => {
  afterEach(() => {
    vi.useRealTimers();
    document.body.replaceChildren();
  });

  function page(patch: Partial<AppState> = {}) {
    vi.useFakeTimers();
    const store = createStore(at(patch));
    const tip = document.createElement("div");
    tip.hidden = true;
    document.body.append(tip);
    const anchors: number[] = [];
    mountTooltip(tip, store, 300, undefined, () => [], { keys: (s) => hoverKeyHints(s, true, () => null), onChange: () => undefined }, undefined, (id) => {
      anchors.push(id);
      return { row: { x: 910, y: 100 + id, width: 360, height: 26 }, panel: { x: 900, y: 52, width: 380, height: 700 } };
    });
    return { store, tip, anchors };
  }
  const parts = (tip: HTMLElement) => [...tip.children].filter((c) => !(c as HTMLElement).hidden).map((c) => c.className);

  it("shows after the delay of the map with the rule and the keys, and swaps in place between rows", () => {
    const { store, tip, anchors } = page();
    store.update({ hover: row(20), hoverInfo: node(20, "app") });
    vi.advanceTimersByTime(299);
    expect(tip.hidden).toBe(true);
    vi.advanceTimersByTime(1);
    expect(tip.hidden).toBe(false);
    expect(parts(tip)).toEqual(["tip-title", "tip-size", "tip-rule", "tip-hint"]);
    expect(tip.querySelector(".tip-rule")!.textContent).toBe("Git checkout");
    expect(tip.classList.contains("is-row")).toBe(true);
    // The next row: no hide, no new delay; it keeps the row it shows until the details come.
    store.update({ hover: row(10), hoverInfo: null });
    expect(tip.hidden).toBe(false);
    expect(tip.querySelector(".tip-title")!.textContent).toBe("app/");
    store.update({ hoverInfo: node(10, "_bazel_x") });
    expect(tip.hidden).toBe(false);
    expect(tip.querySelector(".tip-title")!.textContent).toBe("_bazel_x/");
    expect(parts(tip)).toEqual(["tip-title", "tip-size", "tip-hint"]);
    expect(anchors.at(-1)).toBe(10);
    // Off the list: it goes after the grace.
    store.update({ hover: null, hoverInfo: null });
    expect(tip.hidden).toBe(false);
    vi.advanceTimersByTime(100);
    expect(tip.hidden).toBe(true);
  });

  it("updates the keys of a stationary hover during a removal in another tab", () => {
    const { store, tip } = page();
    store.update({ hover: row(20), hoverInfo: node(20, "app") });
    vi.advanceTimersByTime(300);
    expect(parts(tip)).toContain("tip-hint");
    store.update({ status: { ...status, setDeleteState: "removing" } });
    expect(parts(tip)).not.toContain("tip-hint");
    store.update({ status: { ...status, setDeleteState: "done" } });
    expect(parts(tip)).toContain("tip-hint");
  });

  it("shows no empty label for an untitled rule", () => {
    const layout = entityLayout();
    const { store, tip } = page({ layout: { ...layout, placeRules: layout.placeRules.map((r) => ({ ...r, untitled: true })) } });
    store.update({ hover: row(20), hoverInfo: node(20, "app") });
    vi.advanceTimersByTime(300);
    expect(tip.querySelector(".tip-rule")!.textContent).toBe("");
    expect(tip.querySelector(".tip-rule-title")).toBeNull();
  });

  it("has no keys line with a selection, and none for the path line", () => {
    const { store, tip } = page({ selection: 30 });
    store.update({ hover: row(20), hoverInfo: node(20, "app") });
    vi.advanceTimersByTime(300);
    expect(parts(tip)).toEqual(["tip-title", "tip-size", "tip-rule"]);
    store.update({ hover: { ...row(20), row: false }, hoverInfo: null });
    vi.advanceTimersByTime(300);
    expect(tip.hidden).toBe(true);
  });

  it("does not show after a touch", () => {
    const { store, tip } = page();
    window.dispatchEvent(new PointerEvent("pointerdown", { pointerType: "touch" }));
    store.update({ hover: row(20), hoverInfo: node(20, "app") });
    vi.advanceTimersByTime(400);
    expect(tip.hidden).toBe(true);
  });
});

describe("rows of the folder list", () => {
  afterEach(() => document.body.replaceChildren());

  it("have no native hint, a label for screen readers, and give the hover of a row", () => {
    const list = document.createElement("ol");
    document.body.append(list);
    const hovers: [number, boolean][] = [];
    let cleared = 0;
    const store = createStore(at({ current: { ...root, ancestors: [{ id: 99, name: "/Users" }] } }));
    const controller = { hoverList: (id: number, r: boolean) => hovers.push([id, r]), clearHover: () => cleared++ } as never;
    mountChildList({ title: document.createElement("h2"), summary: document.createElement("p"), list, more: document.createElement("button") }, store, controller, 200);
    const rows = [...list.querySelectorAll<HTMLElement>("li")];
    expect(rows.map((r) => r.title)).toEqual(["", "", "", ""]);
    expect(list.querySelectorAll("[title]:not([title=''])")).toHaveLength(0);
    expect(rows[0]!.getAttribute("aria-label")).toBe("Up to Users");
    expect(rows[2]!.getAttribute("aria-label")).toBe("app/, 30.0 GB · 1,204 files, Git checkout");
    rows[2]!.querySelector(".row-name")!.dispatchEvent(new MouseEvent("mouseover", { bubbles: true }));
    expect(hovers).toEqual([[20, true]]);
    store.update({ hover: row(20) });
    rows[0]!.dispatchEvent(new MouseEvent("mouseover", { bubbles: true }));
    expect(cleared).toBe(1);
  });
});
