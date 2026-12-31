import { describe, expect, it } from "vitest";
import type { SetDeleteProgress, SetMember, SetView } from "../src/api/set.ts";
import { Kind, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import { formatFigure } from "../src/format/format.ts";
import { buildLayout } from "../src/model/layout.ts";
import { layoutSetMarks, markOfPath, SetMark, setIds, setMarks } from "../src/model/setmarks.ts";
import { initialState, type AppState, type Deletion, type SetDeletion } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { chainRowActions, chainRowPaths } from "../src/views/chainmenu.ts";
import type { ChainRow } from "../src/model/chain.ts";
import { commandList } from "../src/views/commands.ts";
import { diskModel, diskSplit } from "../src/views/placemodel.ts";
import { runAction } from "../src/views/keys.ts";
import { setListModel } from "../src/views/setlistmodel.ts";
import { causeLine, errorCauses, outcomeKey, reviewPhase, setTarget, setToggleModel, WAIT_TEXT } from "../src/views/setmodel.ts";
import { sampleLayout } from "./helpers.ts";

function member(partial: Partial<SetMember> & { id: number | null }): SetMember {
  return { entry: 1, path: "/r/a", isDir: true, allocated: 1000, files: 10, keptAllocated: 0, changed: null, kept: [], ...partial };
}

function view(members: SetMember[], scanId = 1): SetView {
  const present = members.filter((m) => m.id !== null);
  return {
    scanId,
    revision: 5,
    places: members.length,
    present: present.length,
    allocated: present.reduce((s, m) => s + m.allocated, 0),
    files: present.reduce((s, m) => s + m.files, 0),
    kept: members.reduce((s, m) => s + m.kept.length, 0),
    members,
    warnings: [],
  };
}

function node(partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id: 3,
    name: "x",
    path: "/r/a/x",
    kind: Kind.File,
    allocated: 10,
    logical: 10,
    files: 1,
    dirs: 0,
    created: null,
    modified: null,
    deletable: true,
    protected: null,
    ancestors: [
      { id: 0, name: "/r" },
      { id: 1, name: "a" },
    ],
    ...partial,
  };
}

const status = (partial: Partial<ScanStatus> = {}): ScanStatus => ({
  state: "ready",
  rootPath: "/r",
  scanId: 1,
  scanning: null,
  ready: null,
  error: null,
  volume: null,
  deleteEnabled: true,
  deleteState: "idle",
  set: { revision: 5, places: 1 },
  setDeleteState: "idle",
  build: null,
  ...partial,
});

function state(partial: Partial<AppState> = {}): AppState {
  return { ...initialState("light"), status: status(), ...partial };
}

describe("set marks on the map", () => {
  // root 0 with dir 1 (files 3, 4 and small items) and file 2
  const layout = sampleLayout();

  it("marks the blocks inside a place, and leaves a kept item and what is under it", () => {
    const ids = setIds(view([member({ id: 1, kept: [{ entry: 2, path: "/r/a/4", id: 4, allocated: 1, files: 1, changed: null, unsure: null }] })]));
    expect([...setMarks(layout, ids, [0])!]).toEqual([0, 1, 0, 1, 2, 1]);
  });

  it("marks the whole map when the shown folder is inside a place", () => {
    const ids = setIds(view([member({ id: 9 })]));
    expect([...setMarks(layout, ids, [9, 0])!]).toEqual([1, 1, 1, 1, 1, 1]);
    expect(setMarks(layout, ids, [0])).toBeNull();
  });

  it("follows the members of a chain: a place deep in a chain marks its block", () => {
    const chained = buildLayout({
      scanId: 1,
      rootId: 0,
      width: 100,
      height: 100,
      truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 100, 100],
        [1, 0, 1, 1, -1, 0, 0, 100, 100],
        [5, 1, 4, 0, 1, 0, 0, 100, 100],
      ],
      labels: {},
      chains: { "1": [7, 8] },
    });
    expect([...setMarks(chained, setIds(view([member({ id: 8 })])), [0])!]).toEqual([0, 1, 1]);
  });

  it("marks the whole map when the one child of the shown folder (its chain) is a place", () => {
    const chained = buildLayout({
      scanId: 1,
      rootId: 0,
      width: 100,
      height: 100,
      truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 100, 100],
        [5, 0, 1, 0, 1, 0, 0, 50, 100],
        [6, 0, 1, 0, 1, 50, 0, 50, 100],
      ],
      labels: {},
      chains: { "0": [7] },
    });
    expect([...setMarks(chained, setIds(view([member({ id: 7 })])), [0])!]).toEqual([1, 1, 1]);
  });

  it("marks nothing when the view belongs to another tree", () => {
    const shown = { id: 0, ancestors: [] };
    expect(layoutSetMarks(layout, view([member({ id: 1 })], 2), shown)).toBeNull();
    expect(layoutSetMarks(layout, view([member({ id: 1 })], 1), shown)).not.toBeNull();
  });

  it("the nearest named ancestor decides", () => {
    const ids = new Map([
      [1, SetMark.In],
      [2, SetMark.Kept],
      [3, SetMark.In],
    ]);
    expect(markOfPath(ids, [0, 1, 2])).toBe(SetMark.Kept);
    expect(markOfPath(ids, [0, 1, 2, 3])).toBe(SetMark.In);
    expect(markOfPath(ids, [0])).toBe(SetMark.None);
  });
});

describe("the set toggle and its words", () => {
  const keptX = { entry: 2, path: "/r/a/x", id: 3, allocated: 10, files: 1, changed: null, unsure: null };
  const toggle = (s: AppState) => {
    const t = setToggleModel(s);
    return { show: t.show, sign: t.sign, move: t.move, pressed: t.pressed };
  };

  it("adds a deletable item outside the set; the toggle shows only where a delete may go", () => {
    const s = state({ deleteSet: view([]), selection: 3, selectionInfo: node() });
    expect(toggle(s)).toEqual({ show: true, sign: "none", move: "add", pressed: false });
    expect(setToggleModel(s).title).toBe("Not marked to delete. Mark x to delete (M)");
    expect(toggle({ ...s, selectionInfo: node({ deletable: false }) }).show).toBe(false);
    expect(toggle({ ...s, status: status({ deleteEnabled: false }) }).show).toBe(false);
  });

  it("removes a member, keeps inside a set folder, stops keeping a kept item, and changes nothing under one", () => {
    const set = view([member({ id: 1, kept: [keptX] })]);
    const place = state({ deleteSet: set, selection: 1, selectionInfo: node({ id: 1, path: "/r/a", ancestors: [{ id: 0, name: "/r" }] }) });
    expect(toggle(place)).toEqual({ show: true, sign: "in", move: "remove", pressed: true });
    const kept = state({ deleteSet: set, selection: 3, selectionInfo: node() });
    expect(toggle(kept)).toEqual({ show: true, sign: "kept", move: "unkeep", pressed: false });
    const inside = state({ deleteSet: set, selection: 4, selectionInfo: node({ id: 4, path: "/r/a/y" }) });
    expect(toggle(inside)).toEqual({ show: true, sign: "through", move: "keep", pressed: true });
    const below = node({ id: 9, path: "/r/a/x/f", ancestors: [{ id: 0, name: "/r" }, { id: 1, name: "a" }, { id: 3, name: "x" }] });
    const under = state({ deleteSet: set, selection: 9, selectionInfo: below });
    expect(toggle(under)).toEqual({ show: true, sign: "kept", move: "under-kept", pressed: false });
    expect(setToggleModel(under)).toMatchObject({ label: "Folder excluded", title: "Show which folder is excluded (M)" });
  });

  it("stays a toggle while a delete runs: the action then says why it waits", () => {
    const set = view([member({ id: 1 })]);
    const running: SetDeletion = { phase: "removing", progress: null, message: null };
    const s = state({ deleteSet: set, setDeletion: running, selection: 4, selectionInfo: node({ id: 4, path: "/r/a/y" }) });
    expect(toggle(s)).toEqual({ show: true, sign: "through", move: "keep", pressed: true });
    // Shown, but off, and its title says why.
    expect(setToggleModel(s).off).toBe(true);
    expect(setToggleModel(s).title).toMatch(new RegExp(`${WAIT_TEXT.replace(/\./g, "\\.")}$`));
    expect(setToggleModel(state({ deleteSet: set, selection: 4, selectionInfo: node({ id: 4, path: "/r/a/y" }) })).off).toBe(false);
    const single: Deletion = { phase: "confirming", name: "x", path: "/r/x", progress: null, message: null };
    const review = setListModel(state({ deleteSet: set, deletion: single }), "place");
    expect(review.canEdit).toBe(false);
    expect(review.canDelete).toBe(false);
  });

});

describe("set rows of the menus", () => {
  const set = view([member({ id: 1, kept: [{ entry: 2, path: "/r/a/x", id: 3, allocated: 10, files: 1, changed: null, unsure: null }] })]);
  const row = (name: string, patch: Partial<ChainRow> = {}): ChainRow => ({
    id: 5,
    name,
    isDir: true,
    slot: 1,
    size: 1,
    current: false,
    item: false,
    entity: null,
    deletable: true,
    ...patch,
  });
  const acts = (s: AppState, r: ChainRow, path: string | null) => {
    const a = chainRowActions(s, r, path);
    return { set: a.set?.label ?? null, hint: a.set?.hint ?? null, remove: a.remove !== null };
  };

  it("gives each row its mark toggle and Delete now as signs: short words, a hint with the key, never the name", () => {
    expect(chainRowActions(state({ deleteSet: set }), row("q", { isDir: false }), "/r/q", true)).toEqual({
      set: { label: "Mark to delete", hint: "Mark to delete · M", keys: "M", move: "add" },
      remove: { label: "Delete now…", hint: "Delete now… · ⌘⌫", keys: "Meta+Backspace" },
      lock: null,
    });
    // An item the server may never delete: neither action, a lock with the reason of the server.
    expect(chainRowActions(state({ deleteSet: set }), row("System", { deletable: false, protected: "a top-level folder of the disk" }), "/r/System", true)).toEqual({
      set: null,
      remove: null,
      lock: { label: "Cannot be deleted: a top-level folder of the disk", hint: "Cannot be deleted: a top-level folder of the disk", keys: "", notice: "Cannot mark /r/System · Top-level folder of the disk" },
    });
    expect(chainRowActions(state({ deleteSet: set }), row("q"), "/r/q", false).remove?.hint).toBe("Delete now… · Ctrl+Backspace");
    expect(acts(state({ deleteSet: set }), row("a"), "/r/a")).toEqual({ set: "Unmark", hint: "Marked to delete. Unmark · M", remove: true });
    expect(acts(state({ deleteSet: set }), row("x"), "/r/a/x").set).toBe("Mark to delete");
    expect(acts(state({ deleteSet: set }), row("y"), "/r/a/y").set).toBe("Exclude");
    // Under an excluded item a click changes nothing and says why, as M does; Delete stays.
    expect(acts(state({ deleteSet: set }), row("f", { isDir: false }), "/r/a/x/f")).toEqual({ set: "Excluded with its folder", hint: "Excluded with its folder · M", remove: true });
    for (const [name, path] of [["a", "/r/a"], ["x", "/r/a/x"], ["y", "/r/a/y"], ["q", "/r/q"]] as const) {
      const a = chainRowActions(state({ deleteSet: set }), row(name), path, true);
      for (const text of [a.set?.label, a.set?.hint, a.remove?.label, a.remove?.hint]) expect(text ?? "").not.toContain(`${name}/`);
    }
  });

  it("has no actions when delete is off, none that the server would refuse, and none while a delete runs", () => {
    expect(acts(state({ deleteSet: set, status: status({ deleteEnabled: false }) }), row("q"), "/r/q")).toEqual({ set: null, hint: null, remove: false });
    // The details of the folder are not here yet: no Delete and no Add until they are.
    expect(acts(state({ deleteSet: set }), row("q", { deletable: null }), "/r/q")).toEqual({ set: null, hint: null, remove: false });
    // The scan root: the server may not delete it; its sign in the set still has its toggle.
    expect(acts(state({ deleteSet: set }), row("r", { deletable: false, current: true }), "/r").remove).toBe(false);
    expect(acts(state({ deleteSet: set }), row("a", { deletable: false }), "/r/a").set).toBe("Unmark");
    const running = { phase: "confirming" as const, name: "a", path: "/r/a", progress: null, message: null };
    // A delete that runs: the mark and Delete now stay, off, and their hints say why.
    const busy = chainRowActions(state({ deleteSet: set, deletion: running }), row("q"), "/r/q");
    expect([busy.set?.off, busy.set?.hint, busy.remove?.off, busy.remove?.hint]).toEqual([true, WAIT_TEXT, true, "Wait for the delete to finish."]);
    const setRunning = { phase: "removing" as const, progress: null, message: null };
    const marked = chainRowActions(state({ deleteSet: set, setDeletion: setRunning }), row("a", { deletable: false }), "/r/a");
    expect([marked.set?.off, marked.remove]).toEqual([true, null]);
  });

  it("gives each chain row its path from the shown folder down", () => {
    const rows = [
      { id: 0, name: "/r", isDir: true, slot: 0, size: 1, current: true, item: false, entity: null, deletable: false },
      { id: 1, name: "a", isDir: true, slot: 1, size: 1, current: false, item: false, entity: null, deletable: true },
      { id: 3, name: "x", isDir: false, slot: 2, size: 1, current: false, item: true, entity: null, deletable: true },
    ];
    expect(chainRowPaths(node({ id: 0, path: "/r", ancestors: [] }), rows)).toEqual(["/r", "/r/a", "/r/a/x"]);
    expect(chainRowPaths(null, rows)).toEqual([null, null, null]);
  });

  it("lists the set commands for the selection, the set and the sheets", () => {
    const ids = (s: AppState) => commandList(s, {} as never, () => undefined, createStore(s)).map((c) => `${c.id}: ${c.label}`);
    const outside = node({ id: 7, name: "cache", path: "/r/cache", ancestors: [{ id: 0, name: "/r" }] });
    const base = { phase: "ready" as const, deleteSet: set, current: node({ id: 0, path: "/r", ancestors: [] }) };
    expect(ids(state({ ...base, selection: 7, selectionInfo: outside }))).toEqual(
      expect.arrayContaining([
        "set: Mark cache to delete",
        "undo: Undo the last change of the marks",
        "sheet2: Show the To delete list",
        "clear-set: Unmark all",
        "delete-set: Review marked items before deleting…",
      ]),
    );
    expect(ids(state({ ...base, sheet: "set" }))).toContain("delete-set: Delete the marked items…");
    expect(ids(state({ ...base, selection: 4, selectionInfo: node({ id: 4, name: "y", path: "/r/a/y" }) }))).toContain("set: Exclude y");
    expect(ids(state({ ...base, selection: 3, selectionInfo: node() }))).toContain("set: Mark x to delete");
    expect(ids(state({ ...base, selection: 1, selectionInfo: node({ id: 1, name: "a", path: "/r/a", ancestors: [{ id: 0, name: "/r" }] }) }))).toContain("set: Unmark a");
    const off = ids(state({ ...base, status: status({ deleteEnabled: false }), selection: 7, selectionInfo: outside }));
    expect(off.filter((c) => /^(set|undo|keep|clear-set|delete-set):/.test(c))).toEqual([]);
    // With delete off sheet II still opens: it says how to turn delete on.
    expect(off).toContain("sheet2: Show the To delete list");
    const empty = ids(state({ ...base, deleteSet: { ...set, places: 0, present: 0, members: [] } }));
    expect(empty.filter((c) => /^(clear-set|delete-set):/.test(c))).toEqual([]);
  });
});

describe("the set controls of the shown folder", () => {
  const folder = (partial: Partial<NodeInfo> = {}) =>
    node({ id: 5, name: "cache", kind: Kind.Dir, path: "/r/cache", ancestors: [{ id: 0, name: "/r" }], ...partial });

  it("acts on the shown folder when nothing is selected", () => {
    expect(setToggleModel(state({ deleteSet: view([]), current: folder() })).move).toBe("add");
    expect(setToggleModel(state({ deleteSet: view([member({ id: 5, path: "/r/cache" })]), current: folder() })).move).toBe("remove");
    const under = state({ deleteSet: view([member({ id: 1 })]), current: folder({ path: "/r/a/cache", ancestors: [{ id: 0, name: "/r" }, { id: 1, name: "a" }] }) });
    expect(setToggleModel(under).move).toBe("keep");
  });

  it("offers no toggle for the scan root, a protected place or with delete off", () => {
    expect(setToggleModel(state({ deleteSet: view([]), current: folder({ id: 0, path: "/r", ancestors: [], deletable: false }) })).show).toBe(false);
    expect(setToggleModel(state({ deleteSet: view([]), current: folder({ deletable: false, protected: "system" }) })).show).toBe(false);
    expect(setToggleModel(state({ deleteSet: view([]), status: status({ deleteEnabled: false }), current: folder() })).show).toBe(false);
  });

  it("a selection still decides", () => {
    const sel = node({ id: 7, path: "/r/q", ancestors: [{ id: 0, name: "/r" }] });
    const s = state({ deleteSet: view([member({ id: 5, path: "/r/cache" })]), current: folder(), selection: 7, selectionInfo: sel });
    expect(setToggleModel(s).move).toBe("add");
    expect(setTarget(s)).toBe(7);
    expect(setTarget({ ...s, selection: null })).toBe(5);
    expect(setTarget(state())).toBeNull();
  });

  it("the M key acts on the shown folder, Mod+Z undoes", () => {
    const calls: string[] = [];
    const controller = {
      set: { toggle: async (id: number | null) => void calls.push(`toggle ${id}`), undo: async () => void calls.push("undo") },
    } as never;
    const store = createStore(state({ deleteSet: view([]), current: folder() }));
    runAction("set", store, controller, () => undefined);
    runAction("undo", store, controller, () => undefined);
    store.update({ selection: 7 });
    runAction("set", store, controller, () => undefined);
    expect(calls).toEqual(["toggle 5", "undo", "toggle 7"]);
  });

  it("names the shown folder in the commands", () => {
    const ids = (s: AppState) => commandList(s, {} as never, () => undefined, createStore(s)).map((c) => `${c.id}: ${c.label}`);
    const s = state({ phase: "ready", deleteSet: view([]), current: folder() });
    expect(ids(s)).toContain("set: Mark cache to delete");
    const inSet = state({ phase: "ready", deleteSet: view([member({ id: 5, path: "/r/cache" })]), current: folder() });
    expect(ids(inSet)).toContain("set: Unmark cache");
  });
});

describe("the disk with the set", () => {
  const volume = { total: 1000, free: 100 };

  it("counts marks as a subset of used space", () => {
    expect(diskSplit(volume, 200, 300)).toEqual({ place: 0.2, other: 0.7, set: 0.3, free: 0.1 });
    expect(diskSplit(volume, 900, 300)).toEqual({ place: 0.9, other: 0, set: 0.3, free: 0.1 });
    expect(diskSplit(volume, 0, 5000)).toEqual({ place: 0, other: 0.9, set: 0.9, free: 0.1 });
    const d = diskModel(status({ volume: { total: 1e12, free: 1e11 } }), 2e11, 3e11)!;
    expect(d.title).toContain("marked to delete 300 GB");
    expect(d.setText).toBe("300 GB");
  });
});

describe("the review", () => {
  it("lists places, kept items and warnings", () => {
    const set = view([
      member({ id: 1, path: "/r/big", allocated: 60e9, files: 200_000, kept: [{ entry: 3, path: "/r/big/keep", id: 7, allocated: 5, files: 1, changed: null, unsure: null }] }),
      member({ entry: 2, id: 2, path: "/r/a.txt", isDir: false, changed: "a.txt changed since the scan; rescan first" }),
      member({ entry: 4, id: null, path: "/r/gone" }),
    ]);
    const model = setListModel(state({ deleteSet: set }), "size");
    const { rows, size } = model.groups[0]!;
    expect(rows.map((r) => [r.folder, r.name, r.gone])).toEqual([
      ["", "big/", false],
      ["", "a.txt", false],
      ["", "gone/", true],
    ]);
    expect(rows[0]!.warnings).toEqual(["Over 10 GB.", "Over 100,000 files: 200,000."]);
    expect(rows[0]!.kept).toEqual([{ entry: 3, id: 7, path: "/r/big/keep", folder: "", name: "keep", size: "5 B", gone: false, warning: null }]);
    expect(rows[1]!.warnings).toEqual(["a.txt changed since the scan; rescan first."]);
    expect(rows[2]).toMatchObject({ size: "gone", bytes: 0 });
    expect(size).toBe("60.0 GB");
    expect(model.deleteText).toBe("Delete 2 items · 60.0 GB…");
    expect(model.canDelete).toBe(true);
  });

  it("warns on the place and the kept row when a kept item changed on disk or left the tree", () => {
    const renamed = member({
      id: 1,
      path: "/r/a",
      changed: "the excluded item b/k is gone or renamed",
      kept: [
        { entry: 3, path: "/r/a/b/k", id: 7, allocated: 5, files: 1, changed: "the excluded item b/k is gone or renamed", unsure: null },
        { entry: 4, path: "/r/a/ok", id: 8, allocated: 5, files: 1, changed: null, unsure: null },
      ],
    });
    const left = member({ entry: 2, id: 2, path: "/r/c", kept: [{ entry: 5, path: "/r/c/k", id: null, allocated: 0, files: 0, changed: null, unsure: null }] });
    const { rows } = setListModel(state({ deleteSet: view([renamed, left]) }), "size").groups[0]!;
    expect(rows[0]!.warnings).toEqual(["An excluded item changed on disk, so this folder is skipped."]);
    expect(rows[0]!.kept.map((k) => k.warning)).toEqual(["the excluded item b/k is gone or renamed.", null]);
    expect(rows[0]!.kept[0]).toMatchObject({ folder: "b/", name: "k" });
    expect(rows[1]!.warnings).toEqual(["An excluded item is not in the last scan: all the rest of this folder will be deleted."]);
    expect(rows[1]!.kept[0]).toMatchObject({ gone: true, size: "gone" });
    expect(rows.flatMap((r) => r.kept).filter((k) => !k.gone)).toHaveLength(2);
  });

  it("warns on the place and the kept row when the delete cannot hold a kept item by its path", () => {
    const unsure = "The excluded item has another path in the tree.";
    const odd = member({
      id: 1,
      path: "/r/a",
      changed: unsure,
      kept: [
        { entry: 3, path: "/r/a/b", id: 7, allocated: 5, files: 1, changed: null, unsure },
        { entry: 4, path: "/r/a/ok", id: 8, allocated: 5, files: 1, changed: null, unsure: null },
      ],
    });
    const row = setListModel(state({ deleteSet: view([odd]) }), "size").groups[0]!.rows[0]!;
    expect(row.warnings).toEqual(["An excluded item here cannot be checked safely, so this folder is skipped."]);
    expect(row.kept.map((k) => k.warning)).toEqual([unsure, null]);
  });

  it("passes on the places that the server left out of the saved set", () => {
    const left = "/r/a was not marked to delete: its excluded item /r/a//b is not a plain path";
    expect(setListModel(state({ deleteSet: { ...view([]), warnings: [left] } }), "place").warnings).toEqual([left]);
    expect(setListModel(state({ deleteSet: view([]) }), "place").warnings).toEqual([]);
  });

  it("cannot delete an empty set, a set of gone places, or during a scan", () => {
    expect(setListModel(state({ deleteSet: view([]) }), "place").canDelete).toBe(false);
    const gone = setListModel(state({ deleteSet: view([member({ id: null })]) }), "place");
    expect(gone.canDelete).toBe(false);
    expect(gone.groups[0]!.rows[0]!.gone).toBe(true);
    expect(setListModel(state({ deleteSet: view([member({ id: 1 })]), status: status({ state: "scanning" }) }), "place").canDelete).toBe(false);
  });

  const progress = (partial: Partial<SetDeleteProgress>): SetDeleteProgress => ({
    state: "removing",
    scanId: 1,
    total: { places: 2, files: 20, bytes: 2000 },
    removed: { files: 5, bytes: 500 },
    current: 0,
    members: [
      { path: "/r/a", state: "removing", reason: null, estimate: { files: 10, bytes: 1000 }, removed: { files: 5, bytes: 500 }, errors: 0, messages: [] },
      { path: "/r/b", state: "waiting", reason: null, estimate: { files: 10, bytes: 1000 }, removed: { files: 0, bytes: 0 }, errors: 0, messages: [] },
    ],
    errors: 0,
    problem: null,
    result: null,
    rescan: false,
    elapsedMs: 10,
    ...partial,
  });

  it("does not dismiss a new attempt with the same duration, count and scan", () => {
    const failed = progress({ state: "failed" });
    expect(outcomeKey({ ...failed, attempt: 9 })).not.toBe(outcomeKey({ ...failed, attempt: 10 }));
    expect(outcomeKey(failed)).toBe("1/10/20/5");
  });

  it("names the dialog, the progress and the result", () => {
    expect(reviewPhase({ phase: "confirming", progress: null, message: null }).text).toBe("Confirm in the system dialog.");
    expect(reviewPhase({ phase: "removing", progress: progress({}), message: null }).text).toBe(
      `Deleting item 1 of 2: 5 of 20 files, ${formatFigure(500)} of ${formatFigure(2000)} · now /r/a`,
    );
    const done = progress({
      state: "done",
      current: null,
      removed: { files: 10, bytes: 1100 },
      members: [
        { path: "/r/a", state: "removed", reason: null, estimate: { files: 10, bytes: 1000 }, removed: { files: 10, bytes: 1100 }, errors: 0, messages: [] },
        { path: "/r/b", state: "skipped", reason: "b changed since the scan; rescan first", estimate: { files: 10, bytes: 1000 }, removed: { files: 0, bytes: 0 }, errors: 0, messages: [] },
      ],
    });
    const result = reviewPhase({ phase: "done", progress: done, message: null }, "/r");
    expect(result.text).toBe(
      `Deleted 1 item, ${formatFigure(1100)}. 1 item was skipped: b changed since the scan; rescan first.`,
    );
    expect(result.tone).toBe("error");
    expect(reviewPhase({ phase: "removing", progress: progress({}), message: null }, "/r").text).toMatch(/ · now a$/);
    const stopped = progress({ ...done, state: "failed", problem: "the server failed after the removal started: no memory", rescan: true });
    expect(reviewPhase({ phase: "failed", progress: stopped, message: null }, "/r").text).toMatch(
      / Deleting stopped: the server failed after the removal started: no memory\.$/,
    );
    expect(reviewPhase({ phase: "cancelled", progress: null, message: null }).text).toBe("Cancelled. Nothing was deleted.");
    expect(reviewPhase({ phase: "refused", progress: null, message: "a scan runs" }).text).toBe("Not deleted: a scan runs");
  });
});

describe("causes of the errors of a delete", () => {
  it("groups the messages by cause in plain words, the most common first, with up to three examples below the root", () => {
    const causes = errorCauses(
      [
        "/r/a/x: locked; left as it is",
        "/r/a/y: Resource busy",
        "/r/a/z: locked; left as it is",
        "/r/a: b/w: permission denied: its folder belongs to another user; left as it is",
        "/r/a/v: locked; left as it is",
        "/r/a/t: its folder is locked; left as it is",
        "/r/a/s: Permission denied",
        "/r/a/r: permission denied, also with write permission on its folder; left as it is",
        "/r/a/u: Something odd: very odd",
        "/r/a/q: locked; left as it is",
      ],
      "/r",
    );
    expect(causes.map((c) => [c.words, c.system, c.count])).toEqual([
      ["locked files or folders", "locked", 4],
      ["files in use by a program", "Resource busy", 1],
      ["files in folders of another user", "permission denied: its folder belongs to another user", 1],
      ["files in locked folders", "its folder is locked", 1],
      ["files without permission to delete them", "Permission denied", 1],
      ["files that macOS protects", "permission denied, also with write permission on its folder", 1],
      ["very odd", "very odd", 1],
    ]);
    expect(causes[0]!.examples).toEqual(["a/x", "a/z", "a/v"]);
    // The path is cut at the first ": " that starts a known cause, even when the path holds one.
    expect(causes[2]!.examples).toEqual(["a: b/w"]);
    expect(causes[6]!.examples).toEqual(["a/u: Something odd"]);
  });

  it("says how many errors a cause covers: all, each of a sample, or a part of it", () => {
    const c = { words: "locked files or folders", system: "locked", count: 20, examples: [] };
    expect(causeLine(c, 20, 20, true)).toBe("Why: locked files or folders.");
    expect(causeLine(c, 20, 202_272, true)).toBe("Why: locked files or folders, in each of the first 20 errors.");
    expect(causeLine({ ...c, count: 15 }, 20, 202_272, false)).toBe("locked files or folders: 15 of the first 20 errors.");
    // The words of the system follow when the plain words do not hold them.
    const denied = { words: "files without permission to delete them", system: "Permission denied", count: 3, examples: [] };
    expect(causeLine(denied, 4, 4, false)).toBe("files without permission to delete them (“Permission denied”): 3.");
  });
});

describe("the causes of the errors from the server", () => {
  it("reads the counts per cause of the job and of each member; an older server gives none", async () => {
    const { toSetDeleteProgress } = await import("../src/api/set.ts");
    const member = { path: "/r/a", state: "failed" as const, reason: null, estimate: { files: 3, bytes: 3 }, removed: { files: 1, bytes: 1 }, errors: 2, messages: [] };
    const wire = { state: "failed" as const, scan_id: 1, total: { places: 1, files: 3, bytes: 3 }, removed: { files: 1, bytes: 1 }, current: null, errors: 2, result: null, rescan: true, elapsed_ms: 1 };
    const p = toSetDeleteProgress({ ...wire, causes: { permission_denied: 1, locked: 1, other: 0 }, members: [{ ...member, causes: { permission_denied: 1, locked: 1, other: 0 } }] });
    expect(p.causes).toEqual({ denied: 1, locked: 1, other: 0 });
    expect(p.members[0]!.causes).toEqual({ denied: 1, locked: 1, other: 0 });
    const old = toSetDeleteProgress({ ...wire, members: [member] });
    expect([old.causes, old.members[0]!.causes]).toEqual([null, null]);
  });
});
