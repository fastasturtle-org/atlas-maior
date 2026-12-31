// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import type { DeleteProgress } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import type { TreemapRenderer } from "../src/render/renderer.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { DOUBLE_CLICK_MS } from "../src/views/childlist.ts";
import { mountMap } from "../src/views/mapview.ts";
import { placeHoldLeft, releasePlace } from "../src/views/placehold.ts";
import { sampleLayout } from "./helpers.ts";

function rig() {
  const pane = document.createElement("section");
  const surface = document.createElement("div");
  const calls: string[] = [];
  const renderer = {
    element: surface,
    resize: () => undefined,
    draw: () => (calls.push("draw"), {}),
    highlight: () => calls.push("highlight"),
    removal: (view: { places: { stage: string }[] } | null) => calls.push(`removal ${view ? view.places.map((p) => p.stage).join(",") : "none"}`),
    nameAt: () => -1,
    removalAt: () => null,
    destroy: () => undefined,
  } as unknown as TreemapRenderer;
  document.body.replaceChildren(pane);
  const store = createStore<AppState>({ ...initialState("light", "auto"), selection: 5 });
  const clicks: number[] = [];
  const controller = {
    clickSlot: (slot: number, defer?: (clear: () => void) => void) => {
      clicks.push(slot);
      if (slot <= 0) store.update({ selection: null });
      // The rig's block under the pointer is the selection: the click asks to clear it.
      else defer?.(() => store.update({ selection: null }));
    },
    resize: () => undefined,
  } as unknown as Controller;
  mountMap(pane, renderer, store, controller);
  return { pane, surface, store, clicks, calls };
}

describe("a click on the ground of the map", () => {
  it("clears the selection when it lands on the margin or the ruler band", () => {
    const { pane, store, clicks } = rig();
    pane.dispatchEvent(new MouseEvent("click", { bubbles: true, detail: 1 }));
    expect(clicks).toEqual([-1]);
    expect(store.get().selection).toBeNull();
  });

  it("does not take a click that lands on a part of the map", () => {
    const { pane, store, clicks } = rig();
    const frame = pane.querySelector("canvas.sheet-frame")!;
    frame.dispatchEvent(new MouseEvent("click", { bubbles: true, detail: 1 }));
    expect(clicks).toEqual([]);
    expect(store.get().selection).toBe(5);
  });

  it("counts a click on the surface once: the blocks decide, not the ground", () => {
    const { surface, clicks } = rig();
    surface.dispatchEvent(new MouseEvent("click", { bubbles: true, detail: 1 }));
    // No layout: the surface handler asks for slot -1 once; the ground handler stays out of it.
    expect(clicks).toEqual([-1]);
  });
});

describe("a click on the selected block", () => {
  it("clears the selection at once and holds the place block for the time of a double click", () => {
    releasePlace();
    const { surface, store } = rig();
    store.update({ layout: sampleLayout(), viewport: { width: 200, height: 100, pixelRatio: 1 } });
    surface.dispatchEvent(new MouseEvent("click", { bubbles: true, detail: 1, clientX: 10, clientY: 40 }));
    expect(store.get().selection).toBeNull();
    expect(placeHoldLeft()).toBeGreaterThan(DOUBLE_CLICK_MS - 50);
    releasePlace();
  });
});

describe("the delete layer of the map", () => {
  it("hatches the place once, follows the progress without a map draw, ignores the pointer, and goes after the draw of a new tree", () => {
    const { store, calls } = rig();
    const layout = sampleLayout();
    store.update({ layout, viewport: { width: 800, height: 400, pixelRatio: 1 } });
    calls.length = 0;
    const progress: DeleteProgress = {
      state: "removing", id: 1, scanId: 1, path: "/r/dir", total: { files: 3, bytes: 1000 }, removed: { files: 1, bytes: 300 },
      current: null, errors: 0, messages: [], problem: null, result: null, rescan: false, elapsedMs: 0,
    };
    const deletion = { phase: "removing" as const, name: "dir", path: "/r/dir", progress: { ...progress }, message: null };
    store.update({ deletion });
    // The map is drawn once, with the place hatched; later progress only touches the delete layer.
    expect(calls).toEqual(["draw", "removal removing"]);
    calls.length = 0;
    store.update({ deletion: { ...deletion, progress: { ...progress, removed: { files: 2, bytes: 600 } } } });
    expect(calls).toEqual(["removal removing"]);
    calls.length = 0;
    store.update({ hover: { slot: 2, source: "map", pointer: { x: 1, y: 1 } } as AppState["hover"] });
    expect(calls.filter((c) => c.startsWith("removal") || c === "draw")).toEqual([]);
    store.update({ deletion: { ...deletion, progress: { ...progress, state: "done" } } });
    calls.length = 0;
    store.update({ layout: { ...layout, scanId: 2 } });
    expect(calls.filter((c) => c !== "highlight")).toEqual(["draw", "removal none"]);
  });
});

describe("the pointer over a running delete", () => {
  function deleteRig(at: (x: number, y: number) => "erased" | "working" | null) {
    const pane = document.createElement("section");
    const surface = document.createElement("div");
    const renderer = {
      element: surface,
      resize: () => undefined,
      draw: () => ({}),
      highlight: () => undefined,
      removal: () => undefined,
      nameAt: () => -1,
      removalAt: at,
      destroy: () => undefined,
    } as unknown as TreemapRenderer;
    document.body.replaceChildren(pane);
    const store = createStore<AppState>({ ...initialState("light", "auto"), layout: sampleLayout(), viewport: { width: 200, height: 100, pixelRatio: 1 } });
    const calls: string[] = [];
    const controller = {
      resize: () => undefined,
      hoverMap: (slot: number) => calls.push(`hover ${slot}`),
      clearHover: () => calls.push("clear"),
      clickSlot: (slot: number) => calls.push(`click ${slot}`),
      shiftClickSlot: (slot: number) => calls.push(`shift ${slot}`),
      descend: () => calls.push("descend"),
      openChainMenu: () => calls.push("menu"),
    } as unknown as Controller;
    mountMap(pane, renderer, store, controller);
    return { surface, calls };
  }
  const frame = () => new Promise((r) => setTimeout(r, 40));
  const at = (type: string, x: number, y: number, more: Record<string, unknown> = {}) => {
    const e = new MouseEvent(type, { bubbles: true, clientX: x, clientY: y, detail: 1, ...more });
    Object.defineProperty(e, "pointerType", { value: "mouse" });
    return e;
  };

  it("ignores the second click of a gesture started on an overlay", () => {
    const { surface, calls } = deleteRig(() => null);
    const double = () => {
      surface.dispatchEvent(at("click", 25, 45, { detail: 2 }));
      surface.dispatchEvent(at("dblclick", 25, 45, { detail: 2 }));
    };
    double();
    expect(calls).toEqual([]);
    surface.dispatchEvent(at("click", 25, 45));
    double();
    expect(calls).toContain("descend");
    calls.length = 0;
    surface.dispatchEvent(at("click", 25, 45));
    surface.dispatchEvent(new Event("blur"));
    double();
    expect(calls).not.toContain("descend");
  });

  it("has no block in the erased part: no hover, and clicks, double clicks and the menu do nothing", async () => {
    // Slot 1 spans x 2 to 122; erased left of x 40.
    const { surface, calls } = deleteRig((x) => (x < 40 ? "erased" : x < 122 ? "working" : null));
    surface.dispatchEvent(at("pointermove", 10, 50));
    await frame();
    expect(calls).toEqual(["hover -1"]);
    calls.length = 0;
    for (const type of ["click", "dblclick", "contextmenu"]) surface.dispatchEvent(at(type, 10, 50));
    expect(calls).toEqual([]);
  });

  it("over the rest of the item in work: the normal hover, but no click, double click or menu", async () => {
    const { surface, calls } = deleteRig((x) => (x < 40 ? "erased" : x < 122 ? "working" : null));
    surface.dispatchEvent(at("pointermove", 80, 50));
    await frame();
    expect(calls).toEqual(["hover 4"]);
    calls.length = 0;
    for (const type of ["click", "dblclick", "contextmenu"]) surface.dispatchEvent(at(type, 80, 50));
    expect(calls).toEqual([]);
    surface.dispatchEvent(at("click", 150, 50));
    expect(calls).toEqual(["click 2"]);
  });
});
