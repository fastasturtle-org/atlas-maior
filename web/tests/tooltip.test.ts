// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { afterEach, describe, expect, it, vi } from "vitest";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import { fullLabel } from "../src/render/hovertabs.ts";
import type { MapLabel } from "../src/render/labels.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountTooltip, type PlacedLabel } from "../src/views/tooltip.ts";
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

describe("mountTooltip", () => {
  afterEach(() => vi.useRealTimers());

  const info = (id: number): NodeInfo =>
    ({ scanId: 1, id, name: `n${id}`, path: `/r/n${id}`, kind: Kind.File, allocated: 1000, logical: 1000, files: 1, dirs: 0, ancestors: [{ id: 0, name: "/r" }] }) as unknown as NodeInfo;

  it("does not repeat the name and the size of a block that shows them in full; it shows for a block with a cut label or none", () => {
    vi.useFakeTimers();
    const layout = sampleLayout();
    const store = createStore<AppState>({ ...initialState("light"), layout });
    const tip = document.createElement("div");
    tip.hidden = true;
    document.body.append(tip);
    const labels: PlacedLabel[] = [
      { slot: 3, box: { x: 0, y: 0, width: 40, height: 20 }, full: true },
      { slot: 4, box: { x: 50, y: 0, width: 40, height: 20 }, full: false },
    ];
    mountTooltip(tip, store, 10, undefined, () => labels);
    const hover = (slot: number, id: number) =>
      store.update({ hover: { id, slot, source: "map", pointer: { x: 100, y: 100 } } as AppState["hover"], hoverInfo: info(id) });
    hover(4, 4);
    vi.advanceTimersByTime(20);
    expect(tip.hidden).toBe(false);
    expect(tip.textContent).toContain("n4");
    hover(3, 3);
    expect(tip.hidden).toBe(true);
    // With nothing to keep, the tooltip waits for the details of the new block: never a tooltip of only "…".
    store.update({ hover: { id: 1, slot: 1, source: "map", pointer: { x: 10, y: 10 } }, hoverInfo: null });
    expect(tip.hidden).toBe(true);
    store.update({ hoverInfo: info(1) });
    expect(tip.hidden).toBe(false);
    expect(tip.textContent).toContain("n1");
    // While the details of the next block load, the tooltip keeps what it shows.
    store.update({ hover: { id: 4, slot: 4, source: "map", pointer: { x: 50, y: 10 } }, hoverInfo: null });
    expect(tip.hidden).toBe(false);
    expect(tip.textContent).toContain("n1");
    expect(tip.textContent).not.toBe("…");
    store.update({ hoverInfo: info(4) });
    expect(tip.textContent).toContain("n4");
    hover(3, 3);
    // The next block without a full label shows it at once, as the pointer stays on the map.
    hover(5, -1);
    expect(tip.hidden).toBe(false);
    expect(tip.textContent).toContain("Small items");
  });

  it("comes as one piece: the keys line is there in the first frame and nothing changes its height when details arrive", () => {
    vi.useFakeTimers();
    const layout = sampleLayout();
    const store = createStore<AppState>({ ...initialState("light"), layout });
    const tip = document.createElement("div");
    tip.hidden = true;
    document.body.append(tip);
    const keys = (state: AppState) => (state.hoverInfo?.id === state.hover?.id ? [{ key: "↑", word: `p${state.hover?.id}/`, fig: "1 GB" }] : []);
    mountTooltip(tip, store, 10, undefined, () => [], { keys, onChange: () => undefined });
    const parts = () => [...tip.children].filter((c) => !(c as HTMLElement).hidden).map((c) => c.textContent);
    const frames: string[][] = [];
    store.subscribe(() => frames.push(tip.hidden ? [] : parts()));
    store.update({ hover: { id: 4, slot: 4, source: "map", pointer: { x: 100, y: 100 } }, hoverInfo: null });
    vi.advanceTimersByTime(20);
    expect(tip.hidden).toBe(true);
    store.update({ hoverInfo: info(4) });
    expect(parts()).toHaveLength(3);
    expect(parts()[0]).toBe("n4");
    expect(parts()[2]).toBe("↑p4/1 GB");
    // The next block: the old name, size and keys stay until its details come, then all change at once.
    store.update({ hover: { id: 3, slot: 3, source: "map", pointer: { x: 110, y: 100 } }, hoverInfo: null });
    expect(parts()[0]).toBe("n4");
    expect(parts()[2]).toBe("↑p4/1 GB");
    store.update({ hoverInfo: info(3) });
    expect(parts()[0]).toBe("n3");
    expect(parts()[2]).toBe("↑p3/1 GB");
    // Every shown frame had all three lines: no frame with a name and no keys line.
    expect(frames.filter((f) => f.length > 0).every((f) => f.length === 3)).toBe(true);
  });
});

describe("the width of the tooltip", () => {
  const css = readFileSync("src/styles/layout.css", "utf8");
  const rule = (selector: string) => css.match(new RegExp(`(?:^|\\n)${selector.replace(/[.[\]]/g, "\\$&")}\\s*\\{([^}]*)\\}`))?.[1] ?? "";

  it("is a grid whose lines all count for its width, so a short title does not squeeze the keys line", () => {
    expect(rule(".tooltip")).toMatch(/display: grid/);
    expect(rule(".tooltip")).toMatch(/max-width: 420px/);
    expect(css).toMatch(/\.tip-rule,\s*\.tip-hint,\s*\.tip-place\s*\{\s*grid-column: 1 \/ -1/);
    // contain: inline-size took the keys line out of the width of the box: "Small items" was as wide as its title.
    expect(rule(".tip-hint")).not.toMatch(/contain/);
  });

  it("cuts the name of a key only by the width of the box, not by a fixed width", () => {
    expect(rule(".tip-key-word")).toMatch(/text-overflow: ellipsis/);
    expect(rule(".tip-key-word")).not.toMatch(/max-width/);
    expect(rule(".tip-key")).toMatch(/max-width: 100%/);
  });
});
