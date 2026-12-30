// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import type { DeleteProgress, NodeInfo } from "../src/api/types.ts";
import { formatFigure as f } from "../src/format/format.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { el } from "../src/views/dom.ts";
import { mountStatusBar } from "../src/views/statusbar.ts";
import { sampleLayout } from "./helpers.ts";

describe("the status line of a delete whose item is too small for a plate", () => {
  it("shows the short form during removal, then restores notices", () => {
    const progress: DeleteProgress = {
      state: "removing", id: 1, scanId: 1, path: "/r/dir", total: { files: 3, bytes: 58.3e9 }, removed: { files: 1, bytes: 31.3e9 },
      current: null, errors: 0, messages: [], problem: null, result: null, rescan: false, elapsedMs: 0,
    };
    const current = { id: 0, scanId: 1, ancestors: [{ id: 90, name: "/" }] } as unknown as NodeInfo;
    const deletion = { phase: "removing" as const, name: "dir", path: "/r/dir", progress, message: null };
    const store = createStore<AppState>({ ...initialState("light"), layout: sampleLayout(), current, viewport: { width: 200, height: 100, pixelRatio: 1 }, deletion });
    const bar = el("footer", { class: "status" });
    const parts = { scan: el("span"), map: el("span"), message: el("span"), bar, sheet: el("span") };
    bar.append(parts.scan, parts.message);
    mountStatusBar(parts, store);
    expect(parts.message.textContent).toBe(`Deleting dir · 31.3 of ${f(58.3e9)}`);
    expect(bar.classList.contains("has-removal")).toBe(true);
    store.update({ notice: "Wait for the delete to finish to mark items." });
    expect(bar.classList.contains("has-removal")).toBe(false);
    store.update({ notice: null, deletion: null });
    expect(bar.classList.contains("has-removal")).toBe(false);
  });
});
