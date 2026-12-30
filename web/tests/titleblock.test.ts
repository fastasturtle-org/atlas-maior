// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import { Kind, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountRail } from "../src/views/rail.ts";
import { mountTitleBlock } from "../src/views/titleblock.ts";

function scanning(files: number, elapsedMs: number): ScanStatus {
  return {
    state: "scanning",
    rootPath: "/Users/x",
    scanId: null,
    scanning: { files, dirs: files / 10, allocated: files * 1e6, elapsedMs, expected: { items: 50_000, source: "volume" } },
    ready: null,
    error: null,
    volume: null,
    deleteEnabled: true,
    deleteState: "idle",
    set: { revision: 1, places: 0 },
    setDeleteState: "idle",
    build: null,
  } as ScanStatus;
}

const root = { id: 0, scanId: 1, name: "/Users/x", path: "/Users/x", kind: Kind.Dir, ancestors: [] } as unknown as NodeInfo;

describe("title block in the map frame", () => {
  it("changes only text and the rule on a tick, and goes when the first folder is here", () => {
    document.body.innerHTML = '<div id="app" class="app"><nav id="rail"></nav><section id="map"></section></div>';
    const app = document.getElementById("app")!;
    const pane = document.getElementById("map")!;
    const store = createStore<AppState>({ ...initialState("light"), phase: "waiting", status: scanning(1000, 2000) });
    const controller = { cancelScan: async () => undefined, rescan: async () => undefined, showSheet: () => undefined } as never;
    mountTitleBlock(pane, app, store, controller);
    mountRail(document.getElementById("rail")!, store, controller, () => undefined, false);

    const block = document.getElementById("title-block")!;
    const tabII = document.querySelector<HTMLElement>('.rail-tab[data-sheet="set"]')!;
    expect(block.hidden).toBe(false);
    expect(app.dataset.tree).toBe("none");
    expect(tabII.hidden).toBe(true);
    const nodes = [...block.querySelectorAll("*")];
    const fill = block.querySelector<HTMLElement>(".tb-rule-fill")!;
    const before = fill.style.transform;

    store.update({ status: scanning(5000, 4000) });
    expect([...block.querySelectorAll("*")]).toEqual(nodes);
    expect(block.querySelector(".tb-figure dd")!.textContent).toBe("5,000");
    expect(fill.style.transform).not.toBe(before);

    // A lower fraction never moves the rule back.
    const reached = fill.style.transform;
    store.update({ status: scanning(4000, 4500) });
    expect(fill.style.transform).toBe(reached);

    const ready = { ...scanning(0, 0), state: "ready", scanId: 1, scanning: null, ready: { files: 9000, dirs: 900, allocated: 9e9, logical: 9e9, errors: 0, elapsedMs: 9000, finishedUnixMs: 0 } } as ScanStatus;
    store.update({ phase: "ready", status: ready });
    expect(block.hidden).toBe(false);
    expect(block.dataset.kind).toBe("drawing");
    expect(tabII.hidden).toBe(true);

    store.update({ current: root });
    expect(block.hidden).toBe(true);
    expect(app.dataset.tree).toBe("shown");
    expect(tabII.hidden).toBe(false);
    document.body.innerHTML = "";
  });
});
