// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import type { ScanStatus } from "../src/api/types.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { trackTimeLeft } from "../src/state/timeleft.ts";
import { mountScanLine } from "../src/views/scanline.ts";

function status(partial: Partial<ScanStatus> = {}): ScanStatus {
  return {
    state: "scanning",
    rootPath: "/Users/x",
    scanId: 1,
    scanning: null,
    ready: null,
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

const ready = (files: number): ScanStatus["ready"] => ({
  files,
  dirs: 1,
  allocated: 1,
  logical: 1,
  errors: 0,
  elapsedMs: 1,
  finishedUnixMs: 1,
});

describe("scan line view", () => {
  it("fills with the files, completes and fades at the end", () => {
    const store = createStore(initialState("light"));
    const line = document.createElement("div");
    const bar = document.createElement("span");
    line.append(bar);
    mountScanLine(line, store);
    expect(line.className).toBe("");

    const running = (files: number, expected: number | null) =>
      status({
        scanning: {
          files,
          dirs: 0,
          allocated: 1,
          elapsedMs: 1,
          expected: expected === null ? null : { items: expected, source: "last_scan" },
        },
      });
    store.update({ status: running(500, 1000) });
    expect(line.classList.contains("is-active")).toBe(true);
    expect(bar.style.transform).toBe("scaleX(0.5000)");
    store.update({ status: running(5000, 1000) });
    expect(bar.style.transform).toBe("scaleX(0.9700)");
    // A larger estimate in the same scan does not move the line back.
    store.update({ status: running(5000, 100_000) });
    expect(bar.style.transform).toBe("scaleX(0.9700)");
    store.update({ status: status({ state: "ready", scanning: null, ready: ready(5000) }) });
    expect(line.classList.contains("is-active")).toBe(false);
    expect(line.classList.contains("is-done")).toBe(true);
    expect(bar.style.transform).toBe("scaleX(1)");
    store.update({ status: running(10, null) });
    expect(line.classList.contains("is-indeterminate")).toBe(true);
    expect(line.classList.contains("is-done")).toBe(false);
  });
});

describe("scan line sheen", () => {
  afterEach(() => vi.useRealTimers());

  const running = (items: number, elapsedMs: number, expected: number | null = 1_000_000) =>
    status({
      scanning: {
        files: items,
        dirs: 0,
        allocated: 1,
        elapsedMs,
        expected: expected === null ? null : { items: expected, source: "volume" },
      },
    });

  function mount() {
    const store = createStore(initialState("light"));
    const line = document.createElement("div");
    line.append(document.createElement("span"));
    mountScanLine(line, store);
    return { store, line };
  }

  it("shows a sheen when the filled part grew less than a visible step in 2 s, and stops it when it grows", () => {
    vi.useFakeTimers();
    const { store, line } = mount();
    // A poll each 250 ms with a tiny gain: not yet 2 s of data, then still.
    let items = 100_000;
    for (let ms = 0; ms < 1750; ms += 250) {
      store.update({ status: running((items += 100), ms) });
      vi.advanceTimersByTime(250);
    }
    expect(line.classList.contains("is-still")).toBe(false);
    for (let ms = 1750; ms < 3000; ms += 250) {
      store.update({ status: running((items += 100), ms) });
      vi.advanceTimersByTime(250);
    }
    expect(line.classList.contains("is-still")).toBe(true);
    // A visible step: the sheen goes, and comes back 2 s later.
    store.update({ status: running(items + 10_000, 3000) });
    expect(line.classList.contains("is-still")).toBe(false);
    vi.advanceTimersByTime(2100);
    expect(line.classList.contains("is-still")).toBe(true);
  });

  it("shows the sheen at once for a scan that stops answering", () => {
    vi.useFakeTimers();
    const { store, line } = mount();
    store.update({ status: running(100_000, 1000) });
    expect(line.classList.contains("is-still")).toBe(false);
    vi.advanceTimersByTime(2100);
    expect(line.classList.contains("is-still")).toBe(true);
  });

  it("covers the slow part of a scan: no more than 2 s without growth or sheen", () => {
    vi.useFakeTimers();
    const { store, line } = mount();
    // 13.68 M expected. 72,000/s up to 156 s (fast: no sheen), then 8,000/s for 60 s.
    const expected = 13_675_228;
    let items = 11_230_000;
    store.update({ status: running(items, 156_000, expected) });
    let bare = 0;
    let longestBare = 0;
    let stillMs = 0;
    for (let ms = 250; ms <= 60_000; ms += 250) {
      items += 2000;
      store.update({ status: running(items, 156_000 + ms, expected) });
      vi.advanceTimersByTime(250);
      const still = line.classList.contains("is-still");
      if (still) stillMs += 250;
      bare = still ? 0 : bare + 250;
      longestBare = Math.max(longestBare, bare);
    }
    // 2 s of data are needed, then the sheen is on for the rest of the slow part.
    expect(longestBare).toBeLessThanOrEqual(2250);
    expect(stillMs).toBeGreaterThan(55_000);
  });

  it("has no sheen while the line grows fast", () => {
    vi.useFakeTimers();
    const { store, line } = mount();
    let items = 1_000_000;
    for (let ms = 0; ms < 10_000; ms += 250) {
      store.update({ status: running((items += 18_000), ms, 20_000_000) });
      vi.advanceTimersByTime(250);
      expect(line.classList.contains("is-still")).toBe(false);
    }
  });

  it("has no sheen without an estimate (the moving segment) or after the scan", () => {
    vi.useFakeTimers();
    const { store, line } = mount();
    store.update({ status: running(100, 1000, null) });
    vi.advanceTimersByTime(5000);
    expect(line.classList.contains("is-still")).toBe(false);
    store.update({ status: running(100, 6000) });
    vi.advanceTimersByTime(2500);
    expect(line.classList.contains("is-still")).toBe(true);
    store.update({ status: status({ state: "ready", scanning: null, ready: ready(100) }) });
    expect(line.classList.contains("is-still")).toBe(false);
    vi.advanceTimersByTime(5000);
    expect(line.classList.contains("is-still")).toBe(false);
  });
});

describe("trackTimeLeft", () => {
  it("sets the time left with each status, in order, and clears it at the end", () => {
    const store = createStore(initialState("light"));
    trackTimeLeft(store);
    const at = (items: number, elapsedMs: number) =>
      status({
        scanning: { files: items, dirs: 0, allocated: 1, elapsedMs, expected: { items: 3500, source: "last_scan" } },
      });
    store.update({ status: at(100, 1000) });
    expect(store.get().timeLeft).toEqual({ kind: "none" });
    store.update({ status: at(1000, 10_000) });
    expect(store.get().timeLeft).toEqual({ kind: "left", seconds: 25, rough: false });
    store.update({ status: status({ state: "ready", scanning: null, ready: ready(3500) }) });
    expect(store.get().timeLeft).toEqual({ kind: "none" });
  });
});
