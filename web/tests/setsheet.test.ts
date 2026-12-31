import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { MockNode } from "../mock/tree.ts";
import { ApiError } from "../src/api/errors.ts";
import { Kind } from "../src/api/types.ts";
import { formatFigure } from "../src/format/format.ts";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { buildLayout, type TreemapLayout } from "../src/model/layout.ts";
import { layoutSetMarks, SetMark } from "../src/model/setmarks.ts";
import { isSetMapFor, ROOT_ID, setLook, setMapView, staleSetMap } from "../src/model/setsheet.ts";
import { canDeleteSet, initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { bytesPerPixel, hiddenPlacesNote, setBandModel } from "../src/views/legend.ts";
import { highlightFor } from "../src/views/mapview.ts";
import { railModel } from "../src/views/rail.ts";
import { setListModel } from "../src/views/setlistmodel.ts";
import { gridCell, mapReference, NO_REFERENCE, sheetGrid } from "../src/views/sheetframe.ts";
import { makeServer, sampleLayout } from "./helpers.ts";

const flush = () => new Promise<void>((resolve) => setImmediate(resolve));
const settle = async () => {
  for (let i = 0; i < 30; i++) await flush();
};

let controllers: Controller[] = [];

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
  controllers = [];
});

afterEach(() => {
  for (const c of controllers) c.stop();
  vi.useRealTimers();
});

async function ready(deleteOn = true) {
  const { server, api } = makeServer(deleteOn ? { delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } } : {});
  const store = createStore<AppState>(initialState("light"));
  let hash = "";
  const history: HashHistory = { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
  const controller = new Controller(api, store, history, DEFAULT_TIMING);
  controllers.push(controller);
  controller.resize(800, 600, 1);
  await controller.start();
  server.finishScan();
  await controller.poll();
  await settle();
  return { server, api, store, controller, tree: () => server.currentTree! };
}

function firstDir(node: MockNode): MockNode {
  const dir = node.children.find((c) => c.kind === Kind.Dir && c.children.length > 1);
  if (!dir) throw new Error("no folder");
  return dir;
}

/** Puts two places of the tree in the set, one inside the first folder: their node ids. */
async function twoPlaces(t: Awaited<ReturnType<typeof ready>>): Promise<number[]> {
  const a = firstDir(t.tree().root);
  const inner = a.children.find((c) => c.kind === Kind.Dir) ?? a.children[0]!;
  const other = t.tree().root.children.find((c) => c !== a)!;
  for (const node of [inner, other]) await t.api.addToSet(node.id, t.server.set.revision);
  await t.controller.set.refresh();
  await settle();
  return [inner.id, other.id];
}

describe("the map of sheet II", () => {
  it("shows the scan root, and sheet I its folder again, the same map, without asking for it", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    await t.controller.navigateTo(a.id);
    await settle();
    const folderMap = t.store.get().layout!;
    expect(folderMap.rootId).toBe(a.id);
    t.controller.showSheet("set");
    await settle();
    const rootMap = t.store.get().layout!;
    expect(rootMap.rootId).toBe(ROOT_ID);
    expect(rootMap.set).toBeNull();
    expect(t.store.get().current?.id).toBe(a.id);
    const treemap = vi.spyOn(t.api, "treemap");
    t.controller.showSheet("disk");
    expect(t.store.get().layout).toBe(folderMap);
    t.controller.showSheet("set");
    expect(t.store.get().layout).toBe(rootMap);
    await settle();
    expect(treemap).not.toHaveBeenCalled();
  });

  it("asks ahead on sheet I for the map of sheet II at its size, so the switch shows it at once and asks for nothing", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    await t.controller.navigateTo(a.id);
    await settle();
    const folderMap = t.store.get().layout!;
    const treemap = vi.spyOn(t.api, "treemap");
    await t.controller.prefetchSetMap({ width: 600, height: 600 });
    await settle();
    expect(treemap).toHaveBeenCalledTimes(1);
    expect(treemap.mock.calls[0]![0]).toMatchObject({ id: ROOT_ID, w: 600, h: 600 });
    // Sheet I is untouched: its map, and no loading.
    expect(t.store.get().layout).toBe(folderMap);
    expect(t.store.get().layoutLoading).toBe(false);
    // Asked again for the same size: the map is here.
    await t.controller.prefetchSetMap({ width: 600, height: 600 });
    expect(treemap).toHaveBeenCalledTimes(1);
    // The switch: the column of sheet II (opened there) gives the map that size in the same round, and the map of the root shows with it.
    const seen: (TreemapLayout | null)[] = [];
    t.store.subscribe((s, prev) => {
      seen.push(s.layout);
      if (s.sheet !== prev.sheet) t.controller.resize(600, 600, 1);
    });
    t.controller.showSheet("set");
    const shown = t.store.get().layout!;
    expect(shown.rootId).toBe(ROOT_ID);
    expect([shown.width, shown.height]).toEqual([600, 600]);
    await settle();
    expect(treemap).toHaveBeenCalledTimes(1);
    expect(seen.filter((l) => l !== folderMap && l !== shown)).toEqual([]);
  });

  it("keeps the map of sheet I until the map of the root is here: never an empty map", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    await t.controller.navigateTo(a.id);
    await settle();
    const seen: (TreemapLayout | null)[] = [];
    t.store.subscribe((s) => seen.push(s.layout));
    t.controller.showSheet("set");
    await settle();
    expect(seen.every((l) => l !== null)).toBe(true);
  });

  it("shows only the set from treemap?set=1, with the count of the places too small to draw", async () => {
    const t = await ready();
    await twoPlaces(t);
    t.controller.showSheet("set");
    await settle();
    const treemap = vi.spyOn(t.api, "treemap");
    t.controller.setSetView("only");
    await settle();
    expect(treemap).toHaveBeenCalledTimes(1);
    expect(treemap.mock.calls[0]![0]).toMatchObject({ id: ROOT_ID, set: true });
    const map = t.store.get().layout!;
    expect(map.set).not.toBeNull();
    expect(map.set!.revision).toBe(t.store.get().deleteSet!.revision);
    // Back on the disk: the map of the root is still here.
    t.controller.setSetView("disk");
    expect(t.store.get().layout!.set).toBeNull();
    t.controller.setSetView("only");
    expect(t.store.get().layout).toBe(map);
    await settle();
    expect(treemap).toHaveBeenCalledTimes(1);
  });

  it("asks for the map of only the set again after a change of the set", async () => {
    const t = await ready();
    const [inner] = await twoPlaces(t);
    t.controller.showSheet("set");
    t.controller.setSetView("only");
    await settle();
    const before = t.store.get().layout!;
    const entry = t.store.get().deleteSet!.members.find((m) => m.id === inner)!.entry;
    await t.controller.set.removeEntry(entry);
    await settle();
    const after = t.store.get().layout!;
    expect(after).not.toBe(before);
    expect(after.set!.revision).toBe(t.store.get().deleteSet!.revision);
    expect(after.slotOf.has(inner)).toBe(false);
  });

  it("disarms outdated rectangles and retries their map even when the scan has not changed", async () => {
    const t = await ready();
    const [inner, other] = await twoPlaces(t);
    t.controller.showSheet("set");
    t.controller.setSetView("only");
    await settle();
    const layout = t.store.get().layout!;
    const slot = layout.slotOf.get(inner!)!;
    expect(slot).toBeGreaterThan(0);
    t.controller.hoverMap(slot, { x: 10, y: 10 });
    await t.controller.openChainMenu(inner!, 10, 10);
    expect(t.store.get().menu?.kind).toBe("chain");
    const request = vi.spyOn(t.api, "treemap").mockRejectedValueOnce(new TypeError("Failed to fetch"))
      .mockRejectedValueOnce(new TypeError("Failed to fetch"));
    const entry = t.store.get().deleteSet!.members.find((m) => m.id === inner)!.entry;
    await t.controller.set.removeEntry(entry);
    await settle();
    const add = vi.spyOn(t.api, "addToSet");
    const single = vi.spyOn(t.api, "deleteItem");
    const batch = vi.spyOn(t.api, "deleteTheSet");
    expect(t.store.get().menu).toBeNull();
    for (let failure = 0; failure < 2; failure++) {
      if (failure) await t.controller.poll();
      expect(t.store.get().layout).toBe(layout);
      expect(staleSetMap(t.store.get())).toBe(true);
      expect(canDeleteSet(t.store.get())).toBe(false);
      const list = setListModel(t.store.get(), "size");
      expect(list.canEdit).toBe(true);
      expect(list.groups[0]!.rows[0]!.ref).toBe(NO_REFERENCE);
      t.controller.hoverMap(slot, { x: 15, y: 15 });
      t.controller.clickSlot(slot);
      t.controller.shiftClickSlot(slot);
      t.controller.markKeyTarget();
      await t.controller.descend(slot, -1);
      await t.controller.openChainMenu(inner!, 10, 10);
      await t.controller.set.toggle(inner!);
      await t.controller.itemDelete.start(inner!);
      await t.controller.set.deleteAll();
      expect(t.store.get()).toMatchObject({ sheet: "set", menu: null, hover: null, selection: null });
      expect(t.store.get().deleteSet!.members.map(m => m.id)).toEqual([other]);
      for (const call of [add, single, batch]) expect(call).not.toHaveBeenCalled();
    }
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.retryMs);
    await settle();
    expect(request).toHaveBeenCalledTimes(3);
    expect(staleSetMap(t.store.get())).toBe(false);
    expect(canDeleteSet(t.store.get())).toBe(true);
    expect(setListModel(t.store.get(), "size").groups[0]!.rows[0]!.ref).not.toBe(NO_REFERENCE);
    const updated = t.store.get().layout!;
    expect(updated.set!.revision).toBe(t.store.get().deleteSet!.revision);
    expect(updated.slotOf.has(inner!)).toBe(false);
    t.controller.clickSlot(updated.slotOf.get(other!)!);
    expect(t.store.get().selection).toBe(other);
  });

  it("keeps a review file error in the sheet, drops stale marks and recovers at the same revision", async () => {
    const t = await ready();
    const [inner] = await twoPlaces(t);
    t.controller.showSheet("set");
    t.controller.setSetView("only");
    await settle();
    const before = t.store.get().deleteSet!;
    expect(t.store.get().layout?.set?.revision).toBe(before.revision);
    const reason = "delete-set.json uses unsupported format 2. Restore a backup.";
    const read = vi.spyOn(t.api, "deleteSet").mockRejectedValue(new ApiError(503, "set_unavailable", reason));
    const notify = vi.spyOn(t.controller, "notify");
    const submit = vi.spyOn(t.api, "deleteTheSet");
    const undo = vi.spyOn(t.api, "undoSet");
    const remove = vi.spyOn(t.api, "removeFromSet");
    await t.controller.set.refresh();
    for (let poll = 0; poll < 2; poll++) {
      await t.controller.poll();
      await settle();
      const state = t.store.get();
      expect(state.status?.set?.places).toBe(2);
      expect(state.deleteSet).toBeNull();
      expect(setListModel(state, "place")).toMatchObject({
        note: expect.stringContaining(reason), empty: false, groups: [], canDelete: false, canEdit: false,
      });
      expect(railModel(state)[1]).toMatchObject({ title: expect.stringContaining(reason), sign: false, quiet: null, sum: "error" });
      expect(setBandModel(state)).toEqual({ view: "disk", onlyOffered: false });
      expect(state.layout?.set).toBeNull();
      expect(layoutSetMarks(state.layout, state.deleteSet, state.current)).toBeNull();
      expect(setLook(state, "only")).toBeNull();
      await t.controller.set.toggle(inner!);
      await t.controller.set.undo();
      await t.controller.set.deleteAll();
    }
    expect(read).toHaveBeenCalledTimes(3);
    for (const action of [notify, submit, undo, remove]) expect(action).not.toHaveBeenCalled();

    read.mockRestore();
    await t.controller.poll();
    await settle();
    const restored = t.store.get();
    expect(restored.reviewError).toBeNull();
    expect(restored.deleteSet).toEqual(before);
    expect(setBandModel(restored)).toEqual({ view: "only", onlyOffered: true });
    expect(restored.layout?.set?.revision).toBe(before.revision);
    expect(canDeleteSet(restored)).toBe(true);
    expect(railModel(restored)[1]!.sign).toBe(true);
  });

  it("a marked map that cannot read the review file invalidates an older list request", async () => {
    const t = await ready();
    await twoPlaces(t);
    t.controller.showSheet("set");
    await settle();
    const original = t.store.get().deleteSet!;
    let finish!: () => void;
    vi.spyOn(t.api, "deleteSet").mockImplementationOnce(() => new Promise(resolve => {
      finish = () => resolve(original);
    }));
    const pending = t.controller.set.refresh();
    const error = new ApiError(503, "set_unavailable", "Invalid exclusion.");
    vi.spyOn(t.api, "treemap").mockRejectedValueOnce(error);
    t.controller.setSetView("only");
    await settle();
    finish();
    await pending;
    expect(t.store.get().deleteSet).toBeNull();
    expect(t.store.get().reviewError).toContain(error.message);
    expect(canDeleteSet(t.store.get())).toBe(false);
    await t.controller.poll();
    await settle();
    expect(t.store.get().deleteSet).toEqual(original);
    expect(canDeleteSet(t.store.get())).toBe(true);
  });

  it("waits for the list when a map from another client's revision arrives first", async () => {
    const t = await ready();
    await twoPlaces(t);
    t.controller.showSheet("set");
    await settle();
    const old = t.store.get().deleteSet!;
    t.server.set.removeEntries([old.members[0]!.entry]);
    t.controller.setSetView("only");
    await settle();
    expect(t.store.get().layout!.set!.revision).toBeGreaterThan(old.revision);
    expect(staleSetMap(t.store.get())).toBe(true);
    await t.controller.poll();
    await settle();
    expect(staleSetMap(t.store.get())).toBe(false);
    expect(t.store.get().deleteSet!.places).toBe(1);
  });

  it("shows the map of the root with delete off, and only the set is not offered", async () => {
    const t = await ready(false);
    t.controller.showSheet("set");
    t.controller.setSetView("only");
    await settle();
    expect(setMapView(t.store.get())).toBe("disk");
    expect(t.store.get().layout!.set).toBeNull();
    expect(t.store.get().layout!.rootId).toBe(ROOT_ID);
  });

  it("asks again after a resize, and sheet I gets its own new map when it shows again", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    await t.controller.navigateTo(a.id);
    await settle();
    t.controller.showSheet("set");
    await settle();
    t.controller.resize(700, 500, 1);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.resizeDebounceMs + 10);
    await settle();
    expect(t.store.get().layout).toMatchObject({ rootId: ROOT_ID, width: 700, height: 500 });
    t.controller.showSheet("disk");
    await settle();
    expect(t.store.get().layout).toMatchObject({ rootId: a.id, width: 700, height: 500 });
  });

  it("stays on the root after a new tree, and sheet I shows its folder of the new tree", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    await t.controller.navigateTo(a.id);
    await settle();
    t.controller.showSheet("set");
    await settle();
    await t.controller.rescan();
    t.server.finishScan();
    await t.controller.poll();
    await settle();
    const s = t.store.get();
    expect(s.sheet).toBe("set");
    expect(s.layout).toMatchObject({ rootId: ROOT_ID, scanId: s.status!.scanId });
    t.controller.showSheet("disk");
    await settle();
    expect(t.store.get().layout).toMatchObject({ rootId: s.current!.id, scanId: s.status!.scanId });
    expect(t.store.get().current!.path).toBe(a.path);
  });

  it("hatches the places of the set on the map of the root while sheet I shows a folder", async () => {
    const t = await ready();
    const [inner, other] = await twoPlaces(t);
    const a = firstDir(t.tree().root);
    await t.controller.navigateTo(a.id);
    t.controller.showSheet("set");
    await settle();
    const s = t.store.get();
    const marks = layoutSetMarks(s.layout, s.deleteSet, s.current)!;
    for (const id of [inner, other]) {
      const slot = s.layout!.slotOf.get(id);
      if (slot !== undefined) expect(marks[slot]).toBe(SetMark.In);
    }
    expect(marks[0]).toBe(SetMark.None);
  });

  it("goes to sheet I on a double click: the place of the set opens in its folder, selected", async () => {
    const t = await ready();
    const [inner] = await twoPlaces(t);
    t.controller.showSheet("set");
    await settle();
    const layout = t.store.get().layout!;
    const slot = layout.slotOf.get(inner)!;
    // The deepest block inside the place stands for the place.
    let block = slot;
    while (layout.firstChild[block] !== -1) block = layout.firstChild[block]!;
    await t.controller.descend(block, -1);
    await settle();
    const s = t.store.get();
    const parent = t.tree().byId.get(inner)!.parent!;
    expect(s.sheet).toBe("disk");
    expect(s.current?.id).toBe(parent.id);
    expect(s.selection).toBe(inner);
    expect(s.layout?.rootId).toBe(parent.id);
  });

  it("goes to sheet I on a double click on a place of the root: the root stays, the place is selected", async () => {
    const t = await ready();
    const [, other] = await twoPlaces(t);
    t.controller.showSheet("set");
    await settle();
    const layout = t.store.get().layout!;
    await t.controller.descend(layout.slotOf.get(other)!, -1);
    await settle();
    const s = t.store.get();
    expect(s.sheet).toBe("disk");
    expect(s.current?.id).toBe(ROOT_ID);
    expect(s.selection).toBe(other);
  });

  it("marks the block of a row: a hover of a list row outlines its block on the map of sheet II", async () => {
    const t = await ready();
    const [inner] = await twoPlaces(t);
    t.controller.showSheet("set");
    await settle();
    t.controller.hoverList(inner);
    const s = t.store.get();
    const slot = s.layout!.slotOf.get(inner)!;
    expect(highlightFor(s).hover).toBe(slot);
  });
});

describe("model of sheet II", () => {
  const root = (set: TreemapLayout["set"] = null, rootId = ROOT_ID) =>
    buildLayout({ scanId: 1, rootId, width: 100, height: 50, truncated: false, rects: [[rootId, -1, 0, 1, -1, 0, 0, 100, 50]], labels: {}, values: { [rootId]: 5000 }, set });

  it("offers only the set with delete on", () => {
    expect(setMapView({ setView: "only", status: { deleteEnabled: true } })).toBe("only");
    expect(setMapView({ setView: "only", status: { deleteEnabled: false } })).toBe("disk");
    expect(setMapView({ setView: "disk", status: { deleteEnabled: true } })).toBe("disk");
  });

  it("knows a map of sheet II by its root, its scan and the revision of the set", () => {
    const plain = root();
    const only = root({ revision: 4, hidden: 0, hiddenAllocated: 0 });
    expect(isSetMapFor(plain, "disk", 1, 4)).toBe(true);
    expect(isSetMapFor(plain, "disk", 2, 4)).toBe(false);
    expect(isSetMapFor(root(null, 7), "disk", 1, 4)).toBe(false);
    expect(isSetMapFor(plain, "only", 1, 4)).toBe(false);
    expect(isSetMapFor(only, "only", 1, 4)).toBe(true);
    expect(isSetMapFor(only, "only", 1, 5)).toBe(false);
    expect(isSetMapFor(only, "disk", 1, 4)).toBe(false);
  });

  it("veils the map of the root on sheet II only, and keeps the veil while only the set is on its way", () => {
    const base = { ...initialState("light"), status: { deleteEnabled: true } as AppState["status"] };
    const plain = root();
    const only = root({ revision: 1, hidden: 0, hiddenAllocated: 0 });
    expect(setLook({ ...base, sheet: "disk", layout: plain }, null)).toBeNull();
    expect(setLook({ ...base, sheet: "set", layout: plain }, null)).toBe("disk");
    expect(setLook({ ...base, sheet: "set", layout: only, setView: "only" }, "disk")).toBe("only");
    expect(setLook({ ...base, sheet: "set", layout: plain, setView: "only" }, "disk")).toBe("disk");
    // From sheet I at the root straight to only the set: the plain map stays plain until the set map comes.
    expect(setLook({ ...base, sheet: "set", layout: plain, setView: "only" }, null)).toBeNull();
    // The map of a folder of sheet I, still shown while the root is on its way.
    expect(setLook({ ...base, sheet: "set", layout: root(null, 9) }, null)).toBeNull();
  });

  it("says why sheet II has no place, in the column of the list", () => {
    const base = { ...initialState("light"), phase: "ready" as const, sheet: "set" as const };
    const status = (deleteEnabled: boolean, places: number) => ({ deleteEnabled, set: deleteEnabled ? { revision: 1, places } : null }) as AppState["status"];
    const note = (state: AppState) => setListModel(state, "place").note;
    expect(note({ ...base, status: status(false, 0) })).toBe("Delete is off. Start the server with --allow-delete to mark and delete.");
    expect(note({ ...base, status: status(true, 0) })).toBe("Nothing is marked to delete. Press M on a file or folder, or Shift-click it on the map.");
    expect(note({ ...base, status: status(true, 3) })).toBeNull();
    expect(note({ ...base, sheet: "disk", status: status(true, 0) })).toBeNull();
  });

  it("counts the places too small to draw under the map of only the set", () => {
    const base = { ...initialState("light"), sheet: "set" as const };
    expect(hiddenPlacesNote({ ...base, layout: root({ revision: 1, hidden: 19, hiddenAllocated: 55_100_000 }) })).toBe(`19 more items, ${formatFigure(55_100_000)}`);
    expect(hiddenPlacesNote({ ...base, layout: root({ revision: 1, hidden: 1, hiddenAllocated: 4096 }) })).toBe(`1 more item, ${formatFigure(4096)}`);
    expect(hiddenPlacesNote({ ...base, layout: root({ revision: 1, hidden: 0, hiddenAllocated: 0 }) })).toBeNull();
    expect(hiddenPlacesNote({ ...base, layout: root() })).toBeNull();
  });

  it("gives the true-scale squares the scale of the map of sheet II", () => {
    const base = { ...initialState("light"), sheet: "set" as const };
    const node = { id: 3, allocated: 1e9 } as AppState["current"];
    expect(bytesPerPixel({ ...base, current: node, layout: root() })).toBe(1);
    expect(bytesPerPixel({ ...base, current: node, layout: root({ revision: 1, hidden: 0, hiddenAllocated: 0 }) })).toBe(1);
    expect(bytesPerPixel({ ...base, sheet: "disk", current: node, layout: root() })).toBe(0);
  });
});

describe("map references", () => {
  it("name the cell of the frame grid that holds a point", () => {
    const grid = sheetGrid(840, 560);
    expect(grid.letters.length).toBe(6);
    expect(grid.numbers.length).toBe(4);
    expect(gridCell(grid, 0, 0)).toBe("A1");
    expect(gridCell(grid, 139, 139)).toBe("A1");
    expect(gridCell(grid, 140, 140)).toBe("B2");
    expect(gridCell(grid, 840, 560)).toBe("F4");
    expect(gridCell(grid, -1, 10)).toBeNull();
    expect(gridCell(grid, 10, 561)).toBeNull();
  });

  it("give the cell of the centre of the block of a node on the shown map, or of the block that holds it, or a dash without a map", () => {
    const layout = sampleLayout();
    // Dir 1 is at x 2..122, y 16..98 of a 200 x 100 layout; on a 400 x 200 surface its centre is at 124, 114.
    const surface = { width: 400, height: 200 };
    const grid = sheetGrid(400, 200);
    expect(mapReference(layout, 1, surface)).toBe(gridCell(grid, 124, 114));
    expect(mapReference(layout, 2, surface)).toBe(gridCell(grid, 320, 114));
    // Too small for a block: the small items block of dir (x 104..120, y 32..96), else the root.
    expect(mapReference(layout, 999, surface, ["dir", "small"])).toBe(gridCell(grid, 224, 128));
    expect(mapReference(layout, 999, surface)).toBe(gridCell(grid, 200, 100));
    expect(mapReference(layout, 0, surface)).toBe(gridCell(grid, 200, 100));
    expect(mapReference(null, 1, surface)).toBe(NO_REFERENCE);
  });
});

describe("sheet II and the rest of the page", () => {
  it("keeps a map of sheet I that lands while sheet II is open for sheet I", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    await t.controller.navigateTo(a.id);
    await settle();
    t.controller.resize(700, 500, 1);
    const load = t.controller.loadTreemap();
    t.controller.showSheet("set");
    await load;
    await settle();
    expect(t.store.get().layout!.rootId).toBe(ROOT_ID);
    t.controller.showSheet("disk");
    expect(t.store.get().layout).toMatchObject({ rootId: a.id, width: 700, height: 500 });
  });

  it("opens the menu of the folders above a block of sheet II from the scan root", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    const b = t.tree().root.children.find((c) => c !== a && c.kind === Kind.Dir && c.children.length > 0)!;
    await t.controller.navigateTo(a.id);
    t.controller.showSheet("set");
    await settle();
    const item = b.children[0]!;
    await t.controller.openChainMenu(item.id, 10, 10);
    const menu = t.store.get().menu;
    expect(menu?.kind).toBe("chain");
    if (menu?.kind !== "chain") return;
    expect(menu.rows[0]!.id).toBe(ROOT_ID);
    expect(menu.rows.at(-1)!.id).toBe(item.id);
  });
});
