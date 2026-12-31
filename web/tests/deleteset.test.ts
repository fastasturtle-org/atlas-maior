import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { MockNode } from "../mock/tree.ts";
import { Kind } from "../src/api/types.ts";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { canDeleteSet, initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { formatFigure } from "../src/format/format.ts";
import { keyAction } from "../src/views/keys.ts";
import { commandList } from "../src/views/commands.ts";
import { deleteOutcome, WAIT_TEXT } from "../src/views/setmodel.ts";
import { SEEN_RESULT_KEY } from "../src/app/deleteset.ts";
import { makeServer, ROOT, TOKEN } from "./helpers.ts";

const flush = () => new Promise<void>((resolve) => setImmediate(resolve));
const settle = async () => {
  for (let i = 0; i < 30; i++) await flush();
};
const confirm = { answer: "confirm", confirmMs: 1000, removeMs: 1000 } as const;

let controllers: Controller[] = [];

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
  controllers = [];
});

afterEach(() => {
  for (const c of controllers) c.stop();
  vi.useRealTimers();
});

async function ready(options: Parameters<typeof makeServer>[0] = { delete: confirm }) {
  const { server, api, clock } = makeServer(options);
  const store = createStore(initialState("light"));
  let hash = "";
  const history: HashHistory = { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
  const controller = new Controller(api, store, history, DEFAULT_TIMING);
  controllers.push(controller);
  controller.resize(800, 600, 1);
  await controller.start();
  server.finishScan();
  await controller.poll();
  await settle();
  const tree = () => server.currentTree!;
  const step = async (ms: number) => {
    clock.advance(ms);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.pollDeleteMs);
    await settle();
  };
  return { server, api, store, controller, tree, step };
}

function dirs(node: MockNode): MockNode[] {
  return node.children.filter((c) => c.kind === Kind.Dir && c.children.length > 1);
}

describe("the delete set in the page", () => {
  it.each([1000, 1001])("unmarks %i items together and restores the entire group and exclusions once", async (size) => {
    const t = await ready({ review: true });
    const set = t.server.set;
    set.batch(() => {
      set.add(ROOT + "/Archive");
      set.keep(ROOT + "/Archive/pin.txt");
      for (let i = 0; i < size; i++) set.add(ROOT + "/Photos/p" + i);
      set.keep(ROOT + "/Photos/p1/keep");
    });
    await t.controller.set.refresh();
    const before = structuredClone(set.members);
    const revision = set.revision;
    const ids = before.slice(1).reverse().map((m) => m.entry);
    await t.controller.set.removeEntries(ids, revision);
    expect(set.revision).toBe(revision + 1);
    expect(set.members).toEqual([before[0]]);
    await t.controller.set.undo();
    expect(set.revision).toBe(revision + 2);
    expect(set.members).toEqual(before);
  });

  it("checks the disk on review even when the previous unchecked list is still arriving", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    const original = t.store.get().deleteSet!;
    const checked = { ...original, members: [{ ...original.members[0]!, changed: "Replaced on disk." }] };
    let finishUnchecked!: () => void;
    let finishChecked!: () => void;
    const read = vi.spyOn(t.api, "deleteSet")
      .mockImplementationOnce(() => new Promise((resolve) => { finishUnchecked = () => resolve(original); }))
      .mockImplementationOnce(() => new Promise((resolve) => { finishChecked = () => resolve(checked); }));
    const disk = t.controller.set.refresh(false);
    t.controller.showSheet("set");
    const review = t.controller.set.refresh(true);
    expect(read.mock.calls).toEqual([[false], [true]]);
    expect(canDeleteSet(t.store.get())).toBe(false);
    finishChecked();
    await review;
    finishUnchecked();
    await disk;
    expect(t.store.get().deleteSet?.members[0]!.changed).toBe("Replaced on disk.");
    expect(t.store.get().marksRefreshing).toBe(false);
  });

  it("waits for both a late Unmark and the replacement list, including a failed first read", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await t.controller.set.toggle(b!.id);
    t.controller.showSheet("set");
    await settle();
    const entry = t.store.get().deleteSet!.members[0]!.entry;
    const submit = vi.spyOn(t.api, "deleteTheSet");
    const remove = t.api.removeFromSet.bind(t.api);
    let release!: () => void;
    vi.spyOn(t.api, "removeFromSet").mockImplementationOnce(async (...args) => {
      await new Promise<void>((done) => { release = done; });
      return remove(...args);
    });
    const editing = t.controller.set.removeEntry(entry);
    expect(t.store.get().pendingMarks).toBe(1);
    await t.controller.set.deleteAll();
    expect(submit).not.toHaveBeenCalled();
    vi.spyOn(t.api, "deleteSet").mockRejectedValueOnce(new TypeError("Failed to fetch"));
    release();
    await editing;
    expect(t.store.get().pendingMarks).toBe(0);
    expect(t.store.get().deleteSet!.places).toBe(2);
    expect(t.server.set.members).toHaveLength(1);
    expect(t.store.get().reviewError).toBeNull();
    expect(canDeleteSet(t.store.get())).toBe(false);
    await t.controller.set.deleteAll();
    await t.controller.poll();
    await settle();
    expect(t.store.get().deleteSet!.places).toBe(1);
    expect(canDeleteSet(t.store.get())).toBe(true);
    expect(submit).not.toHaveBeenCalled();
    await t.controller.set.deleteAll();
    expect(submit).toHaveBeenCalledExactlyOnceWith(1, t.server.set.revision, expect.any(Number));
  });

  it("reconciles an accepted exclusion whose reply was lost without repeating the edit", async () => {
    const t = await ready();
    const [folder] = dirs(t.tree().root);
    await t.controller.set.toggle(folder!.id);
    const keep = t.api.keepInSet.bind(t.api);
    const edit = vi.spyOn(t.api, "keepInSet").mockImplementationOnce(async (...args) => {
      await keep(...args);
      throw new TypeError("Failed to fetch");
    });
    const submit = vi.spyOn(t.api, "deleteTheSet");
    const saving = t.controller.set.toggle(folder!.children[0]!.id);
    await t.controller.set.deleteAll();
    await saving;
    expect(edit).toHaveBeenCalledOnce();
    expect(submit).not.toHaveBeenCalled();
    expect(t.store.get().deleteSet?.kept).toBe(1);
    expect(canDeleteSet(t.store.get())).toBe(true);
  });

  it("blocks a mixed list until the owner explicitly marks the replacement", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    const current = t.store.get().deleteSet!;
    const paused = { ...current.members[0]!, entry: 99, path: b!.path, id: null, pausedId: b!.id,
      allocated: 0, files: 0, changed: "A folder replaced the marked file." };
    t.store.update({ deleteSet: { ...current, places: 2, members: [...current.members, paused] } });
    expect(canDeleteSet(t.store.get())).toBe(false);
    const submit = vi.spyOn(t.api, "deleteTheSet");
    const mark = vi.spyOn(t.api, "addToSet");
    const commands = commandList(t.store.get(), t.controller, () => {}, t.store);
    expect(commands.some((c) => c.id === "delete-set")).toBe(false);
    await t.controller.set.deleteAll();
    expect(submit).not.toHaveBeenCalled();
    await t.controller.set.toggle(b!.id);
    expect(mark).toHaveBeenCalledExactlyOnceWith(b!.id, current.revision);
    expect(t.store.get().deleteSet?.present).toBe(2);
  });

  it("releases the controls after repeated idle checks when a delete never arrives", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await settle();
    const post = vi.spyOn(t.api, "deleteTheSet").mockRejectedValueOnce(new TypeError("Failed to fetch"));
    await t.controller.set.deleteAll();
    expect(t.store.get().setDeletion?.phase).toBe("checking");
    await t.controller.set.deleteAll();
    await vi.advanceTimersByTimeAsync(2 * DEFAULT_TIMING.retryMs);
    await settle();
    expect(t.store.get().setDeletion?.phase).toBe("unknown");
    expect(post).toHaveBeenCalledTimes(1);
    expect(t.store.get().deleteSet?.present).toBe(1);
    await t.controller.set.clear();
    expect(t.store.get().deleteSet?.present).toBe(0);
  });

  it("refreshes a stale delete for another review and never resubmits it", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    const shown = t.store.get().deleteSet!;
    t.server.set.add(b!.path);
    const submit = vi.spyOn(t.api, "deleteTheSet");
    const list = vi.spyOn(t.api, "deleteSet");
    await t.controller.set.deleteAll();
    await settle();
    expect(submit).toHaveBeenCalledExactlyOnceWith(shown.scanId, shown.revision, expect.any(Number));
    expect(submit.mock.calls[0]![2]).toBeGreaterThan(0);
    expect(list).toHaveBeenLastCalledWith(true);
    expect(t.store.get().sheet).toBe("set");
    expect(t.store.get().deleteSet?.places).toBe(2);
    expect(t.store.get().setDeletion).toMatchObject({ phase: "refused", message: "The marks changed. Review the list again." });
    expect((await t.api.setDeleteProgress()).state).toBe("idle");
    await t.controller.poll();
    await settle();
    expect(submit).toHaveBeenCalledTimes(1);
    const reviewed = t.store.get().deleteSet!;
    await t.controller.set.deleteAll();
    expect(submit).toHaveBeenLastCalledWith(reviewed.scanId, reviewed.revision, expect.any(Number));
    expect(submit.mock.calls[1]![2]).not.toBe(submit.mock.calls[0]![2]);
    expect(t.store.get().setDeletion?.phase).toBe("confirming");
  });

  it("cannot combine a new map scan with the previous review", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    const submit = vi.spyOn(t.api, "deleteTheSet");
    t.api.pinScan(999);
    await t.controller.set.deleteAll();
    expect(submit).not.toHaveBeenCalled();
    expect(t.store.get().setDeletion).toMatchObject({ phase: "refused", message: "The scan changed. Review the list again." });
    expect(t.server.set.members).toHaveLength(1);
  });

  it("shows an external proposal in a review-only session and undoes the batch without a delete", async () => {
    const t = await ready({ review: true });
    const [a, b] = dirs(t.tree().root);
    expect(t.store.get().status).toMatchObject({ reviewEnabled: true, deleteEnabled: false });
    const remove = vi.spyOn(t.api, "deleteTheSet");
    const progress = vi.spyOn(t.api, "setDeleteProgress");
    t.server.set.batch(() => {
      t.server.set.add(a!.path);
      t.server.set.add(b!.path);
    });
    await t.controller.poll();
    await settle();
    expect(t.store.get().deleteSet?.places).toBe(2);
    t.controller.showSheet("set");
    await settle();
    await t.controller.set.deleteAll();
    expect(remove).not.toHaveBeenCalled();
    expect(progress).not.toHaveBeenCalled();
    await t.controller.set.undo();
    expect(t.store.get().deleteSet?.places).toBe(0);
    await t.controller.set.toggle(a!.id);
    await t.controller.set.toggle(a!.children[0]!.id);
    expect(t.store.get().deleteSet?.kept).toBe(1);
    await expect(t.api.deleteTheSet(1, t.server.set.revision)).rejects.toMatchObject({ status: 403, code: "delete_off" });
    expect(t.server.set.members).toHaveLength(1);
  });

  it("has no set when delete is off, and says so once per page load", async () => {
    const t = await ready({});
    expect(t.store.get().status!.set).toBeNull();
    await t.controller.set.toggle(t.tree().root.children[0]!.id);
    expect(t.store.get().deleteSet).toBeNull();
    expect(t.server.set.members).toEqual([]);
    expect(t.store.get().notice).toBe("Delete is off. Start the server with --allow-delete to mark and delete.");
    t.controller.runNotice();
    await t.controller.set.toggle(t.tree().root.children[0]!.id);
    expect(t.store.get().notice).toBeNull();
    const layout = t.store.get().layout!;
    const slot = [...layout.slotOf.values()].find((s) => s > 0 && layout.id[s]! >= 0)!;
    t.controller.shiftClickSlot(slot);
    await settle();
    expect(t.store.get().selection).toBe(layout.id[slot]);
    expect(t.store.get().notice).toBeNull();
  });

  it("refreshes a stale Clear without erasing a second writer's marks", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    const revision = t.store.get().deleteSet!.revision;
    t.server.set.add(b!.path);
    const clear = vi.spyOn(t.api, "clearSet");
    await t.controller.set.clear();
    await settle();
    expect(clear).toHaveBeenCalledExactlyOnceWith(revision);
    expect(t.store.get().notice).toContain("The marks changed");
    expect(t.store.get().deleteSet!.places).toBe(2);
    expect(t.server.set.members.map((m) => m.path)).toEqual([a!.path, b!.path]);
  });

  it("adds and removes a place by toggle, and keeps the view in step", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await settle();
    expect(t.server.set.members.map((m) => m.path)).toEqual([a!.path]);
    const view = t.store.get().deleteSet!;
    expect(view.members.map((m) => m.id)).toEqual([a!.id]);
    expect(view.allocated).toBe(a!.allocated);
    expect(t.store.get().notice).toBe(`Marked ${a!.name} (${formatFigure(a!.allocated)}) to delete`);
    expect(t.store.get().noticeAction).toBe("Undo");
    await t.controller.set.toggle(a!.id);
    await settle();
    expect(t.server.set.members).toEqual([]);
    expect(t.store.get().deleteSet!.places).toBe(0);
  });

  it("keeps an item inside a set folder, and stops keeping it: the folder stays a member", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    const inner = a!.children[0]!;
    await t.controller.set.toggle(a!.id);
    await t.controller.set.toggle(inner.id);
    await settle();
    expect(t.store.get().notice).toBe(`Excluded ${inner.name} (${formatFigure(inner.allocated)})`);
    const member = t.store.get().deleteSet!.members[0]!;
    expect(member.id).toBe(a!.id);
    expect(member.kept.map((k) => k.id)).toEqual([inner.id]);
    expect(member.allocated).toBe(a!.allocated - inner.allocated);
    await t.controller.set.toggle(inner.id);
    await settle();
    expect(t.store.get().deleteSet!.members.map((m) => m.id)).toEqual([a!.id]);
    expect(t.store.get().deleteSet!.members[0]!.kept).toEqual([]);
    expect(t.store.get().notice).toMatch(/^\S+ \(.*\) is marked to delete again$/);
  });

  it("Shift-click marks the same target and then releases its selection", async () => {
    const t = await ready();
    const layout = t.store.get().layout!;
    const slot = [...layout.slotOf.values()].find((s) => s > 0 && layout.parent[s] === 0 && layout.id[s]! >= 0)!;
    const id = layout.id[slot]!;
    t.controller.shiftClickSlot(slot);
    expect(t.store.get().selection).toBe(id);
    await settle();
    expect(t.store.get().selection).toBeNull();
    expect(t.store.get().deleteSet!.members.map((m) => m.id)).toEqual([id]);
    t.controller.shiftClickSlot(0);
    await settle();
    expect(t.store.get().deleteSet!.members.map((m) => m.id)).toEqual([id]);
  });

  it("never clears a newer selection or releases an item when marking fails", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    t.controller.select(a!.id);
    await settle();
    const mark = t.controller.set.toggle(a!.id);
    t.controller.select(b!.id);
    await mark;
    expect(t.store.get().selection).toBe(b!.id);
    vi.spyOn(t.api, "addToSet").mockRejectedValueOnce(new Error("not available"));
    await t.controller.set.toggle(b!.id);
    expect(t.store.get().selection).toBe(b!.id);
  });

  it("Shift-click on the same block again removes it: no step up the chain of folders", async () => {
    const t = await ready();
    const layout = t.store.get().layout!;
    const slot = [...layout.slotOf.values()].find((s) => s > 0 && layout.parent[s]! > 0 && layout.id[s]! >= 0 && layout.kind[s] === Kind.File)!;
    const id = layout.id[slot]!;
    t.controller.shiftClickSlot(slot);
    await settle();
    expect(t.store.get().deleteSet!.members.map((m) => m.id)).toEqual([id]);
    t.controller.shiftClickSlot(slot);
    await settle();
    expect(t.store.get().selection).toBe(id);
    expect(t.store.get().deleteSet!.members).toEqual([]);
    expect(t.store.get().notice).toBe(`Unmarked ${t.tree().byId.get(id)!.name} (${formatFigure(t.tree().byId.get(id)!.allocated)})`);
    t.controller.shiftClickSlot(slot);
    await settle();
    expect(t.store.get().deleteSet!.members.map((m) => m.id)).toEqual([id]);
  });

  it("Shift-click on a block inside a folder of the set keeps that block; the folder stays", async () => {
    const t = await ready();
    const layout = t.store.get().layout!;
    const slot = [...layout.slotOf.values()].find((s) => s > 0 && layout.parent[s]! > 0 && layout.id[s]! >= 0 && layout.kind[s] === Kind.File)!;
    const folder = layout.id[layout.parent[slot]!]!;
    await t.controller.set.toggle(folder);
    await settle();
    t.controller.shiftClickSlot(slot);
    await settle();
    expect(t.store.get().selection).toBe(layout.id[slot]);
    expect(t.store.get().deleteSet!.members.map((m) => m.id)).toEqual([folder]);
    expect(t.store.get().deleteSet!.members[0]!.kept.map((k) => k.id)).toEqual([layout.id[slot]]);
  });

  it("fetches the set again when another page changed it", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    t.server.set.add(a!.path);
    await t.controller.poll();
    await settle();
    expect(t.store.get().deleteSet!.members.map((m) => m.path)).toEqual([a!.path]);
  });

  it("deletes the whole set after the dialog, shows the new tree, and keeps the kept item", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    const kept = a!.children[0]!;
    await t.controller.set.toggle(a!.id);
    await t.controller.set.toggle(b!.id);
    await t.controller.set.toggle(kept.id);
    await settle();
    t.controller.showSheet("set");
    await settle();
    const oldScan = t.api.scanId;
    await t.controller.set.deleteAll();
    expect(t.store.get().setDeletion!.phase).toBe("confirming");
    await t.step(1000);
    expect(t.store.get().setDeletion!.phase).toBe("removing");
    await t.step(1000);
    const state = t.store.get();
    expect(state.setDeletion!.phase).toBe("done");
    expect(state.sheet).toBe("disk");
    expect(state.notice).toMatch(/^Deleted 2 items, /);
    expect(t.api.scanId).not.toBe(oldScan);
    expect(state.layout!.scanId).toBe(t.api.scanId);
    expect(t.tree().byPath.has(b!.path)).toBe(false);
    expect(t.tree().byPath.has(kept.path)).toBe(true);
    expect(t.tree().byPath.has(a!.path)).toBe(true);
    expect(state.deleteSet!.places).toBe(0);
    expect(state.current!.path).toBe(ROOT);
    // The result stays across sheets, until the marks change.
    t.controller.showSheet("disk");
    expect(t.store.get().setDeletion!.phase).toBe("done");
    const [c] = dirs(t.tree().root);
    await t.controller.set.toggle(c!.id);
    await settle();
    expect(t.store.get().setDeletion).toBeNull();
  });

  it("returns to the previous folder on Disk before loading the new tree", async () => {
    const t = await ready();
    const [folder, other] = dirs(t.tree().root);
    await t.controller.navigateTo(folder!.id);
    await t.controller.set.toggle(other!.id);
    t.controller.showSheet("set");
    await settle();
    await t.controller.set.deleteAll();
    const order: string[] = [];
    const old = t.api.scanId;
    t.store.subscribe((s) => {
      if (s.setDeletion?.progress?.state === "done" && s.sheet === "disk" && order.length === 0)
        order.push(t.api.scanId === old ? "before" : "after");
    });
    await t.step(1000);
    await t.step(1000);
    expect(order).toEqual(["before"]);
    expect(t.store.get().sheet).toBe("disk");
    expect(t.store.get().current!.path).toBe(folder!.path);
  });

  it("shows sheet II for the delete, keeps a running delete across sheets, and gives a clean result in the status line", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await t.controller.set.toggle(b!.id);
    await settle();
    await t.controller.set.deleteAll();
    expect(t.store.get().sheet).toBe("set");
    await t.step(1000);
    expect(t.store.get().setDeletion!.phase).toBe("removing");
    expect(t.store.get().sheet).toBe("set");
    // The owner goes to sheet I and back: the delete goes on.
    t.controller.showSheet("disk");
    t.controller.showSheet("set");
    expect(t.store.get().setDeletion!.phase).toBe("removing");
    t.controller.showSheet("disk");
    await t.step(1000);
    expect(t.store.get().setDeletion!.phase).toBe("done");
    expect(t.store.get().sheet).toBe("disk");
    expect(t.store.get().notice).toMatch(/^Deleted 2 items, /);
  });

  it("opens sheet II at the end when a place was skipped", async () => {
    let skip = "";
    const t = await ready({ delete: { ...confirm, skip: (path) => path === skip } });
    const [a, b] = dirs(t.tree().root);
    skip = b!.path;
    await t.controller.set.toggle(a!.id);
    await t.controller.set.toggle(b!.id);
    await settle();
    await t.controller.set.deleteAll();
    t.controller.showSheet("disk");
    await t.step(1000);
    expect(t.store.get().sheet).toBe("disk");
    await t.step(1000);
    expect(t.store.get().setDeletion!.phase).toBe("done");
    expect(t.store.get().sheet).toBe("set");
  });

  it("reports a skipped place, which stays in the set", async () => {
    let skip = "";
    const t = await ready({ delete: { ...confirm, skip: (path) => path === skip } });
    const [a, b] = dirs(t.tree().root);
    skip = b!.path;
    t.server.set.add(a!.path);
    t.server.set.add(b!.path);
    await t.controller.poll();
    await settle();
    await t.controller.set.deleteAll();
    await t.step(1000);
    await t.step(1000);
    const p = t.store.get().setDeletion!.progress!;
    expect(p.members.find((m) => m.path === b!.path)!.state).toBe("skipped");
    expect(p.members.find((m) => m.path === a!.path)!.state).toBe("removed");
    expect(t.store.get().deleteSet!.members.map((m) => m.path)).toEqual([b!.path]);
  });

  it("cancel leaves the set and the tree", async () => {
    const t = await ready({ delete: { ...confirm, answer: "cancel" } });
    const [a] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await settle();
    const scan = t.api.scanId;
    await t.controller.set.deleteAll();
    await t.controller.poll();
    expect(t.store.get().status?.setDeleteState).toBe("confirming");
    await t.step(1000);
    expect(t.store.get().setDeletion!.phase).toBe("cancelled");
    expect(canDeleteSet(t.store.get())).toBe(true);
    expect(t.api.scanId).toBe(scan);
    expect(t.server.set.members).toHaveLength(1);
  });

  it("refuses set edits and the single delete while the set delete runs", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await settle();
    await t.controller.set.deleteAll();
    expect(t.store.get().setDeletion!.phase).toBe("confirming");
    await t.controller.set.toggle(b!.id);
    await t.controller.set.clear();
    t.controller.select(b!.id);
    await settle();
    await t.controller.itemDelete.start();
    expect(t.store.get().deletion).toBeNull();
    expect(t.server.set.members.map((m) => m.path)).toEqual([a!.path]);
  });

  it("drops the Undo of the last set change when the delete of the set starts: Undo never touches a delete", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await settle();
    expect(t.store.get().noticeAction).not.toBeNull();
    await t.controller.set.deleteAll();
    expect(t.store.get().setDeletion!.phase).toBe("confirming");
    expect([t.store.get().notice, t.store.get().noticeAction]).toEqual([null, null]);
  });

  it("sends no set edit while a single delete runs", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    t.controller.select(a!.id);
    await settle();
    await t.controller.itemDelete.start();
    expect(t.store.get().deletion!.phase).toBe("confirming");
    const add = vi.spyOn(t.api, "addToSet");
    const remove = vi.spyOn(t.api, "removeFromSet");
    const clear = vi.spyOn(t.api, "clearSet");
    await t.controller.set.toggle(b!.id);
    await t.controller.set.toggle(a!.id);
    await t.controller.set.clear();
    expect(add).not.toHaveBeenCalled();
    expect(remove).not.toHaveBeenCalled();
    expect(clear).not.toHaveBeenCalled();
  });

  it("removes the set entries of a single delete", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    t.controller.select(a!.id);
    await settle();
    await t.controller.itemDelete.start();
    await t.step(1000);
    await t.step(1000);
    expect(t.store.get().deletion!.phase).toBe("done");
    await t.controller.poll();
    await settle();
    expect(t.store.get().deleteSet!.places).toBe(0);
  });
});

describe("marks while a delete runs", () => {
  it("refuses every way to change the marks with one calm notice, and sends nothing", async () => {
    const t = await ready();
    const [a, b] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await t.controller.set.toggle(a!.children[0]!.id);
    await settle();
    await t.controller.set.deleteAll();
    await t.step(1000);
    expect(t.store.get().setDeletion!.phase).toBe("removing");
    const calls = (["addToSet", "removeFromSet", "keepInSet", "unkeepInSet", "clearSet", "undoSet"] as const).map((name) => vi.spyOn(t.api, name));
    const tries: [string, () => Promise<void> | void][] = [
      ["M / the mark control", () => t.controller.set.toggle(b!.id)],
      ["Unmark of a row", () => t.controller.set.removeEntry(t.store.get().deleteSet!.members[0]!.entry)],
      ["Unmark of a group", () => t.controller.set.removeEntries([t.store.get().deleteSet!.members[0]!.entry])],
      ["Mark to delete of an excluded item", () => t.controller.set.unkeepEntry(t.store.get().deleteSet!.members[0]!.kept[0]!.entry)],
      ["Unmark all", () => t.controller.set.clear()],
      ["Undo", () => t.controller.set.undo()],

    ];
    for (const [what, run] of tries) {
      t.controller.runNotice();
      await run();
      await settle();
      expect([what, t.store.get().notice]).toEqual([what, WAIT_TEXT]);
    }
    const layout = t.store.get().layout!;
    const slot = [...layout.slotOf.values()].find((s) => s > 0 && layout.id[s]! >= 0 && layout.id[s] !== a!.id)!;
    t.controller.shiftClickSlot(slot);
    await settle();
    expect(t.store.get().notice).toBe(WAIT_TEXT);
    for (const call of calls) expect(call).not.toHaveBeenCalled();
    expect(t.server.set.members.map((m) => m.path)).toEqual([a!.path]);
    // A delete of one item (a key, a menu, a sign) waits too, with its own notice.
    const one = vi.spyOn(t.api, "deleteItem");
    t.controller.runNotice();
    await t.controller.itemDelete.start(b!.id);
    expect(t.store.get().notice).toBe("Wait for the delete to finish.");
    expect(one).not.toHaveBeenCalled();
  });
});

describe("the result of a delete in the list", () => {
  const part = { files: 1_996_895, removed: 1_794_633, errors: 202_272, causes: { denied: 12, locked: 202_260 }, why: ["locked; left as it is", "permission denied: its folder belongs to another user; left as it is"] };
  let stored: Map<string, string>;
  beforeEach(() => {
    stored = new Map();
    vi.stubGlobal("localStorage", { getItem: (k: string) => stored.get(k) ?? null, setItem: (k: string, v: string) => stored.set(k, v) });
  });
  afterEach(() => vi.unstubAllGlobals());

  async function partDelete() {
    const t = await ready({ delete: { ...confirm, part } });
    const [a, b, c] = dirs(t.tree().root);
    for (const d of [a, b, c]) await t.controller.set.toggle(d!.id);
    await settle();
    await t.controller.set.deleteAll();
    await t.step(1000);
    await t.step(1000);
    return { t, kept: [a, b, c].sort((x, y) => y!.allocated - x!.allocated)[0]! };
  }

  it("says what was deleted, what is left and why; the item left stays marked with its tag", async () => {
    const { t, kept } = await partDelete();
    const d = t.store.get().setDeletion!;
    expect(d.phase).toBe("failed");
    expect(t.store.get().sheet).toBe("set");
    expect(t.store.get().deleteSet!.members.map((m) => m.path)).toEqual([kept.path]);
    const o = deleteOutcome(d, ROOT)!;
    expect(o.head).toMatch(/^Deleted 2 items, .+\.$/);
    // The counts of the server, in plain words; the denied ones get the detail of their messages.
    expect(o.part).toBe("1 item was deleted in part. 202,272 files or folders are left:");
    expect(o.counts).toEqual(["202,260 locked", "12 without permission (folders of another user)"]);
    expect(o.todo).toBe("Delete tries again. Locked files: unlock them first (Finder, Get Info, Locked).");
    expect(o.causes).toEqual([]);
    expect(o.examples).toHaveLength(3);
    expect(o.examples[0]).toMatch(/ · locked files or folders$/);
    expect(o.examples[1]).toMatch(/ · files in folders of another user$/);
    expect(o.left.get(kept.path)).toMatch(/^left from the last delete · \d/);
    expect(o.sum).toBe("1 left");
  });

  it("stays across sheets and a new scan, and goes at the next change of the marks", async () => {
    const { t } = await partDelete();
    t.controller.showSheet("disk");
    t.controller.showSheet("set");
    t.server.finishScan();
    await t.controller.poll();
    await settle();
    expect(t.store.get().setDeletion!.phase).toBe("failed");
    const [other] = dirs(t.tree().root).filter((n) => !t.server.set.members.some((m) => m.path === n.path));
    await t.controller.set.toggle(other!.id);
    await settle();
    expect(t.store.get().setDeletion).toBeNull();
    expect(stored.get(SEEN_RESULT_KEY)).toBeTruthy();
  });

  it("comes back after a reload while the server has it, but not after it was put away", async () => {
    const { t } = await partDelete();
    const reload = async () => {
      const store = createStore(initialState("light"));
      const c = new Controller(t.api, store, { hash: () => "", push: () => undefined, replace: () => undefined }, DEFAULT_TIMING);
      controllers.push(c);
      c.resize(800, 600, 1);
      await c.start();
      await c.poll();
      await settle();
      return { c, store };
    };
    const first = await reload();
    expect(first.store.get().setDeletion!.phase).toBe("failed");
    expect(deleteOutcome(first.store.get().setDeletion, ROOT)!.sum).toBe("1 left");
    await first.c.set.clear();
    await settle();
    expect(first.store.get().setDeletion).toBeNull();
    const second = await reload();
    expect(second.store.get().setDeletion).toBeNull();
  });

  it("follows again after a reload a delete that runs", async () => {
    const t = await ready();
    const [a] = dirs(t.tree().root);
    await t.controller.set.toggle(a!.id);
    await settle();
    await t.controller.set.deleteAll();
    const store = createStore(initialState("light"));
    const c = new Controller(t.api, store, { hash: () => "", push: () => undefined, replace: () => undefined }, DEFAULT_TIMING);
    controllers.push(c);
    c.resize(800, 600, 1);
    await c.start();
    await c.poll();
    await settle();
    expect(store.get().setDeletion!.phase).toBe("confirming");
    await t.step(1000);
    await t.step(1000);
    expect(store.get().setDeletion!.phase).toBe("done");
  });
});

describe("set routes of the mock", () => {
  it("answers 403 delete_off for a set route and 404 for an unknown set path, as the server does", () => {
    const ask = (method: string, url: string, on: boolean) => {
      const { server } = makeServer(on ? { delete: confirm } : {});
      server.finishScan();
      return server.handle({ method, url, headers: { "x-maior-token": TOKEN } });
    };
    expect(ask("GET", "/api/v1/set", false)).toMatchObject({ status: 403, body: { error: "delete_off" } });
    expect(ask("POST", "/api/v1/set/clear", false)).toMatchObject({ status: 403, body: { error: "delete_off" } });
    expect(ask("GET", "/api/v1/set/nope", false)).toMatchObject({ status: 404 });
    expect(ask("GET", "/api/v1/set/nope", true)).toMatchObject({ status: 404 });
    expect(ask("GET", "/api/v1/set", true).status).toBe(200);
  });
});

describe("keys of the set", () => {
  it("M marks, Mod+Z undoes; S and K have no action; with a modifier M is not a mark key", () => {
    const key = (k: string, extra: Partial<KeyboardEvent> = {}) =>
      keyAction({ key: k, code: "", altKey: false, metaKey: false, ctrlKey: false, shiftKey: false, ...extra }, true);
    expect(key("m")).toBe("set");
    expect(key("s")).toBeNull();
    expect(key("k")).toBeNull();
    expect(key("z", { metaKey: true })).toBe("undo");
    expect(key("z")).toBeNull();
    expect(key("m", { metaKey: true })).toBeNull();
    expect(key("M", { shiftKey: true })).toBeNull();
  });
});
