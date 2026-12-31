// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import { fullLabel } from "../src/hit/focus.ts";
import type { MapLabel } from "../src/render/labels.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { NodeSizes } from "../src/views/nodesizes.ts";
import { mountStepPlate, upPosition } from "../src/views/stepplate.ts";
import { sampleLayout } from "./helpers.ts";

const box = { x: 0, y: 0, w: 10, h: 10 };

describe("fullLabel", () => {
  it("is a label with the whole name and the size", () => {
    const file = (lines: string[], fig: string | null): MapLabel => ({ type: "file", slot: 3, lines, font: "", lineHeight: 12, x: 0, top: 0, fig, figFont: "", box });
    const tab = (text: string, fig: string | null): MapLabel => ({ type: "tab", slot: 1, level: 1, text, font: "", fig, figFont: "", box });
    expect(fullLabel(file(["data5939", ".dmg"], "1.12 GB"))).toBe(true);
    expect(fullLabel(file(["data5939.dmg"], null))).toBe(false);
    expect(fullLabel(tab("target", "11.7 GB"))).toBe(true);
    expect(fullLabel(tab("targ…", "11.7 GB"))).toBe(false);
    expect(fullLabel({ type: "figure", slot: 4, text: "94.6 MB", font: "", x: 0, y: 0, box })).toBe(false);
    expect(fullLabel({ type: "region", slot: 1, text: "cache", font: "", size: 30, x: 0, y: 0, fig: "3.29 GB", figFont: "", figY: 0, box })).toBe(true);
  });
});

describe("the selection plate", () => {
  afterEach(() => {
    vi.useRealTimers();
    document.body.replaceChildren();
  });

  function mount(full = false) {
    vi.useFakeTimers();
    const element = document.createElement("div");
    element.tabIndex = 0;
    document.body.append(element);
    Object.defineProperties(element, { clientWidth: { value: 800 }, clientHeight: { value: 400 } });
    const root = { id: 0, name: "/r", path: "/r", scanId: 1, ancestors: [], kind: Kind.Dir } as unknown as NodeInfo;
    const file = {
      id: 3, name: "data.dmg", path: "/r/dir/data.dmg", scanId: 1, kind: Kind.File, allocated: 4096,
      ancestors: [{ id: 0, name: "/r" }, { id: 1, name: "dir" }],
    } as NodeInfo;
    const layout = { ...sampleLayout(), values: new Map([[1, 1_000_000], [file.id, file.allocated]]) };
    const store = createStore<AppState>({ ...initialState("light"), phase: "ready", current: root, layout });
    const renderer = { element, labelBoxes: () => [{ slot: file.id, type: "file", full, box }] };
    const widen = vi.fn();
    mountStepPlate(renderer as never, store, { widen } as never, new NodeSizes(() => Promise.reject()));
    const plate = element.querySelector<HTMLElement>(".step-plate")!;
    const up = element.querySelector<HTMLButtonElement>(".step-up")!;
    const preview = element.querySelector<HTMLElement>(".step-preview")!;
    const select = () => store.update({ selection: file.id, selectionInfo: file, trail: file });
    return { element, file, store, plate, up, preview, select, widen };
  }

  it.each([false, true])("shows a second caption only for an incomplete label (full=%s)", (full) => {
    const { file, store, plate, up, select } = mount(full);
    store.update({ hover: { id: file.id, slot: 3, source: "map", pointer: { x: 10, y: 10 } }, hoverInfo: file });
    vi.advanceTimersByTime(500);
    expect(plate.hidden).toBe(true);
    select();
    expect(plate.hidden).toBe(false);
    expect(plate.dataset.mode).toBe(full ? "button" : "outside");
    expect(plate.querySelector(".step-name")!.textContent).toBe(file.name);
    expect(plate.querySelector(".step-size")!.textContent).toBe("4.10\u2009KB");
    expect(up.title).toBe("Select the folder above: dir/ 1.00\u2009MB · ↑");
    expect(up.getAttribute("aria-keyshortcuts")).toBe("ArrowUp");
  });

  it("previews the parent on focus and hover without changing the selection", () => {
    const { file, store, up, preview, select, widen } = mount();
    select();
    up.dispatchEvent(new PointerEvent("pointerenter"));
    expect(preview.hidden).toBe(false);
    up.focus();
    up.dispatchEvent(new PointerEvent("pointerleave"));
    expect(preview.hidden).toBe(false);
    up.blur();
    expect(preview.hidden).toBe(true);
    expect(store.get().selection).toBe(file.id);
    expect(widen).not.toHaveBeenCalled();
    up.click();
    expect(widen).toHaveBeenCalledOnce();
  });

  it("returns focus to the map when the selection disappears", () => {
    const { element, store, plate, up, preview, select } = mount();
    select();
    up.focus();
    store.update({ selection: null, selectionInfo: null, trail: null });
    expect(plate.hidden).toBe(true);
    expect(preview.hidden).toBe(true);
    expect(document.activeElement).toBe(element);
  });

  it("keeps the plate clear of busy corners and falls back outside the block", () => {
    const block = { x: 10, y: 80, w: 100, h: 60 };
    const size = { w: 20, h: 20 };
    const surface = { w: 300, h: 200 };
    const occupied = (x: number) => ({ slot: 1, type: "tab" as const, full: false, box: { x, y: block.y, w: 30, h: block.h } });
    expect(upPosition(block, size, surface, [occupied(80)])).toMatchObject({ side: "corner", x: 14 });
    expect(upPosition(block, size, surface, [occupied(80), occupied(10)])).toEqual({ side: "above", x: 9, y: 59 });
  });
});
