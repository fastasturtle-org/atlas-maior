// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { afterEach, describe, expect, it, vi } from "vitest";
import { holdPlace } from "../src/views/placehold.ts";
import { MOCK_GROUPS } from "../mock/tree.ts";
import type { SetView } from "../src/api/set.ts";
import { Kind, type ChildItem, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import { createPalette, GROUP_KEYS } from "../src/colors/palette.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { hoveredRowId, moreLabel, mountChildList, rowModel, stepSelection, upRowName } from "../src/views/childlist.ts";
import { el } from "../src/views/dom.ts";
import { holderTarget } from "../src/model/chain.ts";
import { canGoDeeper, canOpenSelection, commandList, filterCommands, type Command } from "../src/views/commands.ts";
import { mountPlace } from "../src/views/place.ts";
import { deleteLine, deleteModel, diskModel, diskSplit, knownSize, placeModel, selectionPending, STALE_MS } from "../src/views/placemodel.ts";
import { markedHere, mountFreeSpace } from "../src/views/freespace.ts";
import type { DeleteProgress } from "../src/api/types.ts";
import type { Deletion } from "../src/state/app-state.ts";
import { extentOf, sheetGrid } from "../src/views/sheetframe.ts";
import { icon } from "../src/views/icons.ts";
import { ariaShortcut, escapeStep, keyAction, shortcutLabel } from "../src/views/keys.ts";
import { toLayoutPoint, TouchGestures } from "../src/views/mapinput.ts";
import { AGE_ORDER, BAND_ROWS, joinSmallest, keyRows, mountLegend, scaleSquares, smallItemsShare } from "../src/views/legend.ts";
import { drawnColour, emptyModel, highlightFor } from "../src/views/mapview.ts";
import { moreItems, placeInside } from "../src/views/menu.ts";
import { displayName } from "../src/format/names.ts";
import { mountLocator } from "../src/views/locator.ts";
import { TimeLeftTracker } from "../src/model/scanprogress.ts";
import { screenModel } from "../src/views/screen.ts";
import { scanRate, splitRoot, titleBlockModel } from "../src/views/titleblock.ts";
import { clampWidth, nearestStop, panelWidthLimits, sheetStops, shellLayout } from "../src/views/shell.ts";
import { mountStatusBar, statusModel } from "../src/views/statusbar.ts";
import {
  locatorModel,
  nodeTrail,
  type LocatorModel,
} from "../src/model/locator.ts";
import { toolbarModel } from "../src/views/toolbar.ts";
import { mountEdition } from "../src/views/edition.ts";
import { tipAfter, tipStep, tipVisible, type TipEvent, type TipPhase } from "../src/views/tipstate.ts";
import { placeTooltip, tooltipModel, tooltipWidth } from "../src/views/tooltip.ts";
import { sampleLayout } from "./helpers.ts";

const EVIL = '<img src=x onerror="alert(1)">';

function node(partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id: 7,
    name: "dev",
    path: "/Users/x/dev",
    kind: Kind.Dir,
    allocated: 2_500_000_000,
    logical: 2_400_000_000,
    files: 1200,
    dirs: 80,
    created: null,
    modified: null,
    deletable: false,
    protected: null,
    ancestors: [{ id: 0, name: "/Users/x" }],
    ...partial,
  };
}

function status(partial: Partial<ScanStatus> = {}): ScanStatus {
  return {
    state: "ready",
    rootPath: "/Users/x",
    scanId: 1,
    scanning: null,
    ready: {
      files: 123456,
      dirs: 7890,
      allocated: 456_700_000_000,
      logical: 450_000_000_000,
      errors: 0,
      elapsedMs: 42_000,
      finishedUnixMs: Date.now(),
    },
    error: null,
    volume: null,
    deleteEnabled: false,
    deleteState: "idle",
    set: null,
    setDeleteState: "idle",
    build: null,
    ...partial,
  };
}

function state(patch: Partial<AppState> = {}): AppState {
  return { ...initialState("light"), ...patch };
}

describe("el", () => {
  it("puts text in as text, never as markup", () => {
    const node = el("span", { text: EVIL });
    expect(node.textContent).toBe(EVIL);
    expect(node.querySelector("img")).toBeNull();
  });
});

describe("path bar", () => {
  it("shows the current directory as plain text, with the whole path as the hint", () => {
    const nav = document.createElement("nav");
    mountLocator(nav, createStore(state({ shell: "sheet", current: node({ name: EVIL }) })), {} as never);
    const current = nav.querySelector("[aria-current]")!;
    expect(current.textContent).toBe(EVIL);
    expect(nav.querySelector(".locator")!.getAttribute("title")).toBe(node().path);
    expect(nav.querySelector("img")).toBeNull();
  });
});

describe("toolbar", () => {
  it("enables up only below the root", () => {
    expect(toolbarModel(state({ phase: "ready", current: node({ ancestors: [] }) })).canGoUp).toBe(false);
    expect(toolbarModel(state({ phase: "ready", current: node() })).canGoUp).toBe(true);
  });

  it("turns Rescan of the overflow menu into Stop while a scan runs", () => {
    const scanning = toolbarModel(
      state({ status: status({ state: "scanning", scanning: { files: 1, dirs: 1, allocated: 1, elapsedMs: 1 } }) }),
    );
    expect(scanning).toMatchObject({ canRescan: true, rescanLabel: "Stop", stopsScan: true });
    expect(toolbarModel(state({ status: status() }))).toMatchObject({ canRescan: true, rescanLabel: "Rescan", stopsScan: false });
    expect(toolbarModel(state({ status: null })).canRescan).toBe(false);
  });

  it("has only Stop in the edition line: it shows while a scan runs and stops it", () => {
    const calls: string[] = [];
    const controller = { rescan: () => void calls.push("rescan"), cancelScan: () => void calls.push("stop") } as never;
    const running = state({ status: status({ state: "scanning", scanning: { files: 1, dirs: 1, allocated: 1, elapsedMs: 1 } }) });
    const store = createStore(state({ status: status() }));
    const box = document.createElement("div");
    mountEdition(box, store, controller);
    const action = box.querySelector<HTMLButtonElement>(".edition-action")!;
    expect(action.hidden).toBe(true);
    expect(box.textContent).not.toMatch(/Rescan/);
    store.update({ status: running.status });
    expect(action.hidden).toBe(false);
    expect(action.textContent).toBe("Stop");
    action.click();
    expect(calls).toEqual(["stop"]);
  });
});

describe("locator before the first tree", () => {
  it("shows the root path of the first scan, with no links and no size", () => {
    const m = locatorModel(state({ phase: "waiting", status: status({ state: "scanning", rootPath: "/Users/x/work", ready: null }) })) as LocatorModel;
    expect(m.segments.map((s) => s.text)).toEqual(["Users", "x"]);
    expect(m.segments.every((s) => !s.link && s.id === null)).toBe(true);
    expect(m.name).toMatchObject({ text: "work", isDir: true, link: false });
    expect(m.size).toBe("");
    expect(m.path).toBe("/Users/x/work");
    expect(locatorModel(state({ phase: "connecting" }))).toBeNull();
    expect(locatorModel(state({ phase: "waiting" }))).toBeNull();
  });
});

describe("status bar", () => {
  it("is empty under the sign-in screen, whatever the status was before", () => {
    const m = statusModel(state({ phase: "no-token", status: status(), notice: "Path copied." }));
    expect(m.scan).toBe("");
    expect(m.scanShort).toBe("");
    expect(m.notice).toBeNull();
    expect(m.scanFailed).toBe(false);
  });

  it("keeps the whole status text in the title, and has no hint", () => {
    const store = createStore(state({ phase: "ready", status: status(), layout: sampleLayout() }));
    const bar = document.createElement("footer");
    const parts = {
      scan: document.createElement("span"),
      map: document.createElement("span"),
      message: document.createElement("span"),
      bar,
      sheet: document.createElement("span"),
    };
    bar.append(parts.scan, parts.message);
    mountStatusBar(parts, store);
    expect(parts.scan.title).toBe(parts.scan.textContent);
    expect(bar.textContent).not.toMatch(/Right-click|double-click/);
    expect(bar.querySelector(".status-hint")).toBeNull();
  });

  it("gives the counts of the tree: no root size, no scan time and no progress", () => {
    expect(statusModel(state({ status: status() })).scan).toBe("123,456 files");
    const running = status({ state: "scanning", scanning: { files: 1000, dirs: 10, allocated: 5e9, elapsedMs: 65_000 } });
    expect(statusModel(state({ status: running })).scan).toBe("123,456 files");
  });

  it("keeps the scan progress and the time left for the phone line, which has no edition line", () => {
    const scanning = { files: 1000, dirs: 0, allocated: 5e9, elapsedMs: 10_000 };
    const s = status({ state: "scanning", scanning: { ...scanning, expected: { items: 3500, source: "last_scan" } } });
    expect(statusModel(state({ status: s, timeLeft: new TimeLeftTracker().observe(s) })).scanShort).toBe(
      "Scanning… 1,000 files · 5 GB · 0:10 · about 0:25 left",
    );
    const v = status({ state: "scanning", scanning: { ...scanning, expected: { items: 3500, source: "volume" } } });
    expect(statusModel(state({ status: v, timeLeft: new TimeLeftTracker().observe(v) })).scanShort).toContain("· roughly 0:25 left");
  });

  it("counts blocks, the cut and the draw time only in debug mode", () => {
    const layout = sampleLayout();
    const draw = { ms: 3.25, placeMs: 1.04, labels: 2 };
    const cut = { ...layout, truncated: true };
    expect(statusModel(state({ layout: cut, draw })).map).toBe("");
    expect(statusModel(state({ layout, draw, debug: true, viewport: { width: 200, height: 100, pixelRatio: 1 } })).map).toBe(
      "6 blocks · drawn in 3.3 ms · 2 labels placed in 1.0 ms · layout 200×100 on 200×100",
    );
    expect(statusModel(state({ layout: cut, debug: true })).map).toBe("6 blocks · smallest blocks left out");
  });

  it("tells the phone line that a stopped rescan left the scan before on screen", () => {
    const m = statusModel(state({ status: status({ cancelled: true }) }));
    expect(m.scanShort).toMatch(/^Scan stopped · showing the scan from \d\d:\d\d$/);
    expect(m.scanFailed).toBe(false);
  });

  it("gives the sheet header of a phone the scan line without the totals", () => {
    expect(statusModel(state({ status: status() })).scanShort).toMatch(/^Scanned \d\d:\d\d in 0:42$/);
    const base = status();
    expect(statusModel(state({ status: { ...base, ready: { ...base.ready!, elapsedMs: 300 } } })).scanShort).toMatch(/in under 1 s$/);
    const failed = statusModel(state({ status: status({ state: "failed", error: "x" }) }));
    expect(failed.scanShort).toMatch(/^Scan failed: x · showing the scan from /);
    expect(failed.scan).not.toMatch(/failed/);
    expect(failed.scanFailed).toBe(true);
  });

  it("reports a CLI scan result on a phone only when the server includes it", () => {
    const ready = status().ready!;
    const result = (reader: "mft" | "walk") =>
      statusModel(state({ status: status({ ready: { ...ready, reader } }) })).scanShort;
    expect(result("mft")).toMatch(/ · file table$/);
    expect(result("walk")).toMatch(/ · regular scan$/);
    expect(statusModel(state({ status: status() })).scanShort).not.toMatch(/file table|regular scan|MFT/i);
  });

  it("mentions unreadable items", () => {
    const s = status();
    s.ready!.errors = 3;
    expect(statusModel(state({ status: s })).scan).toBe("123,456 files · 3 not readable");
  });
});

describe("screen", () => {
  it("is hidden when the map is ready and while a scan has no tree yet", () => {
    expect(screenModel(state({ phase: "ready" }))).toBeNull();
    expect(screenModel(state({ phase: "waiting", status: status({ state: "scanning", scanId: null, ready: null }) }))).toBeNull();
  });

  it("offers to try again without a connection", () => {
    const m = screenModel(state({ phase: "connecting", error: "No connection to the server (refused)." }))!;
    expect(m.title).toBe("No connection");
    expect(m.action).toBe("retry");
  });

  it("explains a missing token", () => {
    expect(screenModel(state({ phase: "no-token" }))!.title).toMatch(/link/);
  });
});

describe("title block of the first scan", () => {
  const scanning = (patch: Partial<NonNullable<ScanStatus["scanning"]>> = {}) =>
    status({ state: "scanning", scanId: null, ready: null, scanning: { files: 5000, dirs: 300, allocated: 2e9, elapsedMs: 3000, ...patch } });

  it("shows the root and five figures in fixed slots", () => {
    const m = titleBlockModel(state({ phase: "waiting", status: scanning() }))!;
    expect(m.kind).toBe("scanning");
    expect(m.label).toBe("Scanning");
    expect([m.folder, m.name]).toEqual(["/Users/", "x"]);
    expect(m.figures.map((f) => f.label)).toEqual(["Files", "Folders", "Size", "Rate", "Time"]);
    expect(m.figures.map((f) => f.value)).toEqual(["5,000", "300", "2 GB", "1,700/s", "0:03"]);
    expect(m.fraction).toBeNull();
    expect(m.estimate).toBe("");
    expect(m.action).toBe("stop");
    const early = titleBlockModel(state({ phase: "waiting", status: null }))!;
    expect(early.figures.map((f) => f.value)).toEqual(["–", "–", "–", "–", "–"]);
    expect(early.action).toBeNull();
  });

  it("is gone when the first folder of the tree is here", () => {
    expect(titleBlockModel(state({ phase: "ready", current: node(), status: status() }))).toBeNull();
    expect(titleBlockModel(state({ phase: "connecting" }))).toBeNull();
    expect(titleBlockModel(state({ phase: "no-token" }))).toBeNull();
  });

  it("keeps the final figures and a full rule while the map is drawn", () => {
    const m = titleBlockModel(state({ phase: "ready", current: null, status: status() }))!;
    expect(m.kind).toBe("drawing");
    expect(m.fraction).toBe(1);
    expect(m.figures[0]!.value).toBe("123,456");
    expect(m.estimate).toBe("Scanned in 0:42");
    expect(m.action).toBeNull();
  });

  it("shows the known fraction and the time left", () => {
    const at = (elapsedMs: number, files = 900) => {
      const s = scanning({ files, dirs: 100, elapsedMs, expected: { items: 3500, source: "last_scan" } });
      return titleBlockModel(state({ phase: "waiting", status: s, timeLeft: new TimeLeftTracker().observe(s) }))!;
    };
    expect(at(2000).estimate).toBe("");
    expect(at(2000).fraction).toBeCloseTo(1000 / 3500);
    expect(at(10_000).estimate).toBe("About 0:25 left");
    expect(at(10_000, 4000).estimate).toBe("Finishing…");
    const slow = titleBlockModel(state({ phase: "waiting", status: scanning(), timeLeft: { kind: "slow" } }))!;
    expect(slow.estimate).toBe("A slow part…");
  });

  it("offers a new scan after a stopped or failed first scan", () => {
    const stopped = titleBlockModel(state({ phase: "waiting", status: status({ state: "cancelled", cancelled: true, scanId: null, ready: null }) }))!;
    expect(stopped.label).toBe("Scan stopped");
    expect(stopped.note).toBe("The first scan was stopped, so there is no map yet.");
    expect(stopped.figures).toEqual([]);
    expect(stopped.action).toBe("rescan");
    const failed = titleBlockModel(state({ phase: "waiting", status: status({ state: "failed", scanId: null, ready: null, error: "denied" }) }))!;
    expect(failed.label).toBe("Scan failed");
    expect(failed.note).toBe("denied");
    expect(failed.failed).toBe(true);
    expect(failed.action).toBe("rescan");
  });

  it("splits the root into its folders and its name", () => {
    expect(splitRoot("/")).toEqual({ folder: "", name: "/" });
    expect(splitRoot("/Users/demo/")).toEqual({ folder: "/Users/", name: "demo" });
    expect(splitRoot("/Volumes")).toEqual({ folder: "/", name: "Volumes" });
  });

  it("gives a readable scan rate", () => {
    expect(scanRate(0, 5000)).toBe("–");
    expect(scanRate(100, 500)).toBe("–");
    expect(scanRate(12_345, 1000)).toBe("12,000/s");
    expect(scanRate(1234, 1000)).toBe("1,200/s");
    expect(scanRate(57, 1000)).toBe("57/s");
  });
});

describe("tooltip", () => {
  const layout = sampleLayout();
  const pointer = { x: 0, y: 0 };

  it("has only the name and the size of a hovered item, once its details are loaded", () => {
    const s = state({ layout, hover: { id: 1, slot: 1, source: "map", pointer } });
    expect(tooltipModel(s)).toBeNull();
    const m = tooltipModel({ ...s, hoverInfo: node({ id: 1, name: "dir", path: "/Users/x/dir", modified: 1_700_000_000 }) })!;
    expect(m).toEqual({ title: "dir", size: "2.50\u2009GB" });
  });

  it("gives a file its whole name", () => {
    const name = "pack-d4f4b42701401676a37890f76b2a8e11bb37792a.pack";
    const info = node({ id: 3, kind: Kind.File, name, path: `/w/.git/objects/pack/${name}`, allocated: 4096, logical: 4000, files: 1, dirs: 0 });
    expect(tooltipModel(state({ layout, hover: { id: 3, slot: 3, source: "map", pointer }, hoverInfo: info }))).toEqual({ title: name, size: "4.10\u2009KB" });
  });

  it("names the root by its last segment", () => {
    const root = node({ id: 0, name: "/Users/x", path: "/Users/x", ancestors: [] });
    expect(tooltipModel(state({ layout, hover: { id: 0, slot: 0, source: "map", pointer }, hoverInfo: root }))!.title).toBe("x");
  });

  it("calls a small items block small items", () => {
    const info = node({ id: 1, name: "dir", path: "/Users/x/dir" });
    expect(tooltipModel(state({ layout, hover: { id: -1, slot: 5, source: "map", pointer }, hoverInfo: info }))).toEqual({ title: "Small items", size: "" });
  });

  it("is not shown for list hovers", () => {
    expect(tooltipModel(state({ layout, hover: { id: 1, slot: 1, source: "list", pointer: null }, hoverInfo: node({ id: 1 }) }))).toBeNull();
  });

  it("stays inside the map, beside the pointer", () => {
    const map = { x: 0, y: 0, width: 1000, height: 700 };
    expect(placeTooltip({ x: 100, y: 100 }, { width: 200, height: 80 }, map)).toMatchObject({ left: 114, top: 114 });
    expect(placeTooltip({ x: 950, y: 680 }, { width: 200, height: 80 }, map)).toMatchObject({ left: 736, top: 586, right: false, below: false });
    expect(placeTooltip({ x: 100, y: 100 }, { width: 2000, height: 80 }, map).left).toBe(4);
    const inset = { x: 50, y: 60, width: 400, height: 300 };
    expect(placeTooltip({ x: 60, y: 70 }, { width: 200, height: 80 }, inset)).toMatchObject({ left: 74, top: 84 });
    expect(placeTooltip({ x: 440, y: 350 }, { width: 200, height: 80 }, inset)).toMatchObject({ left: 226, top: 256 });
  });

  it("keeps its side and the corner at the pointer when the content changes size", () => {
    const map = { x: 0, y: 0, width: 1000, height: 700 };
    const wide = placeTooltip({ x: 700, y: 100 }, { width: 400, height: 80 }, map);
    expect(wide).toMatchObject({ right: false, left: 286 });
    const narrow = placeTooltip({ x: 700, y: 100 }, { width: 200, height: 60 }, map, wide);
    expect(narrow).toMatchObject({ right: false, left: 486 });
    expect(narrow.left + 200).toBe(wide.left + 400);
    expect(placeTooltip({ x: 100, y: 100 }, { width: 200, height: 60 }, map, wide)).toMatchObject({ right: true, left: 114 });
  });

  it("is at most 420 px wide, less in a narrow map", () => {
    expect(tooltipWidth({ x: 0, y: 0, width: 1500, height: 800 })).toBe(420);
    expect(tooltipWidth({ x: 0, y: 0, width: 360, height: 800 })).toBe(352);
  });
});

describe("tooltip view", () => {
  afterEach(() => vi.useRealTimers());

  it("shows the name and the size, and no path, rule, date or set state", async () => {
    vi.useFakeTimers();
    const { mountTooltip } = await import("../src/views/tooltip.ts");
    const layout = sampleLayout();
    const store = createStore(state({ layout }));
    const tip = document.createElement("div");
    mountTooltip(tip, store, 0);
    const name = "a-very-long-name-that-has-no-spaces-at-all-0123456789abcdef.pack";
    store.update({
      hover: { id: 3, slot: 3, source: "map", pointer: { x: 5, y: 5 } },
      hoverInfo: node({ id: 3, kind: Kind.File, name, path: `/Users/x/my dir/${name}`, allocated: 4096, files: 1, dirs: 0, modified: 1_700_000_000 }),
    });
    vi.advanceTimersByTime(0);
    expect([...tip.children].filter((c) => !(c as HTMLElement).hidden).map((c) => c.className)).toEqual(["tip-title", "tip-size"]);
    expect(tip.querySelector(".tip-title")!.textContent).toBe(name);
    expect(tip.querySelector(".tip-size")!.textContent).toBe("4.10\u2009KB");
    expect(tip.textContent).not.toMatch(/Users|2023|delete set/);
  });
});

describe("tooltip delay", () => {
  afterEach(() => vi.useRealTimers());

  it("shows the first tooltip after a delay and the next ones at once", async () => {
    vi.useFakeTimers();
    const { mountTooltip } = await import("../src/views/tooltip.ts");
    const layout = sampleLayout();
    const store = createStore(state({ layout }));
    const tip = document.createElement("div");
    tip.hidden = true;
    mountTooltip(tip, store, 300);
    const hover = (id: number, slot: number) =>
      store.update({ hover: { id, slot, source: "map", pointer: { x: 5, y: 5 } }, hoverInfo: node({ id, name: `n${id}` }) });
    hover(1, 1);
    expect(tip.hidden).toBe(true);
    vi.advanceTimersByTime(300);
    expect(tip.hidden).toBe(false);
    expect(tip.querySelector(".tip-title")!.textContent).toBe("n1");
    hover(2, 2);
    expect(tip.querySelector(".tip-title")!.textContent).toBe("n2");
    store.update({ hover: null, hoverInfo: null });
    expect(tip.hidden).toBe(false);
    vi.advanceTimersByTime(80);
    expect(tip.hidden).toBe(true);
    hover(1, 1);
    expect(tip.hidden).toBe(true);
  });

  it("stays shown while the details of the next item load, and through a short gap", async () => {
    vi.useFakeTimers();
    const { mountTooltip } = await import("../src/views/tooltip.ts");
    const store = createStore(state({ layout: sampleLayout() }));
    const tip = document.createElement("div");
    mountTooltip(tip, store, 300);
    const pointer = { x: 5, y: 5 };
    store.update({ hover: { id: 1, slot: 1, source: "map", pointer }, hoverInfo: node({ id: 1, name: "n1" }) });
    vi.advanceTimersByTime(300);
    store.update({ hover: { id: 2, slot: 2, source: "map", pointer }, hoverInfo: null });
    expect(tip.hidden).toBe(false);
    expect(tip.querySelector(".tip-title")!.textContent).toBe("n1");
    store.update({ hoverInfo: node({ id: 2, name: "n2" }) });
    expect(tip.querySelector(".tip-title")!.textContent).toBe("n2");
    store.update({ hover: null, hoverInfo: null });
    vi.advanceTimersByTime(40);
    store.update({ hover: { id: 1, slot: 1, source: "map", pointer }, hoverInfo: node({ id: 1, name: "n1" }) });
    vi.advanceTimersByTime(300);
    expect(tip.hidden).toBe(false);
    expect(tip.querySelector(".tip-title")!.textContent).toBe("n1");
    window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" }));
    expect(tip.hidden).toBe(true);
  });

  it("hides on a scroll that moves the map, not on a scroll of the index", async () => {
    vi.useFakeTimers();
    const { mountTooltip } = await import("../src/views/tooltip.ts");
    const store = createStore(state({ layout: sampleLayout() }));
    const page = document.createElement("div");
    const map = document.createElement("div");
    const index = document.createElement("div");
    page.append(map, index);
    document.body.append(page);
    const tip = document.createElement("div");
    mountTooltip(tip, store, 0, map);
    store.update({ hover: { id: 1, slot: 1, source: "map", pointer: { x: 5, y: 5 } }, hoverInfo: node({ id: 1, name: "n1" }) });
    vi.advanceTimersByTime(0);
    expect(tip.hidden).toBe(false);
    index.dispatchEvent(new Event("scroll"));
    expect(tip.hidden).toBe(false);
    page.dispatchEvent(new Event("scroll"));
    expect(tip.hidden).toBe(true);
    page.remove();
  });
});

describe("tooltip state", () => {
  const run = (events: TipEvent[], from: TipPhase = "hidden") => events.reduce<TipPhase>((p, e) => tipStep(p, e).phase, from);

  it("waits the delay on the first item", () => {
    expect(tipStep("hidden", "item")).toEqual({ phase: "pending", timer: "delay" });
    expect(tipStep("pending", "item")).toEqual({ phase: "pending", timer: "keep" });
    expect(run(["item", "item", "item"])).toBe("pending");
    expect(run(["item", "timer"])).toBe("shown");
    expect(run(["item", "leave"])).toBe("hidden");
  });

  it("stays shown when the item changes", () => {
    expect(tipStep("shown", "item")).toEqual({ phase: "shown", timer: "keep" });
    expect(run(["item", "item", "item"], "shown")).toBe("shown");
  });

  it("stays shown when the pointer comes back within the grace", () => {
    expect(tipStep("shown", "leave")).toEqual({ phase: "leaving", timer: "grace" });
    expect(tipStep("leaving", "item")).toEqual({ phase: "shown", timer: "stop" });
    expect(run(["leave", "item"], "shown")).toBe("shown");
    expect(run(["leave", "timer"], "shown")).toBe("hidden");
    expect(tipVisible("leaving")).toBe(true);
  });

  it("hides at once on scroll, navigation or Escape", () => {
    for (const p of ["hidden", "pending", "shown", "leaving"] as const) expect(tipStep(p, "hide")).toEqual({ phase: "hidden", timer: "stop" });
  });

  it("keeps the side while the box fits", () => {
    expect(tipAfter(100, 50, 0, 1000, 10, true)).toBe(true);
    expect(tipAfter(100, 50, 0, 1000, 10, false)).toBe(false);
    expect(tipAfter(980, 50, 0, 1000, 10, true)).toBe(false);
    expect(tipAfter(20, 50, 0, 1000, 10, false)).toBe(true);
  });
});

describe("children list", () => {
  const palette = createPalette(MOCK_GROUPS, "light");
  const file: ChildItem = { id: 9, name: "movie.mp4", kind: Kind.File, allocated: 250, logical: 240, files: 1, group: 2, created: null, modified: null };
  const dir: ChildItem = { id: 8, name: "src", kind: Kind.Dir, allocated: 500, logical: 400, files: 12, group: -1, created: null, modified: null };

  it("builds index rows with size and share", () => {
    expect(rowModel(file, 1000)).toMatchObject({ name: "movie.mp4", size: "250\u2009B", share: "25\u2009%", isDir: false });
    expect(rowModel(dir, 1000)).toMatchObject({ isDir: true, detail: "12 files" });
    expect(palette.key("media")).toMatch(/^#/);
  });

  it("marks the row of the top-level child that holds the hovered block", () => {
    const layout = sampleLayout();
    expect(hoveredRowId(state({ layout, hover: { id: 3, slot: 3, source: "map", pointer: null } }))).toBe(1);
    expect(hoveredRowId(state({ layout, hover: { id: 2, slot: 2, source: "map", pointer: null } }))).toBe(2);
    expect(hoveredRowId(state({ layout, hover: { id: 0, slot: 0, source: "map", pointer: null } }))).toBeNull();
    expect(hoveredRowId(state({ layout, hover: { id: 42, slot: -1, source: "list", pointer: null } }))).toBe(42);
  });

  it("labels the more button", () => {
    expect(moreLabel(200, 200, 200)).toBeNull();
    expect(moreLabel(200, 350, 200)).toBe("Show 150 more");
    expect(moreLabel(200, 1500, 200)).toBe("Show 200 more of 1,300");
  });
});

describe("map view helpers", () => {
  const layout = sampleLayout();

  it("marks the hovered block and the selection", () => {
    const s = state({ layout, hover: { id: 3, slot: 3, source: "map", pointer: null }, selection: 2 });
    expect(highlightFor(s)).toEqual({ hover: 3, selected: 2, focus: null });
    expect(highlightFor({ ...s, keyFocus: 4 }).focus).toBe(4);
  });

  it("closes recognized items before clearing the selection", () => {
    const closed = { commandsOpen: false, menu: null, matchesOpen: false, whatIsOpen: false, panelOpen: true, shell: "dock" as const };
    expect(escapeStep({ ...closed, matchesOpen: true }, false)).toBe("matches");
    expect(escapeStep(closed, false)).toBe("selection");
  });

  it("maps surface points into a stretched layout", () => {
    expect(toLayoutPoint(layout, { width: 400, height: 50 }, 100, 25)).toEqual({ x: 50, y: 50 });
  });
});

describe("keys", () => {
  const key = (k: string, mods: Partial<KeyboardEvent> = {}, mac = false) =>
    keyAction({ key: k, code: "", altKey: false, metaKey: false, ctrlKey: false, shiftKey: false, ...mods }, mac);

  it("goes up with Backspace and Alt+Up", () => {
    expect(key("Backspace")).toBe("up");
    expect(key("ArrowUp", { altKey: true })).toBe("up");
    expect(key("ArrowUp")).toBe("widen");
    expect(key("Backspace", { metaKey: true })).toBeNull();
    expect(key("Escape")).toBe("escape");
  });

  it("opens the commands with the platform modifier and K", () => {
    expect(key("k", { metaKey: true }, true)).toBe("commands");
    expect(key("k", { ctrlKey: true }, true)).toBeNull();
    expect(key("k", { ctrlKey: true }, false)).toBe("commands");
    expect(key("k")).toBeNull();
  });

  it("tells plain and shifted letters apart", () => {
    expect(key("r")).toBe("reveal");
    expect(key("R", { shiftKey: true })).toBe("rescan");
    expect(key("c")).toBe("copy");
    expect(key("c", { metaKey: true }, true)).toBeNull();
    expect(key("p")).toBe("panel");
    expect(key("t")).toBe("theme");
    expect(key("a")).toBe("colour");
    expect(key("A", { shiftKey: true })).toBeNull();
    expect(key("Enter")).toBe("open");
  });

  it("writes shortcuts as the platform does", () => {
    expect(shortcutLabel("commands", true)).toBe("⌘K");
    expect(shortcutLabel("commands", false)).toBe("Ctrl+K");
    expect(shortcutLabel("rescan", true)).toBe("⇧R");
    expect(shortcutLabel("rescan", false)).toBe("Shift+R");
    expect(shortcutLabel("up", true)).toBe("⌫");
    expect(ariaShortcut("commands", true)).toBe("Meta+K");
    expect(ariaShortcut("rescan", false)).toBe("Shift+R");
  });
});

describe("path rule", () => {
  const items = (n: number) => Array.from({ length: n }, (_, i) => ({ id: i, name: `d${i}` }));

  it("names the root by its last segment", () => {
    expect(displayName("/Users/x/dev", true)).toBe("dev");
    expect(displayName("/", true)).toBe("/");
    expect(displayName("a/b", false)).toBe("a/b");
  });

  it("shows the current item and active ancestors on a phone", () => {
    const nav = document.createElement("nav");
    const deep = node({ name: "e", ancestors: items(5).map((a, i) => (i === 0 ? { id: 0, name: "/Users/x" } : a)) });
    mountLocator(nav, createStore(state({ shell: "sheet", current: deep })), {} as never);
    expect(nav.querySelector(".loc-name-text")!.textContent).toBe("e");
    expect(nav.querySelectorAll("button[data-act=go]").length).toBe(5);
  });
});

describe("icons", () => {
  it("draws one stroke style, no fill, no text", () => {
    const svg = icon("rescan");
    expect(svg.getAttribute("viewBox")).toBe("0 0 16 16");
    expect(svg.getAttribute("aria-hidden")).toBe("true");
    expect(svg.querySelectorAll("path").length).toBeGreaterThan(0);
    expect(svg.textContent).toBe("");
  });
});

describe("overflow menu of a narrow top bar", () => {
  const scanning = status({ state: "scanning", scanning: { files: 1, dirs: 1, allocated: 1, elapsedMs: 1 } });
  const make = () => {
    const calls: string[] = [];
    const controller = {
      closeMenu: () => void calls.push("close"),
      rescan: () => void calls.push("rescan"),
      cancelScan: () => void calls.push("stop"),
      showHome: () => void calls.push("home"),
      toggleLabels: () => void calls.push("labels"),
      togglePanel: () => void calls.push("panel"),
    } as never;
    return { calls, controller, toggleTheme: () => void calls.push("theme") };
  };

  it("holds Rescan, Home and the three toggles, named by their state", () => {
    const { controller, toggleTheme } = make();
    const items = moreItems({ state: state({ status: status(), labels: true, panelOpen: false }), toggleTheme }, controller);
    expect(items.map((i) => i.label)).toEqual(["Rescan", "Show Home", "Hide the names on the map", "Night theme", "Show the side panel"]);
    expect(items[3]!.icon).toBe("moon");
    expect(items.map((i) => i.shortcut)).toEqual(["rescan", "home", "labels", "theme", "panel"]);
    expect(items[0]!.disabled).toBe(false);
    const busy = moreItems({ state: state({ status: scanning, labels: false }), toggleTheme }, controller);
    expect(busy[0]).toMatchObject({ label: "Stop the scan", icon: "stop", shortcut: null });
    expect(busy[0]!.disabled).toBeFalsy();
    expect(busy[1]!.label).toBe("Show Home");
    expect(busy[2]!.label).toBe("Show the names on the map");
  });

  it("names the theme that a tap on the theme row gives, with its sign", () => {
    const { controller, toggleTheme } = make();
    const night = state({ status: status(), palette: createPalette(MOCK_GROUPS, "dark") });
    expect(moreItems({ state: night, toggleTheme }, controller)[3]).toMatchObject({ label: "Day theme", icon: "sun", shortcut: "theme" });
  });

  it("closes the menu, then acts", () => {
    const { calls, controller, toggleTheme } = make();
    for (const item of moreItems({ state: state({ status: status() }), toggleTheme }, controller)) item.run();
    expect(calls).toEqual(["close", "rescan", "close", "home", "close", "labels", "close", "theme", "close", "panel"]);
    calls.length = 0;
    moreItems({ state: state({ status: scanning }), toggleTheme }, controller)[0]!.run();
    expect(calls).toEqual(["close", "stop"]);
  });
});

describe("menu placement", () => {
  it("keeps the menu inside the window", () => {
    const view = { width: 800, height: 600 };
    expect(placeInside({ x: 10, y: 10 }, { width: 200, height: 100 }, view)).toEqual({ left: 10, top: 10 });
    expect(placeInside({ x: 790, y: 590 }, { width: 200, height: 100 }, view)).toEqual({ left: 596, top: 496 });
  });
});

describe("shell layout", () => {
  it("picks sheet, drawer or dock by window size", () => {
    expect(shellLayout(360, 740)).toBe("sheet");
    expect(shellLayout(390, 844)).toBe("sheet");
    expect(shellLayout(768, 1024)).toBe("drawer");
    expect(shellLayout(1199, 900)).toBe("drawer");
    expect(shellLayout(1280, 800)).toBe("dock");
    expect(shellLayout(1600, 470)).toBe("drawer");
  });

  it("limits the panel width, wider on large screens", () => {
    expect(panelWidthLimits(1280)).toEqual({ min: 280, max: 380, initial: 340 });
    expect(panelWidthLimits(1700)).toEqual({ min: 300, max: 440, initial: 372 });
    expect(clampWidth(100, panelWidthLimits(1280))).toBe(280);
    expect(clampWidth(500, panelWidthLimits(1700))).toBe(440);
  });

  it("snaps the sheet to the nearest height", () => {
    const stops = sheetStops(800, 90);
    expect(stops).toEqual({ peek: 90, half: 400, full: 792 });
    expect(nearestStop(200, stops)).toBe("peek");
    expect(nearestStop(300, stops)).toBe("half");
    expect(nearestStop(700, stops)).toBe("full");
  });
});

describe("touch gestures", () => {
  afterEach(() => vi.useRealTimers());

  function setup() {
    vi.useFakeTimers();
    let t = 0;
    const calls: string[] = [];
    const g = new TouchGestures(
      {
        tap: () => calls.push("tap"),
        doubleTap: () => calls.push("double"),
        longPress: () => calls.push("long"),
      },
      () => t,
    );
    return { g, calls, at: (ms: number) => (t = ms) };
  }

  it("tells tap, double tap and long press apart", () => {
    const { g, calls, at } = setup();
    g.down(10, 10, 1);
    g.up(10, 10, 1);
    at(200);
    g.down(12, 11, 2);
    g.up(12, 11, 2);
    expect(calls).toEqual(["tap", "double"]);
    at(1000);
    g.down(50, 50, 3);
    vi.advanceTimersByTime(600);
    g.up(50, 50, 3);
    expect(calls).toEqual(["tap", "double", "long"]);
  });

  it("drops a press that moves", () => {
    const { g, calls } = setup();
    g.down(10, 10, 1);
    g.move(40, 10, 1);
    vi.advanceTimersByTime(600);
    g.up(40, 10, 1);
    expect(calls).toEqual([]);
  });

  it("does not join taps that are far apart in time", () => {
    const { g, calls, at } = setup();
    g.down(10, 10, 1);
    g.up(10, 10, 1);
    at(800);
    g.down(10, 10, 2);
    g.up(10, 10, 2);
    expect(calls).toEqual(["tap", "tap"]);
  });
});

describe("empty map", () => {
  it("shows an empty folder with a way up", () => {
    const current = node();
    const children = { dirId: 7, total: 0, items: [], loading: false };
    expect(emptyModel(state({ phase: "ready", current, children }))).toEqual({
      title: "This folder is empty",
      detail: "/Users/x/dev",
      canGoUp: true,
    });
    expect(emptyModel(state({ phase: "ready", current, children: { ...children, loading: true } }))).toBeNull();
    expect(emptyModel(state({ phase: "ready", current, children: { ...children, total: 3 } }))).toBeNull();
  });
});

describe("selected place", () => {
  const palette = createPalette(MOCK_GROUPS, "light");
  const current = node({ id: 7, name: "dev", allocated: 10_000, path: "/Users/x/dev" });
  const info = node({
    id: 9,
    name: "src",
    allocated: 2500,
    logical: 2000,
    files: 3,
    dirs: 1,
    path: "/Users/x/dev/src",
    ancestors: [
      { id: 0, name: "/Users/x" },
      { id: 7, name: "dev" },
    ],
  });

  it("describes the selection with its share of the shown folder", () => {
    const m = placeModel(state({ current, selection: 9, selectionInfo: info, palette }))!;
    expect(m.name).toBe("src/");
    expect(m.size).toBe("2.50\u2009KB");
    expect(m.facts).toEqual(["25\u2009% of dev", "3 files", "1 folder"]);
    const file = placeModel(state({ current, selection: 9, selectionInfo: { ...info, name: "a.bin", kind: Kind.File }, palette }))!;
    expect(file.name).toBe("a.bin");
    expect(file.facts).toEqual(["25\u2009% of dev", "Other type", "2.00\u2009KB file size"]);
  });

  it("shows created and, for a folder, the last change inside it; a null time gives no row", () => {
    const now = new Date(2026, 11, 10, 12).getTime();
    const at = (y: number, m: number, d: number) => new Date(y, m, d, 12).getTime() / 1000;
    const dir = placeModel(state({ current, selection: 9, selectionInfo: { ...info, created: at(2024, 2, 12), modified: at(2026, 11, 3) }, palette }), now)!;
    expect(dir.dates).toEqual([
      { key: "Created", value: "12 Mar 2024" },
      { key: "Last change inside", value: "3 Dec 2026 · 7 days ago" },
    ]);
    const file = { ...info, kind: Kind.File, created: null, modified: at(2026, 11, 3) };
    expect(placeModel(state({ current, selection: 9, selectionInfo: file, palette }), now)!.dates).toEqual([
      { key: "Modified", value: "3 Dec 2026 · 7 days ago" },
    ]);
    expect(placeModel(state({ current, selection: 9, selectionInfo: { ...info, created: null, modified: null }, palette }), now)!.dates).toEqual([]);
  });

  it("shows the shown folder when nothing is selected", () => {
    const m = placeModel(state({ current, palette }))!;
    expect(m.name).toBe("dev/");
    expect(m.facts).toEqual(["1,200 files", "80 folders"]);
  });

  it("waits for the details of the selection", () => {
    expect(placeModel(state({ selection: 9, selectionInfo: node({ id: 8 }) }))).toBeNull();
  });
});

describe("disk", () => {
  const volume = { total: 995_000_000_000, free: 95_600_000_000 };
  const used = volume.total - volume.free;
  const sum = (d: { place: number; other: number; free: number }) => d.place + d.other + d.free;

  it("gives a sub-folder its part, the rest of the used space and the free space", () => {
    const d = diskSplit(volume, 393_000_000_000);
    expect(d.place).toBeCloseTo(393 / 995);
    expect(d.other).toBeCloseTo((used - 393_000_000_000) / volume.total);
    expect(d.free).toBeCloseTo(95.6 / 995);
    expect(sum(d)).toBeCloseTo(1);
  });

  it("fills the used space with the root of / and keeps the true free part when the scan is larger", () => {
    const d = diskSplit(volume, 1_200_000_000_000);
    expect(d.place).toBeCloseTo(used / volume.total);
    expect(d.other).toBe(0);
    expect(d.free).toBeCloseTo(95.6 / 995);
    expect(sum(d)).toBeCloseTo(1);
    expect(diskSplit(volume, used).other).toBe(0);
  });

  it("keeps a tiny folder above zero, and never goes below zero or past the disk", () => {
    const d = diskSplit(volume, 4096);
    expect(d.place).toBeGreaterThan(0);
    expect(d.place).toBeLessThan(1e-6);
    expect(diskSplit(volume, 0).place).toBe(0);
    const odd = diskSplit({ total: 100, free: 150 }, 50);
    expect(odd).toEqual({ place: 0, other: 0, set: 0, free: 1 });
  });

  it("names the parts and the free space", () => {
    const d = diskModel(status({ volume: { total: 1_000_000_000_000, free: 100_000_000_000 } }), 250_000_000_000)!;
    expect(d.place).toBeCloseTo(0.25);
    expect(d.other).toBeCloseTo(0.65);
    expect([d.freeText, d.totalText]).toEqual(["100\u2009GB", "1.00\u2009TB"]);
    expect(d.title).toMatch(/^On map 250\u2009GB · other used 650\u2009GB · free 100\u2009GB of 1.00\u2009TB$/);
    expect(diskModel(status(), 1)).toBeNull();
  });

  it("moves the same disk bar to the bottom sheet on a phone and back on resize", () => {
    const store = createStore(state({ shell: "dock", status: status({ volume }) }));
    const bar = document.createElement("footer");
    const head = document.createElement("div");
    const box = document.createElement("span");
    const map = document.createElement("span");
    bar.append(box, map);
    mountFreeSpace(box, store, head);
    const disk = bar.querySelector(".disk-bar")!;
    expect(disk).not.toBeNull();
    store.update({ shell: "sheet" });
    expect(head.querySelector(".disk-bar")).toBe(disk);
    expect(bar.querySelector(".disk-bar")).toBeNull();
    store.update({ shell: "drawer" });
    expect(map.previousElementSibling).toBe(box);
    expect(head.childElementCount).toBe(0);
  });

  it("uses the open folder, independent of the selected item", () => {
    const store = createStore(state({ status: status({ volume }), current: node({ id: 0, allocated: 393_000_000_000 }) }));
    const box = document.createElement("span");
    mountFreeSpace(box, store);
    const parts = [...box.querySelectorAll(".disk-bar i")] as HTMLElement[];
    expect(parts.map((p) => p.className)).toEqual(["is-map", "is-other", "is-free"]);
    expect(Number(parts[0]!.style.getPropertyValue("--share"))).toBeCloseTo(393e9 / volume.total);
    expect(Number(parts[1]!.style.getPropertyValue("--share"))).toBeCloseTo((used - 393e9) / volume.total);
    expect(box.querySelector(".free-text")!.textContent).toBe("Free 95.6\u2009GB");
    store.update({ selection: 2, selectionInfo: node({ id: 2, allocated: 1e9 }) });
    expect(box.querySelector(".map-text")!.textContent).toBe("On map 393\u2009GB");
    store.update({ current: node({ id: 3, allocated: 100e9 }) });
    expect(box.querySelector(".map-text")!.textContent).toBe("On map 100\u2009GB");
    expect(box.hidden).toBe(false);
    store.update({ status: status() });
    expect(box.hidden).toBe(true);
  });
});

describe("free space in the status line", () => {
  it("allocates marks by path, without counting an excluded item or a similarly named sibling", () => {
    const current = node({ id: 2, path: "C:/work/build", allocated: 200e9, ancestors: [{ id: 0, name: "C:/" }, { id: 1, name: "work" }] });
    const set = {
      scanId: 1, revision: 1, places: 2, present: 2, allocated: 50e9, files: 2, kept: 0, warnings: [],
      members: [
        { entry: 1, id: 3, path: "C:/work/build/tmp", allocated: 30e9, kept: [], files: 1, keptAllocated: 0, isDir: true, changed: null },
        { entry: 2, id: 4, path: "C:/work/build2", allocated: 20e9, kept: [], files: 1, keptAllocated: 0, isDir: true, changed: null },
      ],
    } as SetView;
    const here = state({ current, status: status({ volume: { total: 1e12, free: 1e11 } }), deleteSet: set });
    const box = document.createElement("span");
    mountFreeSpace(box, createStore(here));
    const fraction = (selector: string) => Number(box.querySelector<HTMLElement>(selector)!.style.getPropertyValue("--marked"));
    expect(fraction(".is-map")).toBeCloseTo(30 / 200);
    expect(fraction(".is-other")).toBeCloseTo(20 / 700);
    expect(box.querySelector(".after-text")!.textContent).toBe("after deleting 150\u2009GB");
    expect(markedHere({ ...here, sheet: "set" })).toBe(50e9);
    const tree = { ...set, allocated: 250e9, members: [{ ...set.members[0]!, id: 1, path: "C:/work", allocated: 250e9, kept: [
      { entry: 4, id: 3, path: "C:/work/build/save", allocated: 20e9, files: 1, changed: null, unsure: null },
      { entry: 5, id: 4, path: "C:/work/build2/save", allocated: 20e9, files: 1, changed: null, unsure: null },
    ] }] } as SetView;
    expect(markedHere({ ...here, deleteSet: tree })).toBe(180e9);
    expect(markedHere({ ...here, current: { ...current, path: "C:/work/build/save/nested" }, deleteSet: tree })).toBe(0);
  });

  it("adds the part of the set and \"after deleting\" while the set has items in the last scan", () => {
    const disk = { total: 1000e9, free: 100e9 };
    const set = (present: number, allocated: number) => ({ scanId: 1, revision: 1, places: present, present, allocated, files: 1, kept: 0, members: [], warnings: [] }) as SetView;
    const store = createStore(state({ status: status({ volume: disk }), deleteSet: set(0, 0) }));
    const box = document.createElement("span");
    mountFreeSpace(box, store);
    const after = box.querySelector<HTMLElement>(".after-text")!;
    expect(after.hidden).toBe(true);
    store.update({ deleteSet: set(3, 50e9) });
    const parts = [...box.querySelectorAll<HTMLElement>(".disk-bar i")].map((p) => Number(p.style.getPropertyValue("--share")));
    expect(parts.map((p) => Math.round(p * 1000))).toEqual([457, 443, 100]);
    expect(Number(box.querySelector<HTMLElement>(".is-map")!.style.getPropertyValue("--marked"))).toBeCloseTo(50 / 456.7);
    expect(after.hidden).toBe(false);
    expect(after.textContent).toBe("after deleting 150\u2009GB");
    expect(box.querySelector(".free-text")!.textContent).toBe("Free 100\u2009GB");
    expect(box.title).toContain("marked to delete 50.0\u2009GB");
  });
});

describe("the place block keeps its slots", () => {
  const dir = node({ id: 7, name: "dev", path: "/Users/x/dev", ancestors: [{ id: 0, name: "/Users/x" }], created: 1_700_000_000_000, modified: 1_760_000_000_000 });
  const folder = node({ id: 8, name: "build", path: "/Users/x/dev/build", allocated: 600_000_000, deletable: true, ancestors: [{ id: 0, name: "/Users/x" }, { id: 7, name: "dev" }] });
  const file = node({ id: 9, name: "a.bin", path: "/Users/x/dev/a.bin", kind: Kind.File, files: 0, dirs: 0, deletable: true, ancestors: [{ id: 0, name: "/Users/x" }, { id: 7, name: "dev" }] });
  const pathOf: Record<number, string> = { 7: "/Users/x/dev", 8: "/Users/x/dev/build", 9: "/Users/x/dev/a.bin" };
  const breakdown = { id: 8, scanId: 1, groups: [{ group: 0, bytes: 100, files: 1 }], total: 100 } as never;

  const setOf = (places: number[], kept: number[] = []): SetView => ({
    scanId: 1,
    revision: 1,
    places: places.length,
    present: places.length,
    allocated: 1000,
    files: 10,
    kept: kept.length,
    members: places.map((id, i) => ({
      entry: i + 1,
      path: pathOf[id] ?? `/Users/x/${id}`,
      id,
      isDir: true,
      allocated: 1000,
      files: 10,
      keptAllocated: 0,
      changed: null,
      kept: kept.map((k, j) => ({ entry: 100 + j, path: pathOf[k] ?? `/Users/x/${k}`, id: k, allocated: 1, files: 1, changed: null, unsure: null })),
    })),
    warnings: [],
  });

  /** What the block is made of, without the texts: the same slots in every state, so it has the same height. */
  const slots = (box: HTMLElement) => ({
    hidden: box.hidden,
    parts: [...box.children].map((c) => c.className.replace(/\bis-\w+\b/g, "").trim()),
    row: [...box.querySelector(".place-row")!.children].map((c) => c.className.replace(/\bis-\w+\b/g, "").trim()),
    lines: [...box.querySelectorAll(".place-facts, .place-dates")].map((l) => l.textContent !== ""),
  });

  it("renders the same slots for a place, a selected folder, a selected file, no dates and a selection that loads", () => {
    for (const deleteEnabled of [false, true]) {
      const base = { status: status({ deleteEnabled }), current: dir };
      const store = createStore(state(base));
      const box = document.createElement("div");
      mountPlace(box, store, {} as never, true);
      const first = slots(box);
      expect(first.hidden).toBe(false);
      expect(first.parts).toEqual(["folio-head", "place-head", "place-facts", "place-dates", "whatis", "place-row", "link-button folio-parent"]);
      expect(first.row).toEqual(["place-actions", "delete-state", "link-button delete-now"]);
      expect(first.lines).toEqual([true, true]);
      const states: Partial<AppState>[] = [
        { selection: 8, selectionInfo: folder, placeBreakdown: breakdown },
        { selection: 8, selectionInfo: folder, placeBreakdown: null },
        { selection: 9, selectionInfo: file, placeBreakdown: null },
        { selection: 9, selectionInfo: { ...file, created: null, modified: null } },
        { selection: 8, selectionInfo: null, placeBreakdown: null },
        { selection: null, selectionInfo: null },
        { selection: 8, selectionInfo: folder, colour: "age", placeBreakdown: breakdown },
        { selection: 8, selectionInfo: folder, deleteSet: setOf([]) },
        { selection: 8, selectionInfo: folder, deleteSet: setOf([8]) },
        { selection: 9, selectionInfo: file, deleteSet: setOf([7]) },
        { selection: 9, selectionInfo: file, deleteSet: setOf([7], [9]) },
        { selection: 9, selectionInfo: file, deleteSet: setOf([7]), setDeletion: { phase: "removing", progress: null, message: null } },
        { selection: null, selectionInfo: null, deleteSet: setOf([7]), sheet: "set" },
        { deleteSet: null, setDeletion: null, sheet: "disk" },
      ];
      for (const patch of states) {
        store.update(patch);
        expect(slots(box)).toEqual(first);
      }
    }
  });

  /** The visible parts of the row of actions. */
  const rowOf = (box: HTMLElement) => {
    const visible = (sel: string) => {
      const e = box.querySelector<HTMLElement>(sel);
      return !!e && !e.hidden && !e.closest("[hidden]");
    };
    const toggle = box.querySelector<HTMLButtonElement>(".set-toggle")!;
    return {
      toggle: visible(".set-toggle") ? `${toggle.querySelector(".set-sign")!.className.replace("set-sign is-", "")}${toggle.disabled ? " disabled" : ""}` : null,
      pressed: toggle.getAttribute("aria-pressed"),
      reveal: visible(".place-reveal"),
      deleteNow: visible(".delete-now"),
    };
  };

  it("shows the toggle by the state of the place, Reveal, and Delete now only for a selection that may be deleted", () => {
    const on = status({ deleteEnabled: true });
    const store = createStore(state({ status: on, current: dir, deleteSet: setOf([]) }));
    const box = document.createElement("div");
    mountPlace(box, store, {} as never, true);
    // The shown folder: not deletable here, so no toggle and no Delete now.
    expect(rowOf(box)).toEqual({ toggle: null, pressed: "false", reveal: true, deleteNow: false });
    store.update({ selection: 8, selectionInfo: folder });
    expect(rowOf(box)).toEqual({ toggle: "none", pressed: "false", reveal: true, deleteNow: true });
    store.update({ deleteSet: setOf([8]) });
    expect(rowOf(box)).toEqual({ toggle: "in", pressed: "true", reveal: true, deleteNow: true });
    store.update({ deleteSet: setOf([7]), selection: 9, selectionInfo: file });
    expect(rowOf(box)).toEqual({ toggle: "through", pressed: "true", reveal: true, deleteNow: true });
    store.update({ deleteSet: setOf([7], [9]) });
    expect(rowOf(box)).toEqual({ toggle: "kept", pressed: "false", reveal: true, deleteNow: true });
    // While a delete runs the toggle and Delete now stay in view, off; a press says why they wait.
    store.update({ setDeletion: { phase: "removing", progress: null, message: null } });
    expect(rowOf(box)).toEqual({ toggle: "kept", pressed: "false", reveal: true, deleteNow: true });
    expect(box.querySelector(".set-toggle")!.getAttribute("aria-disabled")).toBe("true");
    expect(box.querySelector(".delete-now")!.getAttribute("aria-disabled")).toBe("true");
    expect((box.querySelector(".delete-now") as HTMLElement).title).toBe("Wait for the delete to finish.");
    store.update({ setDeletion: null, status: status({ deleteEnabled: false, revealEnabled: false }) });
    expect(rowOf(box)).toEqual({ toggle: null, pressed: "false", reveal: false, deleteNow: false });
  });

  it("gives every state to the one toggle, with its words in the title", () => {
    const calls: string[] = [];
    const controller = { set: { toggle: (id: number) => void calls.push(`toggle ${id}`) } };
    const store = createStore(state({ status: status({ deleteEnabled: true }), current: dir, deleteSet: setOf([]), selection: 8, selectionInfo: folder }));
    const box = document.createElement("div");
    mountPlace(box, store, controller as never, true);
    const toggle = box.querySelector<HTMLButtonElement>(".set-toggle")!;
    expect(toggle.textContent).toBe("Mark to deleteM");
    expect(toggle.title).toBe("Not marked to delete. Mark build to delete (M)");
    toggle.click();
    store.update({ deleteSet: setOf([7]), selection: 9, selectionInfo: file });
    expect(toggle.title).toBe("Marked to delete with its folder. Exclude a.bin (M)");
    expect(toggle.textContent).toBe("Marked to deleteM");
    toggle.click();
    store.update({ deleteSet: setOf([7], [9]) });
    expect(toggle.title).toBe("Excluded. Mark a.bin to delete (M)");
    expect(toggle.textContent).toBe("Mark to deleteM");
    expect(calls).toEqual(["toggle 8", "toggle 9"]);
  });

  it("knows when the details of the selection are on the way, and the size of an item from the index", () => {
    expect(selectionPending(state({ selection: 8, selectionInfo: null }))).toBe(true);
    expect(selectionPending(state({ selection: 8, selectionInfo: file }))).toBe(true);
    expect(selectionPending(state({ selection: 8, selectionInfo: folder }))).toBe(false);
    expect(selectionPending(state({ selection: null }))).toBe(false);
    const row = { id: 9, name: "a.bin", kind: Kind.File, allocated: 42, logical: 40, files: 1, group: 0, created: null, modified: null };
    const s = state({ children: { dirId: 7, total: 1, items: [row], loading: false } });
    expect(knownSize(s, 9)).toBe(42);
    expect(knownSize(s, 10)).toBeNull();
  });

  it("keeps the previous details while the selected item loads, then swaps once", () => {
    vi.useFakeTimers();
    try {
      const store = createStore(state({ status: status(), current: dir }));
      const box = document.createElement("div");
      mountPlace(box, store, {} as never, true);
      const before = box.innerHTML;
      store.update({ selection: 8, selectionInfo: null });
      expect(box.hidden).toBe(false);
      expect(box.innerHTML).toBe(before);
      expect(box.querySelector("h2")!.textContent).toBe("dev/");
      store.update({ selectionInfo: folder });
      expect(box.querySelector("h2")!.textContent).toBe("build/");
      expect(box.querySelector(".place-size")!.textContent).toBe("600\u2009MB");
      const shown = box.innerHTML;
      store.update({ selection: 9, selectionInfo: null });
      vi.advanceTimersByTime(STALE_MS - 1);
      expect(box.innerHTML).toBe(shown);
      store.update({ selection: null, selectionInfo: null });
      expect(box.querySelector("h2")!.textContent).toBe("dev/");
      expect(box.classList.contains("is-stale")).toBe(false);
    } finally {
      vi.useRealTimers();
    }
  });

  it("shows the size from the index and quiets the old figures when the details are late", () => {
    vi.useFakeTimers();
    try {
      const row = { id: 9, name: "a.bin", kind: Kind.File, allocated: 3_000_000, logical: 3_000_000, files: 1, group: 0, created: null, modified: null };
      const store = createStore(state({ status: status(), current: dir, children: { dirId: 7, total: 1, items: [row], loading: false } }));
      const box = document.createElement("div");
      mountPlace(box, store, {} as never, true);
      store.update({ selection: 8, selectionInfo: folder });
      const facts = box.querySelector(".place-facts")!.textContent;
      store.update({ selection: 9, selectionInfo: null });
      vi.advanceTimersByTime(STALE_MS);
      expect(box.classList.contains("is-stale")).toBe(true);
      expect(box.hidden).toBe(false);
      expect(box.querySelector(".place-size")!.textContent).toBe("3.00\u2009MB");
      expect(box.querySelector("h2")!.textContent).toBe("a.bin");
      expect(box.querySelector(".place-facts")!.textContent).toBe(facts);
      store.update({ selectionInfo: file });
      expect(box.classList.contains("is-stale")).toBe(false);
      expect(box.querySelector(".place-facts")!.textContent).toContain("file size");
    } finally {
      vi.useRealTimers();
    }
  });

  it("never shows the size of an older pending selection for a newer one", () => {
    vi.useFakeTimers();
    try {
      const rowA = { id: 9, name: "a.bin", kind: Kind.File, allocated: 3_000_000, logical: 3_000_000, files: 1, group: 0, created: null, modified: null };
      const rowB = { ...rowA, id: 10, name: "b.bin", allocated: 5_000_000 };
      const store = createStore(state({ status: status(), current: dir, children: { dirId: 7, total: 2, items: [rowA, rowB], loading: false } }));
      const box = document.createElement("div");
      mountPlace(box, store, {} as never, true);
      store.update({ selection: 8, selectionInfo: folder });
      store.update({ selection: 9, selectionInfo: null });
      vi.advanceTimersByTime(STALE_MS);
      expect(box.querySelector(".place-size")!.textContent).toBe("3.00\u2009MB");
      store.update({ selection: 10 });
      expect(box.querySelector(".place-size")!.textContent).toBe("5.00\u2009MB");
      expect(box.querySelector("h2")!.textContent).toBe("b.bin");
      store.update({ selection: 11 });
      expect(box.querySelector(".place-size")!.textContent).not.toContain("5.00");
    } finally {
      vi.useRealTimers();
    }
  });

  it("gives each known date a line of its own, in one form: Created, then Modified or Last change inside", () => {
    const store = createStore(state({ status: status(), current: node({ created: null, modified: null }) }));
    const box = document.createElement("div");
    mountPlace(box, store, {} as never, true);
    const lines = () => [...box.querySelectorAll(".place-dates > .date-line")].map((l) => l.textContent);
    expect(box.querySelector(".place-dates")!.textContent).toBe("\u00a0");
    store.update({ current: dir });
    expect(lines()).toHaveLength(2);
    expect(lines()[0]).toMatch(/^Created \d/);
    expect(lines()[1]).toMatch(/^Last change inside \d/);
    expect((box.querySelector(".place-dates") as HTMLElement).title).toBe(lines().join("\n"));
    store.update({ selection: 9, selectionInfo: { ...dir, id: 9, kind: Kind.File, name: "a.o", ancestors: [...dir.ancestors, { id: dir.id, name: dir.name }] } });
    expect(lines()[1]).toMatch(/^Modified \d/);
  });
});

describe("delete in the panel", () => {
  const item = node({ id: 9, name: "build", path: "/Users/x/dev/build", deletable: true });
  const on = status({ deleteEnabled: true });
  const progress = (patch: Partial<DeleteProgress> = {}): DeleteProgress => ({
    state: "removing",
    id: 9,
    scanId: 1,
    path: "/Users/x/dev/build",
    total: { files: 1200, bytes: 2_500_000_000 },
    removed: { files: 300, bytes: 600_000_000 },
    current: "obj",
    errors: 0,
    messages: [],
    problem: null,
    result: null,
    rescan: false,
    elapsedMs: 900,
    ...patch,
  });
  const deletion = (phase: Deletion["phase"], patch: Partial<Deletion> = {}): Deletion => ({
    phase,
    name: "build",
    path: "/Users/x/dev/build",
    progress: null,
    message: null,
    ...patch,
  });

  it("offers Delete only when delete is on and the selection may be deleted", () => {
    expect(deleteModel(state({ status: on, selection: 9, selectionInfo: item })).canDelete).toBe(true);
    expect(deleteModel(state({ status: status(), selection: 9, selectionInfo: item })).canDelete).toBe(false);
    // Nothing selected: the shown folder, as the set toggle; never the scan root.
    expect(deleteModel(state({ status: on, selection: null, current: item })).canDelete).toBe(true);
    expect(deleteModel(state({ status: on, selection: null, current: { ...item, ancestors: [] } })).canDelete).toBe(false);
    expect(deleteModel(state({ status: on, selection: 9, selectionInfo: { ...item, ancestors: [] } })).canDelete).toBe(false);
    expect(deleteModel(state({ status: on, selection: 9, selectionInfo: { ...item, deletable: false, protected: "the home folder" } })).canDelete).toBe(false);
    expect(deleteModel(state({ status: on, selection: 9, selectionInfo: { ...item, id: 8 } })).canDelete).toBe(false);
    expect(deleteModel(state({ status: on, selection: 9, selectionInfo: item, deletion: deletion("confirming") })).canDelete).toBe(false);
    expect(deleteModel(state({ status: on, selection: 9, selectionInfo: item, deletion: deletion("cancelled") })).canDelete).toBe(true);
  });

  it("says each state in one plain line", () => {
    expect(deleteLine(deletion("asking")).before).toBe("Confirm in the system dialog.");
    expect(deleteLine(deletion("confirming")).before).toBe("Confirm in the system dialog.");
    const removing = deleteLine(deletion("removing", { progress: progress() }));
    expect([removing.before, removing.name, removing.after]).toEqual(["Deleting ", "build", ": 300 of 1,200 files, 600\u2009MB of 2.50\u2009GB"]);
    const done = deleteLine(deletion("done", { progress: progress({ state: "done", removed: { files: 1200, bytes: 2_500_000_000 } }) }));
    expect([done.before, done.name, done.after, done.tone]).toEqual(["Deleted ", "build", ": 2.50\u2009GB, 1,200 files.", "quiet"]);
    expect(deleteLine(deletion("cancelled")).before).toBe("Cancelled. Nothing was deleted.");
    const refused = deleteLine(deletion("refused", { message: "the item on disk is not the one in the tree" }));
    expect(refused.before).toBe("Not deleted: the item on disk is not the one in the tree");
    expect(refused.tone).toBe("error");
    const partial = deleteLine(
      deletion("failed", {
        progress: progress({ state: "failed", errors: 2, rescan: true, messages: ["a/x: Permission denied", "a: Directory not empty"] }),
      }),
    );
    expect(partial.tone).toBe("error");
    expect([partial.before, partial.name, partial.after]).toEqual(["2 items could not be deleted from ", "build", ". A full scan runs to show what is left."]);
    expect(partial.details).toEqual(["a/x: Permission denied", "a: Directory not empty"]);
  });

  it("shows Delete now and the state line in the row of actions, names in the serif span, as text only", () => {
    const evil = { ...item, name: EVIL };
    const store = createStore(state({ status: on, current: node(), selection: 9, selectionInfo: evil }));
    const box = document.createElement("div");
    mountPlace(box, store, {} as never, true);
    const button = [...box.querySelectorAll("button")].find((b) => b.textContent === "Delete now…")!;
    expect(button.hidden).toBe(false);
    expect(button.title).toBe(`Delete ${EVIL}/ forever. A system dialog asks first (⌘⌫)`);
    const line = box.querySelector(".delete-state") as HTMLElement;
    const actions = box.querySelector(".place-actions") as HTMLElement;
    // The line of a delete takes the place of the toggle and Reveal in a row that is always there: the index below does not move.
    expect(line.parentElement!.classList.contains("place-row")).toBe(true);
    expect(line.hidden).toBe(true);
    expect(actions.hidden).toBe(false);
    expect(line.textContent!.trim()).toBe("");
    store.update({ deletion: deletion("removing", { name: EVIL, progress: progress() }) });
    // In view, off: a press says to wait.
    expect(button.hidden).toBe(false);
    expect(button.getAttribute("aria-disabled")).toBe("true");
    expect(line.hidden).toBe(false);
    expect(actions.hidden).toBe(true);
    expect(line.querySelector(".name")!.textContent).toBe(EVIL);
    expect(line.querySelector("img")).toBeNull();
    store.update({ deletion: deletion("failed", { message: "it changed" }) });
    expect(line.classList.contains("is-error")).toBe(true);
    store.update({ status: status() });
    expect(button.hidden).toBe(true);
  });

  it("starts the single delete from Delete now, with the id of the place of the block", () => {
    const calls: unknown[][] = [];
    const store = createStore(state({ status: on, current: node(), selection: 9, selectionInfo: item }));
    const box = document.createElement("div");
    mountPlace(box, store, { itemDelete: { start: (...args: unknown[]) => void calls.push(args) } } as never, true);
    const link = box.querySelector<HTMLButtonElement>(".delete-now")!;
    link.click();
    // Nothing selected: the shown folder.
    store.update({ selection: null, selectionInfo: null, current: { ...item, id: 7, name: "dev" } });
    expect(link.hidden).toBe(false);
    link.click();
    // The scan root: no link.
    store.update({ current: { ...item, id: 0, ancestors: [] } });
    expect(link.hidden).toBe(true);
    expect(calls).toEqual([[9], [7]]);
  });
});

describe("the place block after a click on the selected row, and its Reveal", () => {
  afterEach(() => vi.useRealTimers());

  it("keeps its content for the time of a double click after the selection was cleared, then shows the shown folder", () => {
    vi.useFakeTimers();
    const store = createStore(state({ status: status({ deleteEnabled: true }), current: node(), selection: 9, selectionInfo: node({ id: 9, name: "build", deletable: true }) }));
    const box = document.createElement("div");
    mountPlace(box, store, {} as never, true);
    const name = () => box.querySelector(".place-name")!.textContent;
    expect(name()).toBe("build/");
    holdPlace(450);
    store.update({ selection: null, selectionInfo: null });
    expect(name()).toBe("build/");
    vi.advanceTimersByTime(450);
    expect(name()).toBe(`${node().name}/`);
  });

  it("swaps at once to a folder entered during the hold, with nothing in between", () => {
    vi.useFakeTimers();
    const store = createStore(state({ status: status({ deleteEnabled: true }), current: node(), selection: 9, selectionInfo: node({ id: 9, name: "build", deletable: true }) }));
    const box = document.createElement("div");
    mountPlace(box, store, {} as never, true);
    const seen: string[] = [];
    new MutationObserver(() => seen.push(box.querySelector(".place-name")!.textContent ?? "")).observe(box, { subtree: true, childList: true, characterData: true });
    holdPlace(450);
    store.update({ selection: null, selectionInfo: null });
    store.update({ current: node({ id: 9, name: "build", path: "/Users/x/dev/build" }) });
    vi.advanceTimersByTime(450);
    expect(box.querySelector(".place-name")!.textContent).toBe("build/");
    expect(seen.every((t) => t === "build/")).toBe(true);
  });

  it("gives up the word Reveal only when its row would overflow", () => {
    const store = createStore(state({ status: status({ deleteEnabled: true }), current: node(), selection: 9, selectionInfo: node({ id: 9, deletable: true }) }));
    const box = document.createElement("div");
    mountPlace(box, store, {} as never, true);
    const actions = box.querySelector<HTMLElement>(".place-actions")!;
    let content = 200;
    Object.defineProperty(actions, "scrollWidth", { get: () => content });
    Object.defineProperty(actions, "clientWidth", { get: () => 238 });
    store.update({ selectionInfo: node({ id: 9, deletable: true, name: "a" }) });
    expect(box.querySelector(".place-row")!.classList.contains("is-tight")).toBe(false);
    content = 269;
    store.update({ selectionInfo: node({ id: 9, deletable: true, name: "b" }) });
    expect(box.querySelector(".place-row")!.classList.contains("is-tight")).toBe(true);
    const css = readFileSync(join(__dirname, "../src/styles/layout.css"), "utf8");
    expect(css).toContain(".place-row.is-tight .place-reveal .label");
    expect(css).not.toContain("@container place (max-width: 380px)");
  });
});

describe("one home for Reveal and Names", () => {
  it("has Reveal with its word in the row of the place block, and no other Reveal there", () => {
    const store = createStore(state({ status: status({ deleteEnabled: true }), current: node(), selection: 9, selectionInfo: node({ id: 9, deletable: true }) }));
    const box = document.createElement("div");
    const calls: (number | null)[] = [];
    mountPlace(box, store, { reveal: (id: number) => void calls.push(id) } as never, true);
    const reveals = [...box.querySelectorAll<HTMLElement>("button")].filter((b) => /reveal/i.test(`${b.textContent} ${b.title}`));
    expect(reveals.map((b) => b.textContent)).toEqual(["Reveal"]);
    expect(reveals[0]!.closest(".place-row")).not.toBeNull();
    expect(reveals[0]!.title).toBe("Reveal in Finder (R)");
    reveals[0]!.click();
    expect(calls).toEqual([9]);
    // Open as map and Copy path have their homes in the map, the index, the folder menu and the command list.
    expect(box.querySelector('[aria-label="Open as map"], [aria-label="Copy path"]')).toBeNull();
  });

  it("has the Names switch with its key in the legend band", () => {
    const store = createStore(state({ phase: "ready", labels: true }));
    const names = el("button") as HTMLButtonElement;
    const calls: string[] = [];
    const parts = { mode: el("div"), classes: el("ul"), signs: el("ul"), scale: el("figure"), names };
    mountLegend(parts, store, { setColour: () => undefined, setKeyFocus: () => undefined, toggleLabels: () => void calls.push("labels") } as never);
    expect(names.getAttribute("aria-pressed")).toBe("true");
    expect(names.title).toBe("Hide the names on the map (L)");
    names.click();
    expect(calls).toEqual(["labels"]);
    store.update({ labels: false });
    expect(names.getAttribute("aria-pressed")).toBe("false");
    store.update({ phase: "waiting" });
    expect(names.disabled).toBe(true);
  });
});

describe("sheet frame", () => {
  it("divides the frame into lettered columns and numbered rows", () => {
    const g = sheetGrid(1120, 840);
    expect(g.letters).toEqual(["A", "B", "C", "D", "E", "F", "G", "H"]);
    expect(g.numbers).toEqual(["1", "2", "3", "4", "5", "6"]);
    expect(g.columns.at(-1)).toBe(1120);
    expect(sheetGrid(300, 200).letters).toEqual(["A", "B"]);
  });

  it("gives the extent of a block in surface pixels", () => {
    expect(extentOf(sampleLayout(), 1, { width: 400, height: 100 })).toEqual({ x0: 4, x1: 244, y0: 16, y1: 98 });
    expect(extentOf(sampleLayout(), 0, { width: 400, height: 100 })).toBeNull();
    expect(extentOf(null, 1, { width: 400, height: 100 })).toBeNull();
  });
});

describe("locator", () => {
  const layout = sampleLayout();
  const pointer = { x: 0, y: 0 };
  const root = node({ id: 0, name: "/Users/x", path: "/Users/x", ancestors: [], allocated: 9_000_000 });
  const dir = node({ id: 1, name: "dir", path: "/Users/x/dir", ancestors: [{ id: 0, name: "/Users/x" }] });
  const file = node({
    id: 3,
    kind: Kind.File,
    name: "a.jpg",
    path: "/Users/x/dir/a.jpg",
    allocated: 134_000_000,
    ancestors: [
      { id: 0, name: "/Users/x" },
      { id: 1, name: "dir" },
    ],
  });
  const line = (m: ReturnType<typeof locatorModel>) => {
    const model = m as LocatorModel;
    return [...model.segments.map((s) => (s.sep ? "/" : "") + s.text), (model.name.sep ? "/" : "") + model.name.text].join("");
  };

  it("cuts the path of a node into folders; the parts above the scan root have no node", () => {
    expect(nodeTrail(file)).toEqual([
      { text: "Users", id: null },
      { text: "x", id: 0 },
      { text: "dir", id: 1 },
      { text: "a.jpg", id: 3 },
    ]);
    expect(nodeTrail(node({ id: 0, name: "/", path: "/", ancestors: [] }))).toEqual([{ text: "/", id: 0 }]);
  });

  it.each([
    ["E:/dev/Archive", "E:/dev/Archive"],
    ["E:\\dev\\Archive", "E:/dev/Archive"],
    ["C:/", "C:/"],
    ["\\\\server\\share\\folder", "//server/share/folder"],
    ["/Users/x/a\\b", "/Users/x/a\\b"],
    ["/C:/a", "/C:/a"],
  ])("keeps the path prefix of %s before and after the scan", (path, expected) => {
    const current = node({ id: 0, name: path, path, ancestors: [] });
    const ready = locatorModel(state({ current })) as LocatorModel;
    expect(line(ready)).toBe(expected);
    expect(ready.path).toBe(path);
    expect(line(locatorModel(state({ phase: "waiting", status: { rootPath: path } as never })))).toBe(expected);
  });

  it("shows the current place with its size when nothing is in focus", () => {
    const m = locatorModel(state({ current: root })) as LocatorModel;
    expect(m.mode).toBe("place");
    expect(line(m)).toBe("/Users/x");
    expect(m.size).toBe("9.00\u2009MB");
    expect(m.segments.map((s) => s.link)).toEqual([false]);
    expect(m.name.link).toBe(false);
  });

  it("follows the pointer down to the item under it, once its details are known", () => {
    const hover = { id: 3, slot: 3, source: "map" as const, pointer };
    expect(locatorModel(state({ current: root, layout, hover }))).toBe("pending");
    expect(locatorModel(state({ current: root, layout, hover, hoverInfo: dir }))).toBe("pending");
    const m = locatorModel(state({ current: root, layout, hover, hoverInfo: file })) as LocatorModel;
    expect(m.mode).toBe("hover");
    expect(line(m)).toBe("/Users/x/dir/a.jpg");
    expect(m.segments.map((s) => s.act)).toEqual([null, null, "select"]);
    // The item under the pointer is in the shown folder: a click selects it.
    expect(m.name).toMatchObject({ isDir: false, link: true, act: "select" });
    expect(m.size).toBe("134\u2009MB");
    expect(m.path).toBe("/Users/x/dir/a.jpg");
  });

  it("names small items by their folder", () => {
    const hover = { id: -1, slot: 5, source: "map" as const, pointer };
    const m = locatorModel(state({ current: root, layout, hover, hoverInfo: dir })) as LocatorModel;
    expect(line(m)).toBe("/Users/x/dir/small items");
    expect(m.size).toBe("5.1% of map");
  });

  it("pins the selection and marks the selected folder", () => {
    const m = locatorModel(state({ current: root, selection: 1, selectionInfo: dir })) as LocatorModel;
    expect(m.mode).toBe("pinned");
    expect(m.name).toMatchObject({ text: "dir", isDir: true, link: true, selected: true });
    expect(locatorModel(state({ current: root, selection: 1 }))).toBe("pending");
  });

  it("shows the item under the pointer before the selection, and the selection when the pointer is off the map", () => {
    const pinned = state({ current: root, layout, selection: 1, selectionInfo: dir });
    const hover = { id: 3, slot: 3, source: "map" as const, pointer };
    const over = locatorModel({ ...pinned, hover, hoverInfo: file }) as LocatorModel;
    expect(over.mode).toBe("hover");
    expect(line(over)).toBe("/Users/x/dir/a.jpg");
    const off = locatorModel({ ...pinned, hover: null, hoverInfo: null }) as LocatorModel;
    expect(off.mode).toBe("pinned");
    expect(line(off)).toBe("/Users/x/dir");
    // A hover of the index is not a pointer on the map.
    expect((locatorModel({ ...pinned, hover: { id: 3, slot: 3, source: "list", pointer: null }, hoverInfo: file }) as LocatorModel).mode).toBe("pinned");
  });

  it("always puts a separator between the last folder and the name, in every mode", () => {
    const objects = node({ id: 5, name: "2f", path: "/Users/x/.git/objects/2f", ancestors: [{ id: 0, name: "/Users/x" }, { id: 4, name: ".git" }, { id: 6, name: "objects" }] });
    const blob = node({
      id: 9,
      kind: Kind.File,
      name: "2f7444a1b2c3d4e5f60718293a4b5c6d7e8f90",
      path: "/Users/x/.git/objects/2f/2f7444a1b2c3d4e5f60718293a4b5c6d7e8f90",
      ancestors: [...objects.ancestors, { id: 5, name: "2f" }],
    });
    const hover = { id: 9, slot: 3, source: "map" as const, pointer };
    const lines = [
      locatorModel(state({ current: root, selection: 9, selectionInfo: blob })),
      locatorModel(state({ current: root, layout, hover, hoverInfo: blob })),
      locatorModel(state({ current: root, selection: 5, selectionInfo: objects })),
    ] as LocatorModel[];
    for (const m of lines) {
      expect(m.segments.at(-1)!.text).toBe(m.name.text === "2f" ? "objects" : "2f");
      expect(m.name.sep).toBe(true);
    }
    expect(line(lines[0]!)).toBe("/Users/x/.git/objects/2f/2f7444a1b2c3d4e5f60718293a4b5c6d7e8f90");
    // Under the top of the disk the "/" of the root is the separator: not doubled, not lost.
    const top = node({ id: 0, name: "/", path: "/", ancestors: [] });
    const etc = node({ id: 1, name: "etc", path: "/etc", ancestors: [{ id: 0, name: "/" }] });
    const m = locatorModel(state({ current: top, selection: 1, selectionInfo: etc })) as LocatorModel;
    expect(line(m)).toBe("/etc");
    expect(m.name.sep).toBe(false);
  });

  it("draws the separator before the name as its own element, for a pinned file", () => {
    const blob = node({
      id: 9,
      kind: Kind.File,
      name: "2f7444",
      path: "/Users/x/objects/2f/2f7444",
      ancestors: [
        { id: 0, name: "/Users/x" },
        { id: 6, name: "objects" },
        { id: 5, name: "2f" },
      ],
    });
    const store = createStore(state({ current: root }));
    const nav = document.createElement("nav");
    mountLocator(nav, store, { navigateTo: async () => undefined } as never);
    store.update({ selection: 9, selectionInfo: blob });
    const name = nav.querySelector(".loc-name")!;
    expect(name.firstElementChild!.className).toBe("loc-sep");
    expect(name.textContent).toBe("/2f7444");
    expect(nav.querySelector(".loc-path")!.textContent!.endsWith("/2f")).toBe(true);
  });
});

describe("commands", () => {
  const fake = { navigateTo: vi.fn(), select: vi.fn() } as never;
  const children: ChildItem[] = [
    { id: 1, name: "node_modules", kind: Kind.Dir, allocated: 900, logical: 900, files: 9, group: -1, created: null, modified: null },
    { id: 2, name: "notes.txt", kind: Kind.File, allocated: 10, logical: 10, files: 1, group: 5, created: null, modified: null },
  ];
  const list = (patch: Partial<AppState> = {}) =>
    commandList(
      state({ phase: "ready", status: status(), current: node(), children: { dirId: 7, total: 2, items: children, loading: false }, ...patch }),
      fake,
      () => undefined,
      createStore(state()),
    );

  it("ends a folder name with a slash and writes its size as the index does", () => {
    const rows = list().filter((c) => c.section === "Go to");
    expect(rows.map((c) => c.label)).toEqual(["node_modules/", "notes.txt"]);
    expect(rows.map((c) => c.detail)).toEqual(["900\u2009B", "10\u2009B"]);
  });

  it("lists only the actions that apply", () => {
    const ids = list().filter((c) => c.section === "Actions").map((c) => c.id);
    expect(ids).toEqual(["up", "copy", "rescan", "folder-contents", "panel", "home", "sheet2", "labels", "colour", "theme"]);
    expect(list({ selection: 1 }).map((c) => c.id)).toContain("reveal");
  });

  it("offers each other colour mode; the next one has the key of the cycle", () => {
    const ruled = status({ rules: { revision: 1, state: "ready", errors: 0 } });
    const colours = (patch: Partial<AppState>) =>
      list(patch)
        .filter((c) => c.id.startsWith("colour"))
        .map((c) => [c.id, c.label]);
    // The Rules colour mode is gone, also on a server with rules.
    expect(colours({ status: ruled })).toEqual([["colour", "Colour the map by age"]]);
    expect(colours({ colour: "age" })).toEqual([["colour", "Colour the map by place"]]);
  });

  it("offers Stop the scan in place of Rescan while a scan runs", () => {
    const running = status({ state: "scanning", scanning: { files: 1, dirs: 1, allocated: 1, elapsedMs: 1 } });
    const ids = list({ status: running }).filter((c) => c.section === "Actions").map((c) => c.id);
    expect(ids).toContain("stop-scan");
    expect(ids).not.toContain("rescan");
  });

  it("finds children by name, prefix matches first", () => {
    const found = filterCommands(list(), "no");
    expect(found.map((c) => c.label)).toEqual(["node_modules/", "notes.txt"]);
    expect(filterCommands(list(), "modules").map((c) => c.label)).toEqual(["node_modules/"]);
    expect(filterCommands(list(), "copy").map((c) => c.id)).toEqual(["copy"]);
  });

  it("offers no command that would do nothing for a file directly in the shown folder", () => {
    const file = node({ id: 2, name: "notes.txt", kind: Kind.File, ancestors: [{ id: 0, name: "/Users/x" }, { id: 7, name: "dev" }] });
    const ids = list({ selection: 2, selectionInfo: file }).map((c) => c.id);
    expect(ids).not.toContain("open");
    expect(ids).not.toContain("deeper");
    expect(ids).not.toContain("parent");
    expect(ids).toContain("reveal");
    expect(ids).toContain("chain");
  });

  it("offers open, deeper and the holder for an item two levels down", () => {
    const deep = node({ id: 9, name: "a.txt", kind: Kind.File, ancestors: [{ id: 0, name: "/Users/x" }, { id: 7, name: "dev" }, { id: 8, name: "sub" }] });
    const s = state({ phase: "ready", current: node(), selection: 9, selectionInfo: deep });
    expect(canOpenSelection(s)).toBe(true);
    expect(canGoDeeper(s)).toBe(true);
    expect(holderTarget(s)).toBe(8);
    const folder = node({ id: 8, name: "sub", ancestors: [{ id: 0, name: "/Users/x" }, { id: 7, name: "dev" }] });
    const f = state({ phase: "ready", current: node(), selection: 8, selectionInfo: folder });
    expect(canOpenSelection(f)).toBe(true);
    expect(canGoDeeper(f)).toBe(true);
    expect(holderTarget(f)).toBeNull();
  });

  it("shows the actions for an empty query", () => {
    expect(filterCommands(list(), " ").every((c: Command) => c.section === "Actions")).toBe(true);
  });
});

describe("store with views", () => {
  it("keeps the path, size and folder actions on a phone", () => {
    const store = createStore(state());
    const nav = document.createElement("nav");
    const fakeController = { navigateTo: async () => undefined } as never;
    mountLocator(nav, store, fakeController);
    expect(nav.textContent).toBe("");
    store.update({ current: node() });
    expect(nav.querySelector(".loc-path")!.textContent).toBe("/Users/x");
    expect(nav.querySelector(".loc-name")!.textContent).toBe("/dev");
    expect(nav.querySelector(".loc-size")!.textContent).toBe("2.50\u2009GB");
    expect([...nav.querySelectorAll("button[data-id]")].map((b) => b.textContent)).toEqual(["x"]);
    store.update({ shell: "sheet" });
    expect(nav.querySelector(".loc-size")!.textContent).toBe("2.50 GB");
    expect(nav.querySelector(".loc-name")!.textContent).toBe("/dev");
    expect(nav.querySelector("button[data-act=go]")!.textContent).toBe("x");
  });
});

describe("sheet title", () => {
  it("is the folder name, with the full path as the hint", () => {
    const store = createStore(state());
    const parts = {
      note: el("span"),
      title: el("h2"),
      summary: el("div"),
      list: el("ol"),
      more: el("button") as HTMLButtonElement,
    };
    mountChildList(parts, store, {} as never, 200);
    store.update({ current: node({ name: "/Users/x/dev", path: "/Users/x/dev", ancestors: [] }) });
    expect(parts.title.textContent).toBe("dev");
    expect(parts.title.title).toBe("/Users/x/dev");
    expect(parts.title.style.getPropertyValue("--title-chars")).toBe("8");
    store.update({ current: node({ name: "a-rather-long-folder-name", path: "/Users/x/a-rather-long-folder-name" }) });
    expect(parts.title.textContent).toBe("a-rather-long-folder-name");
    expect(parts.title.style.getPropertyValue("--title-chars")).toBe("25");
  });
});

describe("the row that goes up", () => {
  const item = (id: number, name: string): ChildItem => ({ id, name, kind: Kind.File, allocated: 10, logical: 10, files: 1, group: 0, created: null, modified: null });
  const mount = () => {
    const parts = { title: el("h2"), summary: el("div"), list: el("ol"), more: el("button") as HTMLButtonElement };
    document.body.append(parts.list);
    const calls: string[] = [];
    const controller = {
      goToParent: () => void calls.push("up"),
      select: (id: number | null) => void calls.push(`select ${id}`),
      navigateTo: (id: number) => void calls.push(`open ${id}`),
    } as never;
    return { parts, calls, controller };
  };

  it("names the parent, and is absent at the scan root", () => {
    expect(upRowName(state({ current: node({ ancestors: [] }) }))).toBeNull();
    expect(upRowName(state({ current: node({ ancestors: [{ id: 0, name: "/Users/x/work" }] }) }))).toBe("work");
    expect(upRowName(state({ current: node({ ancestors: [{ id: 0, name: "/Users/x" }, { id: 3, name: "src" }] }) }))).toBe("src");
  });

  it("comes first, goes up on click and Enter, is not an item and does not count in Show more", () => {
    const { parts, calls, controller } = mount();
    const children = { dirId: 7, total: 3, items: [item(1, "a"), item(2, "b")], loading: false };
    const store = createStore(state({ current: node({ ancestors: [{ id: 0, name: "/Users/x/work" }] }), children }));
    mountChildList(parts, store, controller, 2);
    const rows = [...parts.list.querySelectorAll("li")];
    expect(rows.length).toBe(3);
    expect(rows[0]!.textContent).toBe("../work");
    expect(rows.slice(1).map((r) => r.dataset.id)).toEqual(["1", "2"]);
    const upRow = rows[0]!;
    expect(upRow.classList.contains("is-up")).toBe(true);
    expect(upRow.dataset.id).toBeUndefined();
    expect(upRow.querySelector(".size")).toBeNull();
    expect(parts.more.textContent).toBe("Show 1 more");
    upRow.dispatchEvent(new MouseEvent("click", { bubbles: true, detail: 1 }));
    expect(calls).toEqual(["up"]);
    store.update({ selection: 1 });
    parts.list.dispatchEvent(new KeyboardEvent("keydown", { key: "ArrowUp", bubbles: true }));
    expect(document.activeElement).toBe(upRow);
    upRow.dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true }));
    expect(calls).toEqual(["up", "up"]);
    upRow.dispatchEvent(new KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true }));
    expect(calls.at(-1)).toBe("select 1");
    parts.list.remove();
  });

  it("is not there at the scan root", () => {
    const { parts, controller } = mount();
    const store = createStore(state({ current: node({ ancestors: [] }), children: { dirId: 7, total: 1, items: [item(1, "a")], loading: false } }));
    mountChildList(parts, store, controller, 200);
    expect(parts.list.querySelectorAll("li.is-up").length).toBe(0);
    expect(parts.list.querySelectorAll("li").length).toBe(1);
    parts.list.remove();
  });
});

describe("list keys", () => {
  const ids = [10, 20, 30];

  it("moves the selection with the arrows, Home and End", () => {
    expect(stepSelection(ids, null, "ArrowDown")).toBe(10);
    expect(stepSelection(ids, 10, "ArrowDown")).toBe(20);
    expect(stepSelection(ids, 30, "ArrowDown")).toBe(30);
    expect(stepSelection(ids, 20, "ArrowUp")).toBe(10);
    expect(stepSelection(ids, null, "ArrowUp")).toBe(10);
    expect(stepSelection(ids, 20, "End")).toBe(30);
    expect(stepSelection(ids, 20, "Home")).toBe(10);
    expect(stepSelection(ids, 20, "x")).toBeNull();
    expect(stepSelection([], null, "ArrowDown")).toBeNull();
  });
});

describe("key", () => {
  const palette = createPalette(MOCK_GROUPS, "light");
  const current = node({ id: 7, allocated: 1000 });

  it("lists every class in a fixed order, with no shares before the breakdown", () => {
    const rows = keyRows(state({ palette, current }));
    expect(rows.map((r) => GROUP_KEYS[r.cls])).toEqual([...GROUP_KEYS]);
    expect(rows.every((r) => r.share === "")).toBe(true);
  });

  it("shows no shares for a folder with no scanned bytes (empty or not scanned), in both modes", () => {
    const sheetBreakdown = { scanId: 1, id: 7, groups: [], ages: [] };
    for (const colour of ["place", "age"] as const) {
      const rows = keyRows(state({ palette, current, sheetBreakdown, colour }));
      expect(rows.length).toBeGreaterThan(5);
      expect(rows.every((r) => r.share === "")).toBe(true);
    }
  });

  it("gives shares of the bytes of the shown folder and marks the focus", () => {
    const media = MOCK_GROUPS.find((g) => g.name === "audio and video")!.id;
    const code = MOCK_GROUPS.find((g) => g.name.includes("code"))!.id;
    const sheetBreakdown = {
      scanId: 1,
      id: 7,
      groups: [
        { group: media, allocated: 999_900, logical: 0, files: 1 },
        { group: code, allocated: 100, logical: 0, files: 1 },
      ],
      ages: [],
    };
    const rows = keyRows(state({ palette, current, sheetBreakdown, keyFocus: GROUP_KEYS.indexOf("media") }));
    const of = (k: string) => rows.find((r) => GROUP_KEYS[r.cls] === k)!;
    expect(of("media").share).toBe("100.0\u2009%");
    expect(of("media").pressed).toBe(true);
    expect(of("code").share).toBe("<0.1\u2009%");
    expect(of("caches").share).toBe("–");
  });

  it("orders the age scale from recent to older with shares of the folder in age mode", () => {
    const sheetBreakdown = {
      scanId: 1,
      id: 7,
      groups: [],
      ages: [
        { age: 5, allocated: 750, logical: 0, files: 3 },
        { age: 0, allocated: 250, logical: 0, files: 1 },
        { age: -1, allocated: 0, logical: 0, files: 0 },
      ],
    };
    const rows = keyRows(state({ palette, current, sheetBreakdown, colour: "age", keyFocus: 5 }));
    expect(rows.map((r) => r.cls)).toEqual([...AGE_ORDER]);
    expect(rows.map((r) => r.name)).toEqual([
      "Under 1 week",
      "1 week to 1 month",
      "1 to 6 months",
      "6 to 12 months",
      "1 to 3 years",
      "3 years or more",
      "No date",
    ]);
    expect(rows[5]).toMatchObject({ share: "75.0\u2009%", pressed: true, color: palette.age(5).fill });
    expect(rows[0]!.share).toBe("25.0\u2009%");
    expect(rows[6]!.share).toBe("–");
  });

  it("switches the mode from the key header", () => {
    const store = createStore(state({ palette, current }));
    const calls: string[] = [];
    const controller = {
      setColour: (c: string) => {
        calls.push(c);
        store.update({ colour: c as "place" | "age" });
      },
      setKeyFocus: () => undefined,
    } as never;
    const parts = { mode: document.createElement("div"), classes: document.createElement("ul"), signs: document.createElement("ul"), scale: document.createElement("figure") };
    mountLegend(parts, store, controller);
    const [type, age] = [...parts.mode.querySelectorAll("button")];
    expect([type!.textContent, age!.textContent]).toEqual(["Place", "Age"]);
    expect(type!.getAttribute("aria-pressed")).toBe("true");
    age!.click();
    expect(calls).toEqual(["age"]);
    expect(age!.getAttribute("aria-pressed")).toBe("true");
    expect(type!.getAttribute("aria-pressed")).toBe("false");
    expect(parts.classes.querySelector(".key-name")!.textContent).toBe("Under 1 week");
  });

  it("never lists the rows of a mode whose breakdown has not arrived", () => {
    const groups = MOCK_GROUPS.slice(0, 2).map((g) => ({ group: g.id, allocated: 300, logical: 300, files: 1 }));
    const ages = [0, 3, 5].map((age) => ({ age, allocated: 200, logical: 200, files: 1 }));
    const rules = {
      state: "ready" as const,
      revision: 1,
      classes: [
        { rule: 0, allocated: 500, logical: 0, files: 5 },
        { rule: 2, allocated: 500, logical: 0, files: 5 },
      ],
    };
    const plain = { scanId: 1, id: 7, groups, ages };
    const ruled = { ...plain, rules };
    const parts = () => ({ mode: document.createElement("div"), classes: document.createElement("ul"), signs: document.createElement("ul"), scale: document.createElement("figure") });
    const shares = (list: HTMLElement) => [...list.querySelectorAll(".key-row:not(.is-static) .key-share")].map((n) => n.textContent);
    for (const [from, to] of [["place", "age"], ["age", "place"]] as const) {
      const store = createStore(state({ palette, current, sheetBreakdown: ruled, colour: from }));
      const p = parts();
      mountLegend(p, store, { setColour: () => undefined, setKeyFocus: () => undefined } as never);
      store.update({ colour: to });
      expect(shares(p.classes).every((x) => x !== "")).toBe(true);
    }
  });

  it("shows the three set signs of the page, only with delete on, and no signs of folders or the selection", () => {
    const store = createStore(state({ palette, current, status: status() }));
    const parts = { mode: document.createElement("div"), classes: document.createElement("ul"), signs: document.createElement("ul"), scale: document.createElement("figure") };
    mountLegend(parts, store, { setColour: () => undefined, setKeyFocus: () => undefined } as never);
    const words = () => [...parts.signs.querySelectorAll("li")].map((li) => li.textContent);
    expect(words()).toEqual([]);
    expect(parts.signs.hidden).toBe(true);
    store.update({ status: status({ deleteEnabled: true }) });
    expect(words()).toEqual([]);
    store.update({ deleteSet: { present: 2 } as SetView });
    expect(words()).toEqual(["Marked to delete", "Marked with its folder", "Excluded"]);
    expect([...parts.signs.querySelectorAll(".set-sign")].map((e) => e.className)).toEqual(["set-sign is-in", "set-sign is-through", "set-sign is-kept"]);
    expect(parts.signs.hidden).toBe(false);
  });

  it("joins the smallest classes into one row, never the one in focus", () => {
    const rows = ["a", "b", "c", "d", "e"].map((name, i) => ({ cls: i, name, color: "#000", share: "", fraction: [0.4, 0.01, 0.3, 0.02, 0.27][i]!, pressed: name === "b", meaning: "" }));
    expect(joinSmallest(rows, 9).joined).toEqual([]);
    const { shown, joined } = joinSmallest(rows, 3);
    expect(shown.map((r) => r.name)).toEqual(["a", "b"]);
    expect(joined.map((r) => r.name)).toEqual(["c", "d", "e"]);
  });

  it("uses a compact Age scale and never adds classes to Place", () => {
    const store = createStore(state({ palette, current, status: status(), layout: sampleLayout() }));
    const parts = { mode: document.createElement("div"), classes: document.createElement("ul"), signs: document.createElement("ul"), scale: document.createElement("figure") };
    mountLegend(parts, store, { setKeyFocus: (cls: number) => store.update({ keyFocus: cls }) } as never);
    expect(parts.classes.children.length).toBe(0);
    store.update({ colour: "age" });
    const colours = parts.classes.querySelectorAll("button");
    expect(colours).toHaveLength(6);
    expect(colours[0]!.getAttribute("aria-label")).toBe("Under 1 week");
    colours[4]!.click();
    expect(store.get().keyFocus).toBe(4);
    store.update({ colour: "place" });
    expect(parts.classes.children.length).toBe(0);
  });

  it("offers only Place and Age in the switch, also when the server has rules", () => {
    const store = createStore(state({ palette, current, status: status() }));
    const parts = { mode: document.createElement("div"), classes: document.createElement("ul"), signs: document.createElement("ul"), scale: document.createElement("figure") };
    mountLegend(parts, store, { setColour: () => undefined, setKeyFocus: () => undefined } as never);
    const names = () => [...parts.mode.querySelectorAll("button")].map((b) => b.textContent);
    expect(names()).toEqual(["Place", "Age"]);
    store.update({ status: status({ rules: { revision: 1, state: "ready", errors: 0 } }) });
    expect(names()).toEqual(["Place", "Age"]);
  });

  it("measures the small items area against the map", () => {
    // 16x64 small items on a 200x100 map.
    expect(smallItemsShare(sampleLayout())).toBeCloseTo(0.0512);
    expect(smallItemsShare(null)).toBe(0);
  });

  it("draws three true-scale squares a decade apart", () => {
    const squares = scaleSquares(10_000, 72);
    expect(squares.map((q) => q.bytes)).toEqual([50_000_000, 5_000_000, 500_000]);
    expect(squares[0]!.side).toBeLessThanOrEqual(72);
    expect(squares[0]!.side).toBeCloseTo(Math.sqrt(5000));
    expect(squares.map((q) => q.label)).toEqual(["50\u2009MB", "5\u2009MB", "500\u2009KB"]);
    expect(scaleSquares(0)).toEqual([]);
  });
});
