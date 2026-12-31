// @vitest-environment happy-dom
import { describe, expect, it, vi } from "vitest";
import { Kind, type ChildItem, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import { notScannedNote, NOT_SCANNED, systemMount } from "../src/model/cross.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountChildList, rowModel } from "../src/views/childlist.ts";
import { emptyModel } from "../src/views/mapview.ts";
import { el } from "../src/views/dom.ts";
import { mountPlace } from "../src/views/place.ts";
import { placeModel } from "../src/views/placemodel.ts";

const ROOT = "/home/me";

function node(partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id: 7,
    name: "work",
    path: `${ROOT}/work`,
    kind: Kind.Dir,
    allocated: 0,
    logical: 0,
    files: 0,
    dirs: 0,
    created: null,
    modified: null,
    deletable: false,
    protected: "a mount point of another file system",
    ancestors: [{ id: 0, name: ROOT }],
    notEntered: true,
    ...partial,
  };
}

const root = node({ id: 0, name: ROOT, path: ROOT, ancestors: [], allocated: 5000, files: 3, dirs: 2, notEntered: false, protected: "the scan root" });

function status(items: { id: number; path: string }[], count = items.length): ScanStatus {
  return {
    state: "ready",
    rootPath: ROOT,
    scanId: 1,
    scanning: null,
    ready: { files: 3, dirs: 2, allocated: 5000, logical: 5000, errors: 0, elapsedMs: 10, finishedUnixMs: Date.now(), notEntered: { count, items } },
    error: null,
    volume: null,
    deleteEnabled: true,
    deleteState: "idle",
    set: null,
    setDeleteState: "idle",
    build: null,
  };
}

function state(patch: Partial<AppState> = {}): AppState {
  return { ...initialState("light"), ...patch };
}

describe("a folder that the scan did not enter", () => {
  const item: ChildItem = { id: 7, name: "work", kind: Kind.Dir, allocated: 0, logical: 0, files: 0, group: -1, created: null, modified: null, notEntered: true };
  const plain: ChildItem = { id: 8, name: "src", kind: Kind.Dir, allocated: 5000, logical: 5000, files: 3, group: -1, created: null, modified: null };

  it("reads 'another file system · not scanned' in the index, in place of a size of 0", () => {
    expect(rowModel(item, 5000).note).toBe(NOT_SCANNED);
    expect(rowModel(plain, 5000).note).toBeUndefined();
    const parts = { title: el("h2"), summary: el("p"), list: el("ol"), more: el("button") as HTMLButtonElement };
    const store = createStore(state({ current: root, children: { dirId: 0, total: 2, items: [plain, { ...item, name: "<b>x</b>" }], loading: false } }));
    mountChildList(parts, store, {} as never, 200);
    const rows = [...parts.list.querySelectorAll<HTMLElement>("li[data-id]")];
    expect(rows.map((r) => r.classList.contains("is-not-entered"))).toEqual([false, true]);
    const row = rows[1]!;
    expect(row.querySelector(".size")).toBeNull();
    expect(row.querySelector(".note")!.textContent).toBe("another file system · not scanned");
    expect(row.querySelector("b")!.textContent).toBe("<b>x</b>/");
    // The row and its accessible label both include the note.
    expect(row.title).toBe("");
    expect(row.getAttribute("aria-label")).toBe("<b>x</b>/, another file system · not scanned");
  });

  it("offers one pinned scan action in the panel and no shell command", () => {
    const m = placeModel(state({ current: root, selection: 7, selectionInfo: node() }))!;
    expect(m.size).toBe("");
    expect(m.facts).toEqual(["Folder", NOT_SCANNED]);
    expect(m.mountScanId).toBe(1);
    expect(placeModel(state({ current: root }))!.mountScanId).toBeUndefined();

    const controller = { scanMount: vi.fn() };
    const store = createStore(state({ status: status([{ id: 7, path: `${ROOT}/work` }]), current: root }));
    const box = document.createElement("div");
    mountPlace(box, store, controller as never, true);
    const shape = () => [...box.children].map((c) => c.className.replace(/\bis-\w+\b/g, "").trim());
    const before = shape();
    const dates = box.querySelector<HTMLElement>(".place-dates")!;
    expect(dates.classList.contains("is-cross")).toBe(false);
    store.update({ selection: 7, selectionInfo: node({ path: "/home/me/it's here" }) });
    expect(shape()).toEqual(before);
    expect(dates.classList.contains("is-cross")).toBe(true);
    expect(dates.classList.contains("is-blank")).toBe(false);
    expect(box.querySelector(".place-facts")!.textContent).toContain(NOT_SCANNED);
    const button = box.querySelector<HTMLButtonElement>(".place-dates .scan-mount")!;
    expect(button.textContent).toBe("Scan & add to map");
    expect(box.textContent).not.toContain("--cross");
    button.click();
    expect(controller.scanMount).toHaveBeenCalledExactlyOnceWith(7, 1);
    store.update({ status: { ...status([]), scanId: 2 } });
    button.click();
    expect(controller.scanMount).toHaveBeenCalledOnce();
    store.update({ selection: null, selectionInfo: null });
    expect(dates.classList.contains("is-cross")).toBe(false);
    expect(box.querySelector(".place-dates .scan-mount")).toBeNull();
    // No date known: the line takes no room.
    expect(dates.textContent!.trim()).toBe("");
    expect(dates.classList.contains("is-blank")).toBe(true);
  });

});

describe("a known system mount point that the scan did not enter", () => {
  const mac = (path: string) => systemMount(path, false)?.line ?? null;
  const linux = (path: string) => systemMount(path, true)?.line ?? null;

  it("has a plain line from the table by its path, and no line where a scan can make sense", () => {
    expect(mac("/dev")).toBe("System devices, not files. Takes no disk space.");
    for (const v of ["VM", "Preboot", "Update", "xarts", "iSCPreboot", "Hardware"]) expect(mac(`/System/Volumes/${v}`)).toBe("A system volume of macOS.");
    expect(mac("/net")).toBe("Automount point of macOS; usually empty.");
    expect(mac("/home")).toBe("Automount point of macOS; usually empty.");
    for (const p of ["/proc", "/sys", "/dev", "/run", "/run/user/1000"]) expect(linux(p)).toBe("System data held in memory, not files on a disk.");
    for (const p of ["/Volumes/Backup", "/System/Volumes/Data", "/Users/me/dev", "/devices", "/home/me/work"]) expect(mac(p)).toBeNull();
    expect(linux("/home")).toBeNull();
    expect(linux("/media/usb")).toBeNull();
    expect(notScannedNote("/dev", false)).toBe("system devices · not scanned");
    expect(notScannedNote("/Volumes/Backup", false)).toBe(NOT_SCANNED);
  });

  it("names the folder in the list row, explains it in the side panel and gives no scan advice", () => {
    const dev: ChildItem = { id: 7, name: "dev", kind: Kind.Dir, allocated: 0, logical: 0, files: 0, group: -1, created: null, modified: null, notEntered: true };
    expect(rowModel(dev, 5000, "/").note).toBe("system devices · not scanned");
    expect(rowModel(dev, 5000, "/", true).note).toBe("system data · not scanned");
    const disk = { ...root, path: "/", name: "/" };
    const info = node({ name: "dev", path: "/dev", ancestors: [{ id: 0, name: "/" }] });
    const m = placeModel(state({ current: disk, selection: 7, selectionInfo: info }))!;
    expect(m.facts).toEqual(["Folder", "not scanned"]);
    expect(m.mountScanId).toBeUndefined();
    expect(m.about).toBe("System devices, not files. Takes no disk space.");

    const store = createStore(state({ current: disk }));
    const box = document.createElement("div");
    mountPlace(box, store, { copyText: async () => {} } as never, true);
    store.update({ selection: 7, selectionInfo: info });
    const dates = box.querySelector<HTMLElement>(".place-dates")!;
    expect(dates.classList.contains("is-cross")).toBe(false);
    expect(dates.textContent).toBe("System devices, not files. Takes no disk space.");
    expect(box.querySelector(".place-dates .scan-mount")).toBeNull();

    // The head of the list (the bottom sheet of a phone) says what it is, not "Zero bytes · 0 files".
    const parts = { title: el("h2"), summary: el("p"), list: el("ol"), more: el("button") as HTMLButtonElement };
    mountChildList(parts, createStore(state({ current: info, children: { dirId: 7, total: 0, items: [], loading: false } })), {} as never, 200);
    expect(parts.summary.textContent).toBe("system devices · not scanned");
  });

  it("says on the map that the folder was not scanned, not that it is empty", () => {
    const children = { dirId: 7, loading: false, total: 0, items: [] };
    const work = node();
    expect(emptyModel(state({ phase: "ready", current: work, children }))).toEqual({ title: "Not scanned: this folder is on another file system.", detail: `${ROOT}/work`, canGoUp: true });
    const dev = node({ name: "dev", path: "/dev", ancestors: [{ id: 0, name: "/" }] });
    expect(emptyModel(state({ phase: "ready", current: dev, children }))!.detail).toBe("System devices, not files. Takes no disk space.");
    const empty = node({ notEntered: false });
    expect(emptyModel(state({ phase: "ready", current: empty, children }))!.title).toBe("This folder is empty");
  });
});
