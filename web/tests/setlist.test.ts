// @vitest-environment happy-dom
import { describe, expect, it, vi } from "vitest";
import { toSetView, type SetMember, type SetView } from "../src/api/set.ts";
import type { ScanStatus } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import { formatFigure } from "../src/format/format.ts";
import { setIds } from "../src/model/setmarks.ts";
import { placeState } from "../src/model/setstate.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountSetList } from "../src/views/setlist.ts";
import { setListModel } from "../src/views/setlistmodel.ts";
import { holderSlot, NO_REFERENCE } from "../src/views/sheetframe.ts";
import { sampleLayout } from "./helpers.ts";

const ROOT = "/Users/demo";

const member = (entry: number, rel: string, allocated: number, more: Partial<SetMember> = {}): SetMember => ({
  entry,
  path: `${ROOT}/${rel}`,
  id: entry + 100,
  isDir: true,
  allocated,
  files: 3,
  keptAllocated: 0,
  changed: null,
  kept: [],
  rule: null,
  ...more,
});

const view = (members: SetMember[]): SetView => {
  const present = members.filter((m) => m.id !== null);
  return {
    scanId: 1,
    revision: 5,
    places: members.length,
    present: present.length,
    allocated: present.reduce((s, m) => s + m.allocated, 0),
    files: present.reduce((sum, m) => sum + m.files, 0),
    kept: members.reduce((sum, m) => sum + m.kept.length, 0),
    members,
    warnings: [],
  };
};

const status = (deleteEnabled = true) => ({ state: "ready", rootPath: ROOT, scanId: 1, deleteEnabled, set: { revision: 5, places: 1 } }) as unknown as ScanStatus;

const cache = { id: "a/cache", title: "Cache of one app" };
const logs = { id: "a/logs", title: "Logs" };

const MEMBERS = [
  member(1, "Photos/cache", 3.29e9, { rule: cache }),
  member(2, "Photos/src/samples/Music/notes/cache", 30e6, { rule: cache }),
  member(3, "fixtures/tools/logs", 2.9e9, { rule: logs }),
  member(4, "fixtures/tools/debug/debug/tmp", 3.13e6),
  member(5, "src/cache", 245e6),
  member(6, "fixtures/tools/old", 0, { id: null }),
];

function state(patch: Partial<AppState> = {}): AppState {
  return { ...initialState("light"), phase: "ready", sheet: "set", status: status(), deleteSet: view(MEMBERS), ...patch };
}

describe("setListModel", () => {
  it("shows a changed item's reason and next action only once", () => {
    for (const reason of ["a.txt changed since the scan; rescan first", "The scanned folder moved."]) {
      const file = member(1, "a.txt", 1024, { isDir: false, changed: reason });
      const list = setListModel(state({ deleteSet: view([file]) }), "place");
      expect(list.groups[0]!.rows[0]!.warnings).toEqual([reason.endsWith(".") ? reason : reason + "."]);
    }
  });

  it("groups by the folder under the root with the inner folders all rows share, largest group first, rows largest first", () => {
    const m = setListModel(state(), "place");
    expect(m.groups.map((g) => g.head)).toEqual(["Photos/", "fixtures/tools/", "src/"]);
    const photos = m.groups[0]!;
    expect(photos.count).toBe("2 items");
    expect(photos.size).toBe(formatFigure(3.29e9 + 30e6));
    expect(photos.rows.map((r) => [r.folder, r.name])).toEqual([
      ["", "cache/"],
      ["src/samples/Music/notes/", "cache/"],
    ]);
    // A gone place says so and comes last in its group.
    const tools = m.groups[1]!;
    expect(tools.rows.map((r) => r.name)).toEqual(["logs/", "tmp/", "old/"]);
    expect(tools.rows.at(-1)).toMatchObject({ gone: true, size: "gone", ref: NO_REFERENCE });
  });

  it("groups items by what they are without guessing who marked them", () => {
    const m = setListModel(state(), "reason");
    expect(m.groups.map((g) => g.head)).toEqual(["Cache of one app", "Logs", "Folder"]);
    expect(m.groups[2]!.rows.map((r) => `${r.folder}${r.name}`)).toEqual(["src/cache/", "fixtures/tools/debug/debug/tmp/", "fixtures/tools/old/"]);
  });

  it("keeps the description independent of review permissions", () => {
    const file = member(6, "project/test.bin", 50, { isDir: false });
    for (const deleteEnabled of [true, false]) {
      const shown = setListModel(state({ status: { ...status(deleteEnabled), reviewEnabled: true }, deleteSet: view([file]) }), "reason");
      expect(shown.groups[0]!.head).toBe("File");
    }
  });

  it("is one list by size, largest first", () => {
    const m = setListModel(state(), "size");
    expect(m.groups.length).toBe(1);
    expect(m.groups[0]!.head).toBeNull();
    expect(m.groups[0]!.rows.map((r) => r.entry)).toEqual([1, 3, 5, 2, 4, 6]);
  });

  it("names the delete by its result", () => {
    const m = setListModel(state(), "place");
    expect(m.deleteText).toBe(`Delete 5 items · ${formatFigure(3.29e9 + 30e6 + 2.9e9 + 3.13e6 + 245e6)}…`);
    expect(m.canDelete).toBe(true);
    expect(setListModel(state({ deleteSet: view([member(1, "a", 10)]) }), "place").deleteText).toBe(`Delete 1 item · ${formatFigure(10)}…`);
  });

  it("gives the map reference of the block of the place on the map of sheet II, or of the block that holds a small place", () => {
    const layout = sampleLayout();
    const members = [member(0, "dir", 100, { id: 1 }), member(1, "dir/x/small", 50, { id: 77 }), member(2, "top", 40, { id: 78 }), member(3, "old", 0, { id: null })];
    const m = setListModel(state({ deleteSet: view(members), layout, viewport: { width: 400, height: 200, pixelRatio: 1 } }), "size");
    const byEntry = new Map(m.groups[0]!.rows.map((r) => [r.entry, r.ref]));
    // dir: x 2..122 of 200 -> 4..244 of 400: centre 124, column A (0..133), row 1 or 2 by its centre y 57 -> 114.
    expect(byEntry.get(0)).toBe("A2");
    // Its "small items" block at x 104..120 -> 208..240: column B.
    expect(byEntry.get(1)).toBe("B2");
    // A small place at the root with no small items block there: the root, so the centre of the map.
    expect(byEntry.get(2)).toBe("B2");
    expect(byEntry.get(3)).toBe(NO_REFERENCE);
    expect(holderSlot(layout, ["dir", "x", "small"])).toBe(5);
    expect(holderSlot(layout, ["top"])).toBe(0);
  });

  it("warns in the row of a large place, of many files and of a kept item that changed", () => {
    const big = member(1, "big", 12e9, { files: 200_000, kept: [{ entry: 9, path: `${ROOT}/big/k`, id: 5, allocated: 1, files: 1, changed: "renamed", unsure: null }] });
    const row = setListModel(state({ deleteSet: view([big]) }), "place").groups[0]!.rows[0]!;
    expect(row.warnings.join(" ")).toMatch(/excluded item changed/);
    expect(row.warnings.join(" ")).toMatch(/Over 10 GB/);
    expect(row.warnings.join(" ")).toMatch(/Over 100,000 files/);
    expect(row.kept[0]).toMatchObject({ name: "k", warning: "renamed." });
  });

  it("shows the state of each place during a delete of the set in place of its reference", () => {
    const progress = {
      state: "removing",
      scanId: 1,
      total: { places: 2, files: 2, bytes: 2 },
      removed: { files: 0, bytes: 0 },
      current: 0,
      members: [
        { path: `${ROOT}/Photos/cache`, state: "removing", reason: null, estimate: { files: 1, bytes: 1 }, removed: { files: 0, bytes: 0 }, errors: 0, messages: [] },
        { path: `${ROOT}/src/cache`, state: "waiting", reason: null, estimate: { files: 1, bytes: 1 }, removed: { files: 0, bytes: 0 }, errors: 0, messages: [] },
      ],
      errors: 0,
      problem: null,
      log_error: null,
      result: null,
      rescan: false,
    };
    const m = setListModel(state({ setDeletion: { phase: "removing", progress: progress as never, message: null } }), "size");
    const work = Object.fromEntries(m.groups[0]!.rows.map((r) => [r.entry, r.work]));
    expect(work[1]).toBe("deleting");
    expect(work[5]).toBe("waiting");
    expect(m.canDelete).toBe(false);
    expect(m.canEdit).toBe(false);
  });
});

function rig(patch: Partial<AppState> = {}) {
  const root = document.createElement("section");
  document.body.replaceChildren(root);
  const store = createStore<AppState>(state(patch));
  const controller = {
    hoverList: vi.fn(),
    clearHover: vi.fn(),
    goToPlace: vi.fn(),
    copyText: vi.fn(),
    set: { clear: vi.fn(), undo: vi.fn(), deleteAll: vi.fn(), removeEntry: vi.fn(), removeEntries: vi.fn(), unkeepEntry: vi.fn(), toggle: vi.fn() },
  };
  mountSetList(root, store, controller as unknown as Controller);
  return { root, store, controller };
}

describe("the set list on sheet II", () => {
  it("distinguishes a paused replacement from a gone item and opens it on Disk without marking it", () => {
    const path = ROOT + "/photo";
    const reason = "A folder replaced the marked file. Check its contents on Disk and mark the folder again.";
    const set = toSetView({
      scan_id: 1, revision: 5, places: 1, present: 0, allocated: 0, files: 0, kept: 0,
      members: [{ entry: 7, path, id: null, kind: null, paused_id: 42, allocated: 0, files: 0,
        kept_allocated: 0, changed: reason, kept: [] }],
    });
    expect(setIds(set).size).toBe(0);
    expect(placeState(set, path).sign).toBe("none");
    expect(placeState(set, path + "/new").sign).toBe("none");
    const t = rig({ status: { ...status(false), reviewEnabled: true }, deleteSet: set });
    const row = t.root.querySelector<HTMLElement>(".set-list-main")!;
    expect(row.textContent).toContain("Paused");
    expect(row.textContent).not.toContain("gone");
    expect(t.root.querySelector(".set-list-row .set-list-warning")!.textContent).toBe(reason);
    expect(setListModel(t.store.get(), "place").groups[0]!.rows[0]).toMatchObject({ gone: false, warnings: [reason] });
    row.querySelector<HTMLButtonElement>(".set-list-open")!.click();
    expect(t.controller.goToPlace).toHaveBeenCalledWith(42, path);
    expect(t.controller.set.toggle).not.toHaveBeenCalled();
    row.querySelector<HTMLButtonElement>(".set-list-remove")!.click();
    expect(t.controller.set.removeEntries).toHaveBeenCalledWith([7], 5);
  });

  it("keeps a paused parent removable from the list without marking an added volume", () => {
    const path = ROOT + "/projects";
    const reason = "This folder contains a mounted folder. Unmark it and choose items on this disk instead.";
    const set = toSetView({
      scan_id: 1, revision: 42, places: 1, present: 0, allocated: 0, files: 0, kept: 0,
      members: [{ entry: 7, path, id: null, kind: null, paused_id: 42, allocated: 0, files: 0,
        kept_allocated: 0, changed: reason, kept: [] }],
    });
    const t = rig({ deleteSet: set });
    expect(t.root.querySelector(".set-list-row .set-list-warning")?.textContent).toBe(reason);
    expect(placeState(set, path + "/work/file").sign).toBe("none");
    expect(setIds(set).size).toBe(0);
    const remove = t.root.querySelector<HTMLButtonElement>(".set-list-delete")!;
    expect(remove.disabled).toBe(true);
    expect(remove.textContent).toContain("Deletion paused");
    t.root.querySelector<HTMLButtonElement>(".set-list-main .set-list-remove")!.click();
    expect(t.controller.set.removeEntries).toHaveBeenCalledWith([7], 42);
  });

  it("blocks a mixed review and keeps the paused folder's exclusions visible", () => {
    const item = member(1, "cache", 0, {
      id: null, pausedId: 20, changed: "A file replaced the marked folder.",
      kept: [{ id: null, entry: 3, path: ROOT + "/cache/keep", allocated: 0, files: 0, changed: null, unsure: null }],
    });
    const t = rig({ deleteSet: view([item, member(2, "other", 40)]) });
    expect(t.root.querySelector<HTMLButtonElement>(".set-list-delete")!.disabled).toBe(true);
    expect(setListModel(t.store.get(), "place").canDelete).toBe(false);
    expect(t.root.querySelector(".set-list-kept")!.textContent).toContain("keep");
    expect(t.root.querySelector<HTMLButtonElement>(".set-list-kept .set-list-remove")!.disabled).toBe(true);
    expect(t.root.textContent).not.toContain("the rest of this folder will be deleted");
    t.store.update({ deleteSet: view([member(2, "other", 40)]) });
    expect(t.root.querySelector<HTMLButtonElement>(".set-list-delete")!.disabled).toBe(false);
  });

  it.each([true, false])("shows a read error instead of empty marks until the list is restored (delete %s)", (deleteEnabled) => {
    const t = rig({ status: { ...status(deleteEnabled), reviewEnabled: true, set: { places: 0, revision: 5 } }, deleteSet: null });
    const note = t.root.querySelector<HTMLElement>(".set-list-note")!;
    const foot = t.root.querySelector<HTMLElement>(".set-list-foot")!;
    const reason = "delete-set.json has an invalid exclusion. Restore a backup.";
    t.store.update({ reviewError: "Review list unavailable. " + reason, marksRefreshing: true });
    expect(note.hidden).toBe(false);
    expect(note.querySelector(".set-list-note-rest")!.textContent).toBe(reason);
    expect(note.textContent).not.toMatch(/Nothing is marked|Press M/);
    expect(foot.hidden).toBe(true);
    for (const action of foot.querySelectorAll("button")) expect(action.disabled).toBe(true);
    t.store.update({ reviewError: null, deleteSet: view(MEMBERS), marksRefreshing: false });
    expect(note.hidden || !note.textContent?.includes(reason)).toBe(true);
    expect(foot.hidden).toBe(false);
    expect(t.root.querySelectorAll(".set-list-row")).toHaveLength(MEMBERS.length);
    for (const action of foot.querySelectorAll("button")) expect(action.disabled).toBe(false);
  });

  it("says in the column, in two lines, why the set has no place: an empty set, or delete off", () => {
    const t = rig({ deleteSet: view([]) });
    const note = t.root.querySelector<HTMLElement>(".set-list-note")!;
    expect(note.hidden).toBe(false);
    expect(note.querySelector(".set-list-note-head")!.textContent).toBe("Nothing is marked to delete.");
    expect(note.textContent).toBe("Nothing is marked to delete.Press M on a file or folder, or Shift-click it on the map.");
    expect(t.root.querySelector<HTMLElement>(".set-list-foot")!.hidden).toBe(true);
    t.store.update({ deleteSet: view(MEMBERS) });
    expect(note.hidden).toBe(true);
    t.store.update({ deleteSet: null, status: status(false) });
    expect(note.hidden).toBe(false);
    expect(note.querySelector(".nowrap")!.textContent).toBe("--allow-delete");
  });

  it("has the heads Item, Kind, Size and Map, sorted by Place, and sorts by a click on a head", () => {
    const t = rig();
    const heads = [...t.root.querySelectorAll<HTMLButtonElement>(".set-list-head")];
    expect(heads.map((h) => h.textContent)).toEqual(["Item", "Kind", "Size", "Map"]);
    expect(heads[0]!.classList.contains("is-sorted")).toBe(true);
    heads[2]!.click();
    expect(t.root.querySelectorAll(".set-list-group").length).toBe(0);
    expect(heads[2]!.classList.contains("is-sorted")).toBe(true);
    heads[1]!.click();
    expect([...t.root.querySelectorAll(".set-list-group-name")].map((e) => e.textContent)).toEqual(["Cache of one app", "Logs", "Folder"]);
  });

  it("marks the block of a row on the map under the pointer, and shows the place on sheet I on a click", () => {
    const t = rig();
    const row = t.root.querySelector<HTMLElement>(".set-list-main")!;
    row.dispatchEvent(new MouseEvent("mouseenter"));
    expect(t.controller.hoverList).toHaveBeenCalledWith(101, true);
    row.dispatchEvent(new MouseEvent("mouseleave"));
    expect(t.controller.clearHover).toHaveBeenCalled();
    row.click();
    expect(t.controller.goToPlace).toHaveBeenCalledWith(101, MEMBERS[0]!.path);
  });

  it("removes a row, and a whole group in one change", () => {
    const t = rig();
    t.root.querySelector<HTMLButtonElement>(".set-list-row .set-list-remove")!.click();
    expect(t.controller.set.removeEntries).toHaveBeenCalledWith([1], 5);
    expect(t.controller.goToPlace).not.toHaveBeenCalled();
    const groups = [...t.root.querySelectorAll<HTMLElement>(".set-list-group")];
    groups[1]!.querySelector<HTMLButtonElement>(".set-list-remove")!.click();
    expect(t.controller.set.removeEntries).toHaveBeenCalledWith([3, 4, 6], 5);
  });

  it("keeps the rows mounted while a pending edit disables submission", () => {
    const t = rig();
    const first = t.root.querySelector(".set-list-main");
    const button = t.root.querySelector<HTMLButtonElement>(".set-list-delete")!;
    t.store.update({ pendingMarks: 1 });
    expect(button.disabled).toBe(true);
    expect(t.root.querySelector(".set-list-main")).toBe(first);
    t.store.update({ pendingMarks: 0 });
    expect(button.disabled).toBe(false);
    expect(t.root.querySelector(".set-list-main")).toBe(first);
  });

  it("moves selection and grid references without replacing the focused row or its hover target", () => {
    const members = [member(1, "dir", 100, { id: 1 }), member(2, "top", 50, { id: 2 })];
    const { root, store, controller } = rig({
      deleteSet: view(members), layout: sampleLayout(), viewport: { width: 400, height: 200, pixelRatio: 1 },
    });
    const [first, second] = [...root.querySelectorAll<HTMLElement>(".set-list-main")];
    const jump = first!.querySelector<HTMLButtonElement>(".set-list-open")!;
    const cells = [...root.querySelectorAll(".set-list-cell")];
    jump.focus();
    first!.dispatchEvent(new MouseEvent("mouseenter"));
    store.update({ selection: 1 });
    expect(root.querySelector(".is-selected")).toBe(first);
    store.update({ selection: 2, camera: { zoom: 2, x: 0, y: 0 } });
    expect(root.querySelector(".is-selected")).toBe(second);
    expect(cells[1]!.textContent).toBe(NO_REFERENCE);
    store.update({ selection: null, camera: { zoom: 1, x: 0, y: 0 } });
    expect(root.querySelector(".is-selected")).toBeNull();
    expect(cells.map((cell) => cell.textContent)).toEqual(setListModel(store.get(), "size").groups[0]!.rows.map((r) => r.ref));
    expect(cells[1]!.textContent).not.toBe(NO_REFERENCE);
    expect(document.activeElement).toBe(jump);
    expect(root.querySelector(".set-list-main")).toBe(first);
    expect(controller.hoverList).toHaveBeenCalledExactlyOnceWith(1, true);
    expect(controller.clearHover).not.toHaveBeenCalled();
    first!.dispatchEvent(new MouseEvent("mouseleave"));
    expect(controller.clearHover).toHaveBeenCalledOnce();
  });

  it("keeps a row while the host changes available actions, including a pending confirmation", () => {
    const { root, store, controller } = rig();
    const edit = root.querySelector<HTMLButtonElement>(".set-list-main .set-list-remove")!;
    const jump = root.querySelector<HTMLButtonElement>(".set-list-open")!;
    jump.focus();
    const review = { ...status(false), reviewEnabled: true };
    store.update({ status: review });
    expect(document.activeElement).toBe(jump);
    expect(root.querySelector(".set-list-undo")).not.toBeNull();
    store.update({ status: { ...review, deleteState: "confirming" } });
    expect(edit.disabled).toBe(true);
    edit.click();
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
    store.update({ status: status() });
    expect(edit.disabled).toBe(false);
    expect(document.activeElement).toBe(jump);
    edit.click();
    expect(controller.set.removeEntries).toHaveBeenCalledExactlyOnceWith([1], 5);
  });

  it("refreshes an offscreen reference when the row returns, even after a layout change", () => {
    let notify!: (changes: { target: Element; isIntersecting: boolean }[]) => void;
    vi.stubGlobal("IntersectionObserver", class {
      constructor(callback: typeof notify) { notify = callback; }
      observe() {}
      unobserve() {}
      disconnect() {}
    });
    try {
      const { root, store } = rig({
        deleteSet: view([member(2, "top", 50, { id: 2 })]),
        layout: sampleLayout(), viewport: { width: 400, height: 200, pixelRatio: 1 },
      });
      const target = root.querySelector(".set-list-row")!;
      const cell = target.querySelector(".set-list-cell")!;
      const before = cell.textContent;
      expect(before).not.toBe(NO_REFERENCE);
      notify([{ target, isIntersecting: false }]);
      store.update({ camera: { zoom: 2, x: 0, y: 0 }, layout: sampleLayout() });
      expect(cell.textContent).toBe(before);
      notify([{ target, isIntersecting: true }]);
      expect(cell.textContent).toBe(NO_REFERENCE);
      store.update({ camera: { zoom: 1, x: 0, y: 0 } });
      expect(cell.textContent).toBe(before);
    } finally {
      vi.unstubAllGlobals();
    }
  });

  it("reuses unchanged entries with the current revision but retires a group when its members change", () => {
    const pair = [member(1, "dir/a", 100), member(2, "dir/b", 50)];
    const { root, store, controller } = rig({ deleteSet: view(pair) });
    const group = () => root.querySelector<HTMLButtonElement>(".set-list-group .set-list-remove")!;
    const oldGroup = group();
    const [edit, old] = [...root.querySelectorAll<HTMLButtonElement>(".set-list-main .set-list-remove")];
    edit!.focus();
    store.update({ deleteSet: structuredClone(store.get().deleteSet!) });
    expect(group()).toBe(oldGroup);
    store.update({ deleteSet: { ...view([pair[0]!, member(3, "dir/c", 50)]), revision: 6 } });
    expect(document.activeElement).toBe(edit);
    old!.click();
    oldGroup.click();
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
    edit!.click();
    group().click();
    expect(controller.set.removeEntries.mock.calls).toEqual([[[1], 6], [[1, 3], 6]]);
  });

  it("drops the hover of a removed row exactly once and ignores its old controls", () => {
    const { root, store, controller } = rig();
    const row = root.querySelector<HTMLElement>(".set-list-main")!;
    row.dispatchEvent(new MouseEvent("mouseenter"));
    store.update({ hover: { source: "list", row: true, id: 101, slot: -1, pointer: null } });
    store.update({ deleteSet: view(MEMBERS.slice(1)) });
    expect(controller.clearHover).toHaveBeenCalledOnce();
    row.dispatchEvent(new MouseEvent("mouseleave"));
    row.dispatchEvent(new MouseEvent("mouseenter"));
    row.click();
    expect(controller.clearHover).toHaveBeenCalledOnce();
    expect(controller.hoverList).toHaveBeenCalledOnce();
    expect(controller.goToPlace).not.toHaveBeenCalled();
  });

  it("retires old controls on a new scan even with identical paths and entry numbers", () => {
    const { root, store, controller } = rig();
    const old = root.querySelector<HTMLElement>(".set-list-main")!;
    const group = root.querySelector<HTMLButtonElement>(".set-list-group .set-list-remove")!;
    old.dispatchEvent(new MouseEvent("mouseenter"));
    store.update({
      deleteSet: { ...view(MEMBERS), scanId: 2 }, status: { ...status(), scanId: 2 },
      hover: { source: "list", row: true, id: 102, slot: -1, pointer: null },
    });
    old.click();
    group.click();
    expect(controller.goToPlace).not.toHaveBeenCalled();
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
    expect(controller.clearHover).not.toHaveBeenCalled();
    root.querySelector<HTMLElement>(".set-list-main")!.click();
    expect(controller.goToPlace).toHaveBeenCalledExactlyOnceWith(101, MEMBERS[0]!.path);
  });

  it("shows marks, exclusions and Undo when the host only allows review", () => {
    const t = rig({ status: { ...status(false), reviewEnabled: true } });
    expect(t.root.querySelectorAll(".set-list-row")).toHaveLength(MEMBERS.length);
    expect(t.root.querySelector(".set-list-note")!.textContent).toContain("File deletion is off");
    expect(t.root.querySelector(".set-list-delete")).toBeNull();
    t.root.querySelector<HTMLButtonElement>(".set-list-undo")!.click();
    expect(t.controller.set.undo).toHaveBeenCalledOnce();
    expect(t.controller.set.deleteAll).not.toHaveBeenCalled();
    t.store.update({ status: status() });
    expect(t.root.querySelector(".set-list-undo")).toBeNull();
    expect(t.root.querySelector(".set-list-delete")).not.toBeNull();
  });

  it("has Clear at the left of the foot and the one red button named by its result", () => {
    const t = rig();
    const foot = t.root.querySelector(".set-list-foot")!;
    const [clear, del] = [...foot.querySelectorAll<HTMLButtonElement>("button")];
    expect(clear!.textContent).toBe("Unmark all");
    expect(del!.textContent).toMatch(/^Delete 5 items · .+…$/);
    del!.click();
    expect(t.controller.set.deleteAll).toHaveBeenCalled();
    clear!.click();
    expect(t.controller.set.clear).toHaveBeenCalled();
  });

  it("is hidden on sheet I and has no foot with delete off", () => {
    const t = rig({ sheet: "disk" });
    expect(t.root.hidden).toBe(true);
    t.store.update({ sheet: "set", status: status(false), deleteSet: null });
    expect(t.root.hidden).toBe(false);
    expect(t.root.querySelector<HTMLElement>(".set-list-foot")!.hidden).toBe(true);
  });
});

describe("excluded items in a review-only list", () => {
  const path = ROOT + "/Videos/Northern lights.mov";
  function review(id: number | null = 81, scanId = 1) {
    const kept = { entry: 42, path, id, allocated: 8.2e9, files: 1, changed: null, unsure: null };
    const folder = member(6, "Videos", 25.4e9, { kept: [kept] });
    const t = rig({ status: { ...status(false), reviewEnabled: true }, deleteSet: { ...view([folder]), scanId } });
    const excluded = t.root.querySelector<HTMLElement>(".set-list-kept")!;
    const name = excluded.querySelector<HTMLButtonElement>(".set-list-open")!;
    const include = excluded.querySelector<HTMLButtonElement>(".set-list-remove")!;
    return { ...t, excluded, name, include };
  }

  it("uses the child's own ID, full path and hover, with no change to the review", () => {
    const { excluded, name, controller } = review();
    excluded.dispatchEvent(new MouseEvent("mouseenter"));
    expect(controller.hoverList).toHaveBeenCalledWith(81, true);
    name.querySelector<HTMLElement>(".set-list-name")!.click();
    expect(controller.goToPlace).toHaveBeenCalledExactlyOnceWith(81, path);
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
    expect(controller.set.unkeepEntry).not.toHaveBeenCalled();
    expect(name.getAttribute("aria-label")).toContain(path);
    expect(name.tabIndex).toBe(0);
  });

  it.each([[null, 1], [81, 2]])("never navigates to the parent for a missing or stale target (%s, %s)", (id, scan) => {
    const { excluded, name, controller } = review(id, scan!);
    expect(name.disabled).toBe(true);
    excluded.click();
    name.click();
    expect(controller.goToPlace).not.toHaveBeenCalled();
    expect(controller.set.unkeepEntry).not.toHaveBeenCalled();
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
  });

  it("copies the exact focused path and keeps keyboard actions away from the parent", () => {
    const { name, controller, root } = review();
    const listener = vi.fn();
    root.addEventListener("keydown", listener);
    name.focus();
    for (const key of ["c", "Enter", " ", "Backspace", "Delete"]) {
      name.dispatchEvent(new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true }));
    }
    expect(controller.copyText).toHaveBeenCalledExactlyOnceWith(path, "Path copied.");
    expect(listener).not.toHaveBeenCalled();
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
    expect(controller.set.unkeepEntry).not.toHaveBeenCalled();
  });

  it("includes exactly the displayed exclusion and never opens or changes its parent", () => {
    const { include, controller } = review();
    expect(include.textContent).toBe("Include");
    expect(include.tabIndex).toBe(0);
    expect(include.title).toContain(path);
    expect(include.getAttribute("aria-label")).toContain("To delete");
    include.click();
    expect(controller.set.unkeepEntry).toHaveBeenCalledExactlyOnceWith(42, 5);
    expect(controller.goToPlace).not.toHaveBeenCalled();
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
  });

  it("keeps keyboard focus on the same entry after a reflow and ignores a replaced revision", () => {
    const { include, controller, store } = review();
    include.focus();
    store.update({ viewport: { width: 900, height: 640, pixelRatio: 1 } });
    expect(document.activeElement?.textContent).toBe("Include");
    const old = document.activeElement as HTMLButtonElement;
    store.update({ deleteSet: { ...store.get().deleteSet!, revision: 6, members: [] } });
    old.click();
    expect(controller.set.unkeepEntry).not.toHaveBeenCalled();
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
    expect(controller.goToPlace).not.toHaveBeenCalled();
  });

  it("keeps M on the focused exclusion even when another map item is selected", () => {
    const { root, store, controller } = review();
    store.update({ selection: 106 });
    const name = root.querySelector<HTMLButtonElement>(".set-list-kept .set-list-open")!;
    name.focus();
    name.dispatchEvent(new KeyboardEvent("keydown", { key: "ь", code: "KeyM", bubbles: true, cancelable: true }));
    expect(controller.set.unkeepEntry).toHaveBeenCalledExactlyOnceWith(42, 5);
    expect(controller.set.removeEntries).not.toHaveBeenCalled();
    expect(controller.goToPlace).not.toHaveBeenCalled();
  });
});

describe("the result of the last delete in the list", () => {
  const done = (path: string, bytes: number) => ({ path, state: "removed", reason: null, estimate: { files: 10, bytes }, removed: { files: 10, bytes }, errors: 0, messages: [] });
  const progress = {
    state: "failed",
    scanId: 1,
    total: { places: 3, files: 1_996_915, bytes: 0 },
    removed: { files: 1_794_653, bytes: 0 },
    current: null,
    members: [
      {
        path: `${ROOT}/Photos/cache`,
        state: "failed",
        reason: null,
        estimate: { files: 1_996_895, bytes: 57.1e9 },
        removed: { files: 1_794_633, bytes: 16.2e9 },
        errors: 202_272,
        messages: Array.from({ length: 20 }, (_, k) => `${ROOT}/Photos/cache/x${k}: Permission denied`),
      },
      done(`${ROOT}/gone/a`, 300e9),
      done(`${ROOT}/gone/b`, 3e9),
    ],
    errors: 202_272,
    problem: null,
    result: null,
    rescan: true,
    elapsedMs: 5,
  };
  const result = { setDeletion: { phase: "failed" as const, progress: progress as never, message: null, revision: 5 } };

  it("without the counts of the server (an older one): the causes from the messages; the foot has no phase", () => {
    const t = rig(result);
    const box = t.root.querySelector<HTMLElement>(".set-list-outcome")!;
    expect(box.hidden).toBe(false);
    expect(box.classList.contains("is-error")).toBe(true);
    const lines = [...box.querySelectorAll(":scope > p, .set-list-cause > p")].map((p) => p.textContent);
    expect(lines).toEqual([
      `Deleted 2 items, ${formatFigure(303e9)}.`,
      "1 item was deleted in part: 202,262 files could not be deleted.",
      "Why: files without permission to delete them (“Permission denied”), in each of the first 20 errors.",
      "Delete tries again.",
    ]);
    const examples = box.querySelector("details")!;
    expect(examples.open).toBe(false);
    expect([...examples.querySelectorAll("li")].map((li) => li.textContent)).toEqual(["Photos/cache/x0", "Photos/cache/x1", "Photos/cache/x2"]);
    expect(t.root.querySelector<HTMLElement>(".set-list-phase")!.hidden).toBe(true);
  });

  const withCauses = (causes: { denied: number; locked: number; other: number }, messages: string[]) => {
    const p = structuredClone(progress) as typeof progress & { members: Record<string, unknown>[] };
    p.members[0] = { ...p.members[0], errors: causes.denied + causes.locked + causes.other, causes, messages };
    return { setDeletion: { phase: "failed" as const, progress: p as never, message: null, revision: 5 } };
  };
  const lines = (root: HTMLElement) => [...root.querySelectorAll(".set-list-outcome > p")].map((p) => p.textContent);

  it("with the counts of the server, one cause: one short line for what is left, what to do, the examples closed", () => {
    const locked = Array.from({ length: 20 }, (_, k) => `${ROOT}/Photos/cache/x${k}: locked; left as it is`);
    const t = rig(withCauses({ denied: 0, locked: 202_272, other: 0 }, locked));
    expect(lines(t.root)).toEqual([
      `Deleted 2 items, ${formatFigure(303e9)}.`,
      "1 item was deleted in part. 202,272 files or folders are left: locked.",
      "Delete tries again. Locked files: unlock them first (Finder, Get Info, Locked).",
    ]);
    const details = t.root.querySelectorAll(".set-list-outcome details");
    expect(details).toHaveLength(1);
    expect(details[0]!.querySelector("summary")!.textContent).toBe("Examples");
    expect([...details[0]!.querySelectorAll("li")].map((li) => li.textContent)).toEqual([
      "Photos/cache/x0 · locked files or folders",
      "Photos/cache/x1 · locked files or folders",
      "Photos/cache/x2 · locked files or folders",
    ]);
  });

  it("with the counts of the server, two causes: one line each; a new scan is named only while it runs", () => {
    const messages = [`${ROOT}/Photos/cache/a: locked; left as it is`, `${ROOT}/Photos/cache/b: permission denied: its folder belongs to another user; left as it is`];
    const t = rig(withCauses({ denied: 12, locked: 202_260, other: 0 }, messages));
    expect(lines(t.root)).toEqual([
      `Deleted 2 items, ${formatFigure(303e9)}.`,
      "1 item was deleted in part. 202,272 files or folders are left:",
      "202,260 locked",
      "12 without permission (folders of another user)",
      "Delete tries again. Locked files: unlock them first (Finder, Get Info, Locked).",
    ]);
    t.store.update({ status: { ...t.store.get().status!, state: "scanning" } });
    expect(lines(t.root).at(-1)).toBe("A new scan runs to show what is left.");
    t.store.update({ status: { ...t.store.get().status!, state: "ready" } });
    expect(lines(t.root).at(-1)).not.toMatch(/scan/);
  });

  it("names the rest of the errors as other reasons, without the hint for locked files", () => {
    const t = rig(withCauses({ denied: 0, locked: 0, other: 3 }, [`${ROOT}/Photos/cache/a: Resource busy`]));
    expect(lines(t.root).slice(1)).toEqual(["1 item was deleted in part. 3 files or folders are left:", "3 for other reasons", "Delete tries again."]);
  });

  it("tags the item left, quietly, and keeps its Unmark and the Delete of the list", () => {
    const t = rig(result);
    const row = [...t.root.querySelectorAll<HTMLElement>(".set-list-row")].find((r) => r.textContent!.includes("cache/") && r.classList.contains("is-left"))!;
    expect(row.querySelector(".set-list-left")!.textContent).toBe(`left from the last delete · ${formatFigure(57.1e9 - 16.2e9)}`);
    const unmark = row.querySelector<HTMLButtonElement>(".set-list-remove")!;
    expect(unmark.disabled).toBe(false);
    expect(t.root.querySelectorAll(".set-list-row.is-left")).toHaveLength(1);
    expect(t.root.querySelector<HTMLButtonElement>(".set-list-delete")!.disabled).toBe(false);
  });

  it("keeps an open list of examples open while the list is drawn again, and goes with the result", () => {
    const t = rig(result);
    const details = t.root.querySelector("details")!;
    details.open = true;
    t.store.update({ selection: 101 });
    expect(t.root.querySelector("details")).toBe(details);
    t.store.update({ setDeletion: null });
    expect(t.root.querySelector<HTMLElement>(".set-list-outcome")!.hidden).toBe(true);
  });
});
