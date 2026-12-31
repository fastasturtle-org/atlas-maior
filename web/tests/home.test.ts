import { afterEach, describe, expect, it, vi } from "vitest";
import { Kind, type ScanStatus } from "../src/api/types.ts";
import { Controller, DEFAULT_TIMING } from "../src/app/controller.ts";
import { currentScan, homeState, isNewPlaces, placesNotice, switchSafe } from "../src/model/home.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { makeServer } from "./helpers.ts";

const place = { name: "Studio", path: "D:/Studio", kind: "folder" };
const snapshot = { generation: 1, places: [place], recent: [] };
const status = (patch: Partial<ScanStatus>) => ({
  state: "scanning", rootPath: "D:/Studio", system: "Windows",
  scanning: { files: 100, dirs: 2, allocated: 1e9, elapsedMs: 3000 }, ...patch,
} as ScanStatus);

describe("desktop Home snapshots", () => {
  it("distinguishes a pending page from a failed first scan and a usable map", () => {
    expect(homeState(null)).toBe("waiting");
    expect(homeState(status({}))).toBe("ready");
    expect(homeState(status({ state: "ready" }))).toBe("ready");
    for (const state of ["failed", "cancelled"] as const) {
      expect(homeState(status({ state, scanning: null, ready: null }))).toBe("failed");
    }
    // A rescan failure can still have a usable previous result.
    expect(homeState(status({ state: "failed", ready: { files: 1 } as ScanStatus["ready"] }))).toBe("ready");
  });

  it("uses only increasing generations and never shifts an index past a bad row", () => {
    expect(isNewPlaces(snapshot, 0)).toBe(true);
    expect(isNewPlaces(snapshot, 1)).toBe(false);
    expect(isNewPlaces({ ...snapshot, generation: 2, error: "clear", busy: false }, 1)).toBe(true);
    for (const bad of [null, {}, false, { ...snapshot, places: null }, { ...snapshot, recent: [null, place] },
      { ...snapshot, recent: [{ ...place, path: 3 }] }, { ...snapshot, recent: [{ ...place, kind: "url" }] },
      { ...snapshot, busy: 1 }, { ...snapshot, error: "arbitrary markup" }]) expect(isNewPlaces(bad, 0)).toBe(false);
    for (const generation of [-1, 0, 0.1, "1", NaN, Number.MAX_SAFE_INTEGER + 1]) {
      expect(isNewPlaces({ ...snapshot, generation }, 0)).toBe(false);
    }
  });

  it("shows a native path during a live scan and gives the server's final figures", () => {
    const s = { ...initialState("light"), status: status({}) };
    expect(currentScan(s)).toMatchObject({ path: "D:\\Studio", summary: "Scanning… · 1 GB · 100 files" });
    s.status = status({ state: "ready", scanning: null, ready: { files: 1, allocated: 6000 } as ScanStatus["ready"] });
    expect(currentScan(s).summary).toBe("6 KB · 1 file");
    expect(currentScan({ ...s, status: status({ state: "cancelled", scanning: null }) }).summary).toBe("Scan stopped");
  });

  it("locks switching during edits, a modal or an existing removal, even during handover", () => {
    const s = { ...initialState("light"), homeOpen: true, switchingRoot: true, status: status({}) };
    expect(switchSafe(s)).toBe(true);
    for (const other of [{ homeOpen: false }, { pendingMarks: 1 }, { commandsOpen: true }, { matchesOpen: true },
      { hostDialog: { busy: false, names: [], error: null } }, { status: status({ deleteState: "confirming" }) },
      { status: status({ setDeleteState: "removing" }) }]) expect(switchSafe({ ...s, ...other })).toBe(false);
    expect(placesNotice({ ...s, pendingMarks: 1 }, null)).toContain("Saving marks");
    expect(placesNotice(s, { ...snapshot, places: [], error: "open" })).toContain("current scan");
  });
});

let controller: Controller;
afterEach(() => {
  controller?.stop();
  vi.useRealTimers();
});

async function session() {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
  const { server, api } = makeServer({ review: true });
  const store = createStore(initialState("light"));
  const history = { hash: () => "", push: vi.fn(), replace: vi.fn() };
  controller = new Controller(api, store, history, DEFAULT_TIMING);
  controller.resize(760, 500, 1);
  await controller.start();
  controller.showHome();
  server.finishScan();
  await controller.poll();
  await controller.set.refresh();
  const id = server.currentTree!.root.children.find((n) => n.kind === Kind.Dir)!.id;
  return { store, api, id, history };
}

describe("one current map", () => {
  it("finishes a scan behind Home and keeps the selected item, folder and route on return", async () => {
    const { store, id, history } = await session();
    expect(store.get()).toMatchObject({ homeOpen: true, phase: "ready" });
    controller.showSheet("disk");
    controller.select(id);
    controller.hoverList(id, true);
    const before = store.get();
    const pushes = history.push.mock.calls.length;
    controller.showHome();
    expect(store.get()).toMatchObject({ homeOpen: true, hover: null, selection: id });
    controller.showSheet("disk");
    expect(store.get().homeOpen).toBe(false);
    expect(store.get().current).toBe(before.current);
    expect(store.get().layout).toBe(before.layout);
    expect(store.get().camera).toBe(before.camera);
    expect(history.push).toHaveBeenCalledTimes(pushes);
    controller.showSheet("set");
    controller.showHome();
    store.update({ switchingRoot: true });
    controller.showSheet("disk");
    expect(store.get()).toMatchObject({ homeOpen: true, sheet: "set" });
    store.update({ switchingRoot: false });
    controller.showSheet("set");
    expect(store.get()).toMatchObject({ homeOpen: false, sheet: "set" });
  });

  it("waits for marks and their undo before the native shell may retire a session", async () => {
    const { store, id } = await session();
    controller.showSheet("disk");
    const marking = controller.set.toggle(id);
    controller.showHome();
    expect(switchSafe(store.get())).toBe(false);
    await marking;
    expect(store.get().deleteSet?.places).toBe(1);
    expect(switchSafe(store.get())).toBe(true);
    controller.showSheet("set");
    const undo = controller.set.undo();
    controller.showHome();
    expect(switchSafe(store.get())).toBe(false);
    await undo;
    expect(store.get().deleteSet?.places).toBe(0);
    expect(switchSafe(store.get())).toBe(true);
  });

  it("releases the guard even on overlapping lookups that fail", async () => {
    const { store } = await session();
    const first = controller.set.toggle(9999998);
    const second = controller.set.toggle(9999999);
    expect(store.get().pendingMarks).toBe(2);
    await Promise.all([first, second]);
    expect(store.get().pendingMarks).toBe(0);
    expect(switchSafe(store.get())).toBe(true);
  });
});
