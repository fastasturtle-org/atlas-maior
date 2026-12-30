// @vitest-environment happy-dom
import { afterEach, describe, expect, it } from "vitest";
import type { ScanStatus } from "../src/api/types.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountToolbar, toolbarModel } from "../src/views/toolbar.ts";

const status = { deleteEnabled: true, state: "ready" } as ScanStatus;
const at = (patch: Partial<AppState> = {}): AppState => ({ ...initialState("light"), phase: "ready", status, ...patch });

describe("Rescan in the top row", () => {
  afterEach(() => document.body.replaceChildren());

  it("is off while a scan runs and with no server status, as the command", () => {
    expect(toolbarModel(at()).rescanButton).toBe(true);
    expect(toolbarModel(at({ status: { ...status, state: "scanning" } })).rescanButton).toBe(false);
    expect(toolbarModel(at({ status: null })).rescanButton).toBe(false);
  });

  it("starts a rescan and follows the scan state", () => {
    const button = () => document.createElement("button");
    const rescan = button();
    const store = createStore(at());
    let calls = 0;
    const controller = { rescan: async () => void calls++ } as never;
    mountToolbar({ up: button(), rescan, commands: button(), panel: button(), more: button() }, store, controller, true);
    expect(rescan.disabled).toBe(false);
    expect(rescan.title).toBe("Rescan (⇧R)");
    rescan.click();
    expect(calls).toBe(1);
    store.update({ status: { ...status, state: "scanning" } });
    expect(rescan.disabled).toBe(true);
    store.update({ status });
    expect(rescan.disabled).toBe(false);
    // A host tree that connects: the connection sheet has no Rescan.
    const remote = { host: "build-host", path: "~", state: "connecting" as const, problem: null, message: "", localVersion: null, command: null };
    store.update({ tree: "h-0123456789", phase: "waiting", status: null, remote });
    expect(rescan.hidden).toBe(true);
    store.update({ phase: "ready", status, remote: { ...remote, state: "ready" } });
    expect(rescan.hidden).toBe(false);
    expect(rescan.disabled).toBe(false);
  });
});
