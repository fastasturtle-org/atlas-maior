// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import type { RemoteStatus } from "../src/api/hosts.ts";
import { Kind, readErrorSample, type NodeInfo, type ScanStatus, type ScanSystem } from "../src/api/types.ts";
import { canReveal, nativePath, revealLabel, scannerSystem } from "../src/model/platform.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { shortcutLabel } from "../src/views/keys.ts";
import { emptyModel } from "../src/views/mapview.ts";
import { modalOpen } from "../src/views/modal.ts";
import { placeModel } from "../src/views/placemodel.ts";
import { mountScanAccess, scanAccess } from "../src/views/scanaccess.ts";
import { titleBlockModel } from "../src/views/titleblock.ts";
import { makeServer } from "./helpers.ts";

const remote: RemoteStatus = { host: "studio", path: "/demo", state: "ready", localVersion: null, message: "", problem: null };

function partial(system: ScanSystem = "macOS"): ScanStatus {
  const rootPath = system === "Windows" ? "C:/Studio" : "/demo";
  return {
    system, rootPath, state: "ready", scanId: 7, scanning: null, error: null, volume: null,
    ready: {
      files: 16, dirs: 9, allocated: 42, logical: 42, errors: 35, elapsedMs: 120, finishedUnixMs: 1,
      readErrors: [
        { path: rootPath + "/private", kind: "read_dir", denied: true },
        { path: rootPath + "/<b>unsafe\u202E\n", kind: "entry", denied: false },
      ],
      notEntered: { count: 15, items: [{ id: 8, path: rootPath + "/Backup" }] },
    },
    deleteEnabled: false, deleteState: "idle", set: null, setDeleteState: "idle", build: null,
  };
}

function state(status: ScanStatus | null, patch: Partial<AppState> = {}): AppState {
  return { ...initialState("light"), phase: "ready", status, ...patch };
}

function mount(status: ScanStatus) {
  document.body.innerHTML = '<div id="map"><button id="help"></button></div><div id="dialog" hidden></div>';
  const opener = document.querySelector<HTMLButtonElement>("#help")!;
  const dialog = document.querySelector<HTMLElement>("#dialog")!;
  const store = createStore(state(status));
  const rescan = vi.fn();
  const goToPlace = vi.fn();
  const scanMount = vi.fn();
  const setPanelOpen = vi.fn();
  mountScanAccess(opener, dialog, store, { rescan, goToPlace, setPanelOpen, scanMount } as never);
  return { opener, dialog, store, rescan, goToPlace, setPanelOpen, scanMount };
}

afterEach(() => {
  document.querySelector<HTMLButtonElement>("#dialog .review-close")?.click();
  document.body.replaceChildren();
});

describe("scan access", () => {
  it("limits the remote sample by UTF-8 bytes and never displays a partial path", () => {
    const folder = { path: "界".repeat(1365), kind: "read_dir", denied: true };
    expect(readErrorSample([folder, folder], 2)).toEqual([folder]);
    expect(readErrorSample([{ ...folder, path: "界".repeat(1366) }], 1)).toBeUndefined();
    expect(readErrorSample(Array(21).fill({ ...folder, path: "/demo" }), 21)).toHaveLength(20);
    expect(readErrorSample([null, folder], 2)).toBeUndefined();
    expect(readErrorSample([folder], 0)).toBeUndefined();
  });

  it("uses the real status wire format and loses old errors when a rescan succeeds", async () => {
    const { api, server } = makeServer({ system: "Windows", firstReadErrors: { count: 35, items: partial().ready!.readErrors! } });
    server.finishScan();
    const status = await api.status();
    expect(status.system).toBe("Windows");
    expect(status.ready?.errors).toBe(35);
    expect(status.ready?.readErrors).toEqual(partial().ready!.readErrors);
    await api.rescan();
    server.finishScan();
    const next = await api.status();
    expect(next.ready?.errors).toBe(0);
    expect(next.ready?.readErrors).toBeUndefined();
    expect(scanAccess(state(next))).toBeNull();
  });

  it("leaves a clean map, a disconnected tree and an in-progress scan alone", () => {
    const clean = partial();
    clean.ready = { ...clean.ready!, errors: 0, notEntered: { count: 0, items: [] }, readErrors: [] };
    expect(scanAccess(state(clean))).toBeNull();
    expect(scanAccess(state(partial(), { phase: "no-token" }))).toBeNull();
    expect(scanAccess(state(partial(), { phase: "connecting" }))).toBeNull();
    expect(scanAccess(state({ ...partial(), state: "scanning" }))).toBeNull();
    expect(scanAccess(state(partial(), { tree: "h-0000000000", remote: { ...remote, state: "failed" } }))).toBeNull();
  });

  it("handles Escape locally and closes on the backdrop without a rescan", () => {
    const { opener, dialog, rescan, store } = mount(partial());
    opener.focus();
    opener.click();
    const key = vi.fn();
    document.body.addEventListener("keydown", key);
    const escape = new KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true });
    dialog.dispatchEvent(escape);
    document.body.removeEventListener("keydown", key);
    expect(escape.defaultPrevented).toBe(true);
    expect(key).not.toHaveBeenCalled();
    expect(document.activeElement).toBe(opener);
    opener.click();
    dialog.querySelector<HTMLElement>(".access-body")!.click();
    expect(dialog.hidden).toBe(false);
    store.update({ status: { ...partial(), deleteState: "removing" } });
    expect(dialog.querySelector<HTMLButtonElement>(".button.is-solid")!.disabled).toBe(true);
    dialog.click();
    expect(dialog.hidden).toBe(true);
    expect(document.activeElement).toBe(opener);
    expect(rescan).not.toHaveBeenCalled();
  });

  it("shows a separate count for each cause and displays the paths only on request", () => {
    const { opener, dialog, store, rescan } = mount(partial());
    expect(dialog.hidden).toBe(true);
    expect(dialog.textContent).not.toContain("private");
    expect(opener.textContent).toBe("Partial map");
    expect(opener.title).toContain("35 read errors");
    opener.focus();
    opener.click();
    expect(modalOpen()).toBe(true);
    expect(dialog.textContent).toContain("First 2 of 35 read errors");
    expect(dialog.textContent).toContain("First 1 of 15 folders on other file systems");
    expect(dialog.textContent).toContain("Access denied");
    expect(dialog.textContent).toContain("Item unavailable");
    expect(dialog.textContent).toContain("Full Disk Access is optional");
    expect(dialog.textContent).toContain("Online-only files");
    expect(dialog.textContent).toContain("<b>unsafe¤¤");
    expect(dialog.querySelector("b")).toBeNull();
    dialog.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
    expect(document.activeElement).toBe(opener);
    expect(modalOpen()).toBe(false);
    expect(dialog.textContent).not.toContain("private");
    opener.click();
    dialog.querySelector<HTMLButtonElement>(".button.is-solid")!.click();
    expect(rescan).toHaveBeenCalledOnce();
    expect(dialog.hidden).toBe(true);
    opener.click();
    store.update({ phase: "no-token" });
    expect(modalOpen()).toBe(false);
    expect(opener.hidden).toBe(true);
    expect(dialog.textContent).not.toContain("private");
  });

  it("adds the mount to the current map without navigating or rescanning its parent", () => {
    const s = partial("Linux");
    s.ready = { ...s.ready!, errors: 0, readErrors: [] };
    const { opener, dialog, store, goToPlace, rescan, scanMount, setPanelOpen } = mount(s);
    expect(opener.hidden).toBe(false);
    store.update({ shell: "sheet" });
    expect(opener.title).toContain("15 skipped folders");
    opener.click();
    dialog.querySelector<HTMLButtonElement>(".access-body li button")!.click();
    expect(scanMount).toHaveBeenCalledExactlyOnceWith(8, 7);
    expect(goToPlace).not.toHaveBeenCalled();
    expect(setPanelOpen).not.toHaveBeenCalled();
    expect(rescan).not.toHaveBeenCalled();
    expect(dialog.hidden).toBe(true);
  });

  it("discards a mount action when another scan reuses its node number", () => {
    const s = partial("Linux");
    const { opener, dialog, store, scanMount } = mount(s);
    opener.click();
    const old = dialog.querySelector<HTMLButtonElement>(".access-add")!;
    store.update({ status: { ...s, scanId: 8 } });
    expect(dialog.hidden).toBe(true);
    opener.click();
    old.click();
    expect(scanMount).not.toHaveBeenCalled();
  });

  it("lists system mounts for context without offering to scan them", () => {
    const s = partial();
    s.rootPath = "/";
    s.ready = { ...s.ready!, errors: 554, denied: 532,
      notEntered: { count: 8, items: [{ id: 8, path: "/dev" }, { id: 10, path: "/System/Volumes/VM" }] } };
    const { opener, dialog, goToPlace, scanMount } = mount(s);
    expect(opener.textContent).toBe("Partial map");
    expect(opener.getAttribute("aria-label")).toContain("554 read errors · 8 skipped folders");
    opener.click();
    expect(dialog.textContent).not.toContain("What you can do");
    const help = dialog.querySelector<HTMLButtonElement>(".access-help-toggle")!;
    expect(dialog.querySelector<HTMLElement>(".access-help")!.hidden).toBe(true);
    help.click();
    expect(dialog.querySelector<HTMLElement>(".access-help")!.hidden).toBe(false);
    expect(dialog.textContent).toContain("532 access denied · 22 other errors");
    expect(dialog.textContent).toContain("macOS restricts");
    const groups = dialog.querySelectorAll<HTMLButtonElement>(".access-toggle");
    expect(groups).toHaveLength(2);
    expect(groups[0]!.getAttribute("aria-expanded")).toBe("false");
    groups[1]!.click();
    expect(groups[1]!.getAttribute("aria-expanded")).toBe("true");
    expect(dialog.textContent).toContain("system volume");
    expect(goToPlace).not.toHaveBeenCalled();
    expect(dialog.querySelector("li button")).toBeNull();
    expect(scanMount).not.toHaveBeenCalled();
  });

  it("never presents inaccessible folders as empty", () => {
    const s = partial();
    const current = { id: 5, name: "private", kind: Kind.Dir, path: "/demo/private", ancestors: [] } as unknown as NodeInfo;
    const query = () => emptyModel(state(s, { current, children: { dirId: 5, total: 0, items: [], loading: false } }));
    expect(query()?.title).toBe("Access denied");
    expect(placeModel(state(s, { current }))).toMatchObject({ size: "", facts: ["Folder", "Access denied"] });
    s.ready!.readErrors = [];
    expect(query()?.title).toBe("No readable items shown");
    s.ready!.errors = 0;
    expect(query()?.title).toBe("This folder is empty");
  });

  it("offers a different root on the first failure and keeps the previous map after a failed rescan", () => {
    const first = state({ ...partial("Windows"), ready: null, scanId: null, state: "failed", error: "Access denied" }, { phase: "waiting" });
    expect(scanAccess(first)?.advice).toContain("choose another folder");
    expect(scanAccess(first)?.mac).toBe(false);
    expect(titleBlockModel(first)).toMatchObject({ name: "Studio", folder: "C:\\", action: "rescan" });
    const retry = state({ ...partial("Linux"), state: "failed", error: "Folder missing" });
    expect(scanAccess(retry)?.title).toBe("Rescan failed");
    expect(scanAccess(retry)?.mac).toBe(false);
  });

  it("uses scanner file managers and viewing device shortcuts independently", () => {
    expect(revealLabel(partial("Windows"), "item")).toBe("Show item in File Explorer");
    expect(revealLabel(partial("macOS"))).toBe("Reveal in Finder");
    expect(revealLabel(partial("Linux"))).toBe("Show in file manager");
    expect(canReveal(partial("Linux"))).toBe(false);
    expect(canReveal({ ...partial("Windows"), revealEnabled: false })).toBe(false);
    expect(canReveal({ ...partial(), remote })).toBe(false);
    expect(nativePath("C:/Studio/test")).toBe("C:\\Studio\\test");
    expect(nativePath("//share/work", partial("Windows"))).toBe("\\\\share\\work");
    expect(nativePath("/home/user/dir", partial("Linux"))).toBe("/home/user/dir");
    expect(scannerSystem({ system: "macOS", revealEnabled: false })).toBe("macOS");
    expect(shortcutLabel("commands", true)).toBe("⌘K");
    expect(shortcutLabel("commands", false)).toBe("Ctrl+K");
    expect(shortcutLabel("delete", false)).toBe("Ctrl+Backspace");
  });

  it("never suggests a local privacy grant for a host", () => {
    const report = scanAccess(state({ ...partial(), remote }, { remote, tree: "h-0000000000" }));
    expect(report?.mac).toBe(false);
    expect(report?.advice).toContain("SSH account");
    expect(report?.root).toBe("studio:/demo");
  });
});
