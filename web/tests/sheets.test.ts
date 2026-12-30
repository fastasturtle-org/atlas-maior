import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { MockNode } from "../mock/tree.ts";
import type { SetView } from "../src/api/set.ts";
import { Kind, type ScanStatus } from "../src/api/types.ts";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { hashFor, hashForPath, pathFromHash, sheetFromHash, withSheet } from "../src/state/location.ts";
import { createStore } from "../src/state/store.ts";
import { railModel } from "../src/views/rail.ts";
import { makeServer, ROOT } from "./helpers.ts";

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

/** A ready page; `startHash` is the address at the load, and the open sheet comes from it as in main. */
async function ready(startHash = "", deleteOn = true) {
  const { server, api } = makeServer(deleteOn ? { delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } } : {});
  const store = createStore<AppState>({ ...initialState("light"), sheet: sheetFromHash(startHash) });
  let hash = startHash;
  const pushes: string[] = [];
  const history: HashHistory = {
    hash: () => hash,
    push: (h) => {
      hash = h;
      pushes.push(h);
    },
    replace: (h) => (hash = h),
  };
  const controller = new Controller(api, store, history, DEFAULT_TIMING);
  controllers.push(controller);
  controller.resize(800, 600, 1);
  await controller.start();
  server.finishScan();
  await controller.poll();
  await settle();
  return { server, store, controller, pushes, hash: () => hash, setHash: (h: string) => (hash = h), tree: () => server.currentTree! };
}

function firstDir(node: MockNode): MockNode {
  const dir = node.children.find((c) => c.kind === Kind.Dir && c.children.length > 1);
  if (!dir) throw new Error("no folder");
  return dir;
}

describe("the sheet in the address", () => {
  it("adds the number of sheet II after the path of sheet I, and nothing for sheet I", () => {
    expect(hashFor("/r/a b", "/r", "disk")).toBe("#/r/a%20b");
    expect(hashFor("/r/a b", "/r", "set")).toBe("#/r/a%20b;2");
    expect(hashFor("/r", "/r", "disk")).toBe("");
    expect(hashFor("/r", "/r", "set")).toBe("#;2");
  });

  it("reads the sheet and the path back, also from a path with a semicolon", () => {
    const hash = hashFor("/r/x;2", "/r", "set");
    expect(hash).toBe("#/r/x%3B2;2");
    expect(sheetFromHash(hash)).toBe("set");
    expect(pathFromHash(hash)).toBe("/r/x;2");
    expect(sheetFromHash(hashFor("/r/x;2", "/r", "disk"))).toBe("disk");
    expect(pathFromHash(hashFor("/r/x;2", "/r", "disk"))).toBe("/r/x;2");
    expect(pathFromHash("#;2")).toBeNull();
    expect(sheetFromHash("")).toBe("disk");
    expect(sheetFromHash("#/r;9")).toBe("disk");
  });

  it("changes the sheet and keeps the folder", () => {
    expect(withSheet("#/r/a", "set")).toBe("#/r/a;2");
    expect(withSheet("#/r/a;2", "disk")).toBe("#/r/a");
    expect(withSheet("#;2", "disk")).toBe("");
    expect(withSheet("", "set")).toBe("#;2");
  });
});

describe("switch of sheets", () => {
  it("keeps the folder of sheet I and the selection there and back, and writes the sheet into the address", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    await t.controller.navigateTo(a.id);
    const f = a.children[0]!;
    t.controller.select(f.id);
    await settle();
    const pushes = t.pushes.length;
    t.controller.setColour("age");
    t.controller.showSheet("set");
    expect(t.store.get().sheet).toBe("set");
    expect(t.hash()).toBe(`${hashForPath(a.path, ROOT)};2`);
    t.controller.showSheet("disk");
    await settle();
    const s = t.store.get();
    expect(s.sheet).toBe("disk");
    expect(s.current?.id).toBe(a.id);
    expect(s.selection).toBe(f.id);
    expect(s.colour).toBe("age");
    expect(t.hash()).toBe(hashForPath(a.path, ROOT));
    // A switch replaces the address; it is not a step of the browser history.
    expect(t.pushes.length).toBe(pushes);
  });

  it("keeps the map: a switch asks for no new map", async () => {
    const t = await ready();
    const layout = t.store.get().layout;
    t.controller.showSheet("set");
    await settle();
    expect(t.store.get().layout).toBe(layout);
    t.controller.showSheet("disk");
    await settle();
    expect(t.store.get().layout).toBe(layout);
  });

  it("clears the pointer state", async () => {
    const t = await ready();
    t.store.update({ hover: { id: 1, slot: 1, source: "map", pointer: { x: 10, y: 10 } } });
    t.controller.showSheet("set");
    expect(t.store.get().hover).toBeNull();
  });

  it("opens on a reload the sheet of the address, and sheet I then shows its folder", async () => {
    const first = await ready();
    const a = firstDir(first.tree().root);
    const t = await ready(`${hashForPath(a.path, ROOT)};2`);
    expect(t.store.get().sheet).toBe("set");
    expect(t.store.get().current?.path).toBe(a.path);
    t.controller.showSheet("disk");
    expect(t.store.get().current?.path).toBe(a.path);
    expect(t.hash()).toBe(hashForPath(a.path, ROOT));
  });

  it("goes to sheet I for a folder change, in one step with the new folder", async () => {
    const t = await ready();
    const a = firstDir(t.tree().root);
    t.controller.showSheet("set");
    const seen: [string, number | undefined][] = [];
    t.store.subscribe((s) => seen.push([s.sheet, s.current?.id]));
    await t.controller.navigateTo(a.id);
    await settle();
    expect(t.store.get().sheet).toBe("disk");
    expect(t.hash()).toBe(hashForPath(a.path, ROOT));
    // Sheet I never shows the old folder after the switch.
    expect(seen.some(([sheet, id]) => sheet === "disk" && id !== a.id)).toBe(false);
  });

  it("stays on sheet II when a new tree comes", async () => {
    const t = await ready();
    t.controller.showSheet("set");
    await t.controller.rescan();
    t.server.finishScan();
    await t.controller.poll();
    await settle();
    expect(t.store.get().sheet).toBe("set");
    expect(t.hash()).toBe("#;2");
  });

  it("follows the sheet of a changed address", async () => {
    const t = await ready();
    t.setHash("#;2");
    await t.controller.historyChanged();
    expect(t.store.get().sheet).toBe("set");
    t.setHash("");
    await t.controller.historyChanged();
    expect(t.store.get().sheet).toBe("disk");
  });

  it("opens a closed column for the list of the set, and leaves it open on the way back", async () => {
    const t = await ready();
    t.controller.setPanelOpen(false);
    t.controller.showSheet("set");
    expect(t.store.get().panelOpen).toBe(true);
    t.controller.showSheet("disk");
    expect(t.store.get().panelOpen).toBe(true);
  });

  it("opens sheet II also with delete off", async () => {
    const t = await ready("", false);
    t.controller.showSheet("set");
    expect(t.store.get().sheet).toBe("set");
  });
});

const status = (partial: Partial<ScanStatus> = {}): ScanStatus =>
  ({
    state: "ready",
    rootPath: "/r",
    scanId: 1,
    scanning: null,
    ready: { files: 1, dirs: 1, allocated: 142e9, logical: 142e9, errors: 0, elapsedMs: 1, finishedUnixMs: 0 },
    error: null,
    volume: null,
    deleteEnabled: true,
    deleteState: "idle",
    set: { revision: 1, places: 0 },
    setDeleteState: "idle",
    build: null,
    ...partial,
  }) as ScanStatus;

const setView = (places: number, allocated: number): SetView => ({
  scanId: 1,
  revision: 2,
  places,
  present: places,
  allocated,
  files: 3,
  kept: 0,
  members: [],
  warnings: [],
});

describe("tabs of the rail", () => {
  const model = (patch: Partial<AppState>) => railModel({ ...initialState("light"), phase: "ready", ...patch });

  it("has two tabs: I Disk with the size of the tree and II To delete on two lines", () => {
    const [disk, set] = model({ status: status() });
    expect([disk!.no, disk!.name, disk!.sum, disk!.open]).toEqual(["I", ["Disk"], "142 GB", true]);
    expect([set!.no, set!.name, set!.open]).toEqual(["II", ["To", "delete"], false]);
    expect(model({ status: status() }).length).toBe(2);
  });

  it("shows an empty set as quiet with the sum empty", () => {
    const [, set] = model({ status: status(), deleteSet: setView(0, 0) });
    expect([set!.sum, set!.sign, set!.quiet]).toEqual(["", false, "empty"]);
    const [, early] = model({ status: status() });
    expect(early!.sum).toBe("");
  });

  it("says off when delete is off", () => {
    const [, set] = model({ status: status({ deleteEnabled: false, set: null }) });
    expect([set!.sum, set!.sign, set!.quiet]).toEqual(["off", false, "off"]);
    expect(set!.title).toMatch(/--allow-delete/);
  });

  it("says that a result waits on tab II: how many items are left, or deleted", () => {
    const member = (path: string, state: string) => ({ path, state, reason: null, estimate: { files: 2, bytes: 2 }, removed: { files: 1, bytes: 1 }, errors: state === "failed" ? 1 : 0, messages: [] });
    const progress = (states: string[]) => ({ state: "failed", scanId: 1, total: { places: 2, files: 4, bytes: 4 }, removed: { files: 2, bytes: 2 }, current: null, members: states.map((s, i) => member(`/r/${i}`, s)), errors: 1, problem: null, result: null, rescan: false, elapsedMs: 0 });
    const [, left] = model({ status: status(), deleteSet: setView(1, 1e9), setDeletion: { phase: "failed", progress: progress(["removed", "failed"]) as never, message: null } });
    expect([left!.sum, left!.sign, left!.quiet]).toEqual(["1 left", true, null]);
    expect(left!.title).toMatch(/1 item was deleted in part/);
    const [, clean] = model({ status: status(), deleteSet: setView(0, 0), setDeletion: { phase: "done", progress: { ...progress(["removed", "removed"]), state: "done" } as never, message: null } });
    expect([clean!.sum, clean!.quiet]).toEqual(["deleted", null]);
  });

  it("shows the sign and the size of the set in the tree", () => {
    const [, set] = model({ status: status({ set: { revision: 2, places: 3 } }), deleteSet: setView(3, 8.96e9) });
    expect([set!.sum, set!.sign, set!.quiet]).toEqual(["8.96 GB", true, null]);
    // The set is not here yet: no sum, rather than a wrong one.
    const [, waiting] = model({ status: status({ set: { revision: 2, places: 3 } }) });
    expect(waiting!.sum).toBe("");
  });

  it("marks the open tab", () => {
    const [disk, set] = model({ status: status(), sheet: "set" });
    expect([disk!.open, set!.open]).toEqual([false, true]);
  });
});
