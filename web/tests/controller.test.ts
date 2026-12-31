import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { HOSTILE_NAMES } from "../mock/scenarios.ts";
import { generateTree, type MockNode } from "../mock/tree.ts";
import { ApiError, StaleScanError } from "../src/api/errors.ts";
import { Kind, type ScanStatus } from "../src/api/types.ts";
import { CHILDREN_PAGE, Controller, DEFAULT_TIMING, keptChildren, type HashHistory } from "../src/app/controller.ts";
import { BuildWatch } from "../src/app/build.ts";
import { keyTarget } from "../src/model/keytarget.ts";
import { FIT, zoomAt } from "../src/model/camera.ts";
import { trailSteps } from "../src/model/trail.ts";
import { initialState, selectedSlot } from "../src/state/app-state.ts";
import { hashForPath } from "../src/state/location.ts";
import { createStore } from "../src/state/store.ts";
import { defaultInputs } from "../src/theme/inputs.ts";
import { mockFetch } from "../mock/fetch.ts";
import { ApiClient } from "../src/api/client.ts";
import { makeServer, ROOT, TOKEN } from "./helpers.ts";

const flush = () => new Promise<void>((resolve) => setImmediate(resolve));

function setup(options: Parameters<typeof makeServer>[0] = {}, startHash = "") {
  const { server, api, clock } = makeServer(options);
  const store = createStore(initialState("light"));
  let hash = startHash;
  const pushes: string[] = [];
  const history: HashHistory = {
    hash: () => hash,
    push: (h) => {
      hash = h;
      pushes.push(h);
    },
    replace: (h) => {
      hash = h;
    },
  };
  const controller = new Controller(api, store, history, DEFAULT_TIMING);
  controller.resize(800, 600, 1);
  const tree = () => server.currentTree!;
  const setHash = (h: string) => (hash = h);
  return { server, api, clock, store, controller, pushes, hash: () => hash, setHash, tree };
}

async function ready(options: Parameters<typeof makeServer>[0] = {}, startHash = "") {
  const t = setup(options, startHash);
  await t.controller.start();
  t.server.finishScan();
  await t.controller.poll();
  return t;
}

function firstDir(node: MockNode, where: (n: MockNode) => boolean = () => true): MockNode {
  const dir = node.children.find((c) => c.kind === Kind.Dir && where(c));
  if (!dir) throw new Error("no directory in the mock tree");
  return dir;
}

/** A tree seed that has a directory with more children than one page. */
function seedWithLargeDir(nodes: number): number {
  for (let seed = 1; seed < 200; seed++) {
    const tree = generateTree({ rootPath: ROOT, nodes, seed });
    if ([...tree.byId.values()].some((n) => n.children.length > CHILDREN_PAGE)) return seed;
  }
  throw new Error("no seed with a large directory");
}

let controllers: Controller[] = [];

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
  controllers = [];
});

afterEach(() => {
  for (const c of controllers) c.stop();
  vi.useRealTimers();
});

describe("Small items selection", () => {
  it("selects just the aggregate and never marks or deletes a substitute", async () => {
    const t = await ready({ delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } });
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    const slot = layout.kind.findIndex((kind, i) => kind === Kind.Other && layout.parent[i]! > 0);
    expect(slot).toBeGreaterThan(0);
    const toggle = vi.spyOn(t.controller.set, "toggle");
    const start = vi.spyOn(t.controller.itemDelete, "start");
    t.controller.shiftClickSlot(slot);
    t.controller.clickSlot(slot);
    await flush();
    expect(selectedSlot(t.store.get())).toBe(slot);
    expect(t.store.get().selection).toBeNull();
    expect(keyTarget(t.store.get())).toBeNull();
    t.controller.markKeyTarget();
    await t.controller.deleteKeyTarget();
    expect(toggle).not.toHaveBeenCalled();
    expect(start).not.toHaveBeenCalled();
    t.controller.clickSlot(slot);
    expect(selectedSlot(t.store.get())).toBe(-1);
    t.controller.clickSlot(slot);
    t.store.update({ layout: { ...layout } });
    expect(t.store.get().aggregate).toBeNull();
  });
});

describe("Controller start", () => {
  it("waits during the first scan, then shows the root", async () => {
    const t = setup();
    controllers.push(t.controller);
    await t.controller.start();
    expect(t.store.get().phase).toBe("waiting");
    expect(t.store.get().status?.state).toBe("scanning");
    expect(t.store.get().groups.get(2)).toBe("audio and video");

    t.server.finishScan();
    await t.controller.poll();
    const s = t.store.get();
    expect(s.phase).toBe("ready");
    expect(s.current?.path).toBe(ROOT);
    expect(s.layout?.rootId).toBe(0);
    expect(s.layout?.width).toBe(800);
    expect(s.children?.items.length).toBe(t.tree().root.children.length);
    expect(t.hash()).toBe("");
  });

  it("opens the directory in the hash", async () => {
    const { server } = makeServer();
    server.finishScan();
    const dir = firstDir(server.currentTree!.root);
    const t = await ready({}, hashForPath(dir.path, ROOT));
    controllers.push(t.controller);
    expect(t.store.get().current?.path).toBe(dir.path);
  });

  it("falls back to the root for a hash outside the tree", async () => {
    const t = await ready({}, "#/somewhere/else");
    controllers.push(t.controller);
    expect(t.store.get().current?.id).toBe(0);
  });

  it("keeps an exact file address and targets only that file, including within the current folder", async () => {
    const probe = makeServer();
    probe.server.finishScan();
    const folder = [...probe.server.currentTree!.byId.values()].find((n) =>
      n.parent && n.children.filter((c) => c.kind === Kind.File).length >= 2)!;
    const [first, second] = folder.children.filter((c) => c.kind === Kind.File);
    const firstHash = hashForPath(first!.path, ROOT);
    const t = await ready({}, firstHash);
    controllers.push(t.controller);
    expect(t.hash()).toBe(firstHash);
    expect(t.store.get().current?.path).toBe(folder.path);
    expect(t.store.get().selectionInfo?.path).toBe(first!.path);
    expect(keyTarget(t.store.get())).toMatchObject({ from: "selection", id: first!.id });
    const otherHash = hashForPath(second!.path, ROOT);
    for (const hash of [otherHash, firstHash, otherHash]) {
      t.setHash(hash);
      await t.controller.historyChanged();
      await flush();
      expect(t.hash()).toBe(hash);
      const file = hash === firstHash ? first! : second!;
      expect(keyTarget(t.store.get())).toMatchObject({ from: "selection", id: file.id });
      expect(t.store.get().selectionInfo?.path).toBe(file.path);
    }
    t.setHash(hashForPath(folder.path, ROOT));
    await t.controller.historyChanged();
    expect(t.store.get().selection).toBeNull();
    expect(t.pushes).toEqual([]);
  });

  it("explains a missing link and repairs it even when its nearest folder is already shown", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const folder = firstDir(t.tree().root);
    for (const suffix of ["/missing", "/missing/no-file"]) {
      t.setHash(hashForPath(folder.path + suffix, ROOT));
      await t.controller.historyChanged();
      expect(t.store.get().current?.path).toBe(folder.path);
      expect(t.store.get().selection).toBeNull();
      expect(t.store.get().notice).toContain("Path not in this scan");
      expect(t.hash()).toBe(hashForPath(folder.path, ROOT));
      expect(t.pushes).toEqual([]);
      t.controller.select(folder.children[0]!.id);
    }
  });

  it("shows the failure of the first scan and can scan again", async () => {
    const t = setup({ failingScans: [1] });
    controllers.push(t.controller);
    t.server.finishScan();
    await t.controller.start();
    expect(t.store.get().phase).toBe("waiting");
    expect(t.store.get().status?.state).toBe("failed");
    await t.controller.rescan();
    expect(t.store.get().status?.state).toBe("scanning");
  });

  it("asks for a new address when the server refuses the token", async () => {
    const t = setup();
    controllers.push(t.controller);
    t.server.finishScan();
    await t.controller.start();
    expect(t.store.get().phase).toBe("ready");
    const status = vi.spyOn(t.api, "status").mockRejectedValue(new ApiError(403, "forbidden", "bad token"));
    await t.controller.poll();
    expect(t.store.get().phase).toBe("no-token");
    status.mockClear();
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.pollIdleMs * 2);
    expect(status).not.toHaveBeenCalled();
  });

  it("drops the whole session and blocks late navigation, clipboard and view updates", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    const node = await t.api.node(dir.id);
    let release!: () => void;
    vi.spyOn(t.api, "node").mockImplementation(() => new Promise((resolve) => {
      release = () => resolve(node);
    }));
    const copy = vi.fn(async () => {});
    const go = vi.fn();
    const history = { hash: t.hash, push: vi.fn(), replace: vi.fn() };
    const controller = new Controller(t.api, t.store, history, DEFAULT_TIMING, copy, undefined, go);
    controllers.push(controller);
    const opening = controller.navigateTo(dir.id);
    const copying = controller.copyPath(dir.id);
    t.store.update({
      hostDialog: { busy: false, names: ["example"], error: null },
      commandsOpen: true, matchesOpen: true, matchSections: [{ group: "old", items: [], total: 1, loading: true }],
      menu: { kind: "more", x: 1, y: 1 }, whatIsOpen: true, notice: "old", selection: dir.id, selectionInfo: node,
    });
    t.api.expire();
    release();
    await Promise.all([opening, copying]);
    controller.hosts.goTo("h-0011223344");
    controller.setCommandsOpen(true);
    controller.showSheet("set");
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.pollIdleMs * 2);
    expect(t.store.get()).toEqual({ ...initialState("light"), palette: expect.any(Object), phase: "no-token", panelOpen: false });
    expect(go).not.toHaveBeenCalled();
    expect(copy).not.toHaveBeenCalled();
    expect(history.push).not.toHaveBeenCalled();
    expect(history.replace).not.toHaveBeenCalled();
  });

  it("ends access on a background refusal even when the host list normally ignores errors", async () => {
    const api = new ApiClient({ token: "expired", fetch: async () => new Response(null, { status: 403 }) });
    const store = createStore(initialState("light"));
    store.update({ status: { sshSources: true } as ScanStatus });
    const c = new Controller(api, store, { hash: () => "", push: vi.fn(), replace: vi.fn() });
    controllers.push(c);
    await c.hosts.loadSources();
    expect(store.get().phase).toBe("no-token");
  });

  it("stops on a refused token in a data request too", async () => {
    const t = await ready();
    controllers.push(t.controller);
    vi.spyOn(t.api, "node").mockRejectedValue(new ApiError(403, "forbidden", "bad token"));
    await t.controller.navigateTo(t.store.get().children!.items[0]!.id);
    expect(t.store.get().phase).toBe("no-token");
  });

  it("reports a lost connection and keeps polling", async () => {
    const t = setup();
    controllers.push(t.controller);
    const status = vi.spyOn(t.api, "status").mockRejectedValueOnce(new TypeError("Failed to fetch"));
    await t.controller.start();
    expect(t.store.get().error).toBe("No connection to the server. Trying again…");
    expect(t.store.get().error).not.toMatch(/fetch/i);
    status.mockRestore();
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.retryMs);
    expect(t.store.get().error).toBeNull();
  });
});

describe("Controller navigation", () => {
  it("enters a directory, pushes the hash and goes up again", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    await t.controller.navigateTo(dir.id);
    const s = t.store.get();
    expect(s.current?.id).toBe(dir.id);
    expect(s.layout?.rootId).toBe(dir.id);
    expect(s.children?.dirId).toBe(dir.id);
    expect(t.pushes).toEqual([hashForPath(dir.path, ROOT)]);

    await t.controller.goUp();
    expect(t.store.get().current?.id).toBe(0);
    expect(t.pushes.at(-1)).toBe("");
  });

  it("enters the nearest directory of a block on double click", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    const fileInSubdir = [...Array(layout.count).keys()].find(
      (s) => layout.kind[s] === Kind.File && layout.parent[s]! > 0,
    )!;
    const parentId = layout.id[layout.parent[fileInSubdir]!]!;
    await t.controller.enterSlot(fileInSubdir);
    expect(t.store.get().current?.id).toBe(parentId);
  });

  it("stays when the nearest directory is the one shown", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    const topFile = [...Array(layout.count).keys()].find((s) => layout.kind[s] === Kind.File && layout.parent[s] === 0);
    expect(topFile).toBeDefined();
    await t.controller.enterSlot(topFile!);
    await t.controller.enterSlot(0);
    expect(t.store.get().current?.id).toBe(0);
    expect(t.pushes).toEqual([]);
  });

  it("follows back and forward in the browser", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    t.setHash(hashForPath(dir.path, ROOT));
    await t.controller.historyChanged();
    expect(t.store.get().current?.path).toBe(dir.path);
    t.setHash("");
    await t.controller.historyChanged();
    expect(t.store.get().current?.id).toBe(0);
    expect(t.pushes).toEqual([]);
  });

  it("keeps the old folder until the map and the index of the new one are here, then changes all in one update", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    const seen: { current: number | undefined; layout: number | undefined; list: number | undefined; rows: number }[] = [];
    const off = t.store.subscribe((s) => seen.push({ current: s.current?.id, layout: s.layout?.rootId, list: s.children?.dirId, rows: s.children?.items.length ?? 0 }));
    await t.controller.navigateTo(dir.id);
    off();
    expect(seen.length).toBeGreaterThan(0);
    for (const s of seen) {
      expect(s.layout).toBe(s.current);
      expect(s.list).toBe(s.current);
      expect(s.rows).toBeGreaterThan(0);
    }
    const s = t.store.get();
    expect(s.current?.id).toBe(dir.id);
    expect(s.sheetBreakdown?.id).toBe(dir.id);
  });

  it("enters a folder with the selection kept in the same update", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root, (d) => d.children.length > 0);
    const inner = dir.children[0]!;
    t.controller.select(inner.id);
    await vi.waitFor(() => expect(t.store.get().selectionInfo?.id).toBe(inner.id));
    const seen: { current: number | undefined; selection: number | null; info: number | undefined }[] = [];
    const off = t.store.subscribe((s, prev) => s.current !== prev.current && seen.push({ current: s.current?.id, selection: s.selection, info: s.selectionInfo?.id }));
    await t.controller.deeper();
    off();
    expect(seen).toEqual([{ current: dir.id, selection: inner.id, info: inner.id }]);
  });

  it("drops a folder change that a newer one overtook", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const [a, b] = t.tree().root.children.filter((c) => c.kind === Kind.Dir);
    const shown: number[] = [];
    const off = t.store.subscribe((s, prev) => s.current !== prev.current && shown.push(s.current!.id));
    await Promise.all([t.controller.navigateTo(a!.id), t.controller.navigateTo(b!.id)]);
    off();
    expect(shown).toEqual([b!.id]);
    expect(t.store.get().layout?.rootId).toBe(b!.id);
    expect(t.hash()).toBe(hashForPath(b!.path, ROOT));
  });

  it("keeps the newest intent: two Ups after a slow enter end one level above the start", async () => {
    const tree = generateTree({ rootPath: ROOT, nodes: 400, seed: 11 });
    const isDir = (n: MockNode) => n.kind === Kind.Dir;
    const start = [...tree.byId.values()].find(
      (n) => isDir(n) && n.parent?.parent && n.parent.children.length > 1 && n.children.length > 1 && n.children.some(isDir),
    )!;
    const t = await ready({}, hashForPath(start.path, ROOT));
    controllers.push(t.controller);
    expect(t.store.get().current?.id).toBe(start.id);
    const inner = firstDir(start);
    const { server } = t;
    const latency = 900;
    const slow = new ApiClient({
      token: TOKEN,
      fetch: async (input, init) => {
        await new Promise((resolve) => setTimeout(resolve, latency));
        return mockFetch(server)(input, init);
      },
    });
    const store = createStore(initialState("light"));
    let hash = hashForPath(start.path, ROOT);
    const history: HashHistory = { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
    const c = new Controller(slow, store, history, DEFAULT_TIMING);
    controllers.push(c);
    c.resize(800, 600, 1);
    void c.start();
    await vi.advanceTimersByTimeAsync(8000);
    expect(store.get().current?.id).toBe(start.id);
    c.select(inner.id);
    await vi.advanceTimersByTimeAsync(3000);
    expect(store.get().selectionInfo?.id).toBe(inner.id);
    void c.navigateTo(inner.id);
    await vi.advanceTimersByTimeAsync(100);
    void c.goUp();
    await vi.advanceTimersByTimeAsync(100);
    void c.goUp();
    await vi.advanceTimersByTimeAsync(8000);
    expect(store.get().current?.id).toBe(start.parent!.id);
    expect(store.get().layout?.rootId).toBe(start.parent!.id);
    expect(hash).toBe(hashForPath(start.parent!.path, ROOT));
  });

  it("asks for a map of the new size after a folder change that a resize overtook", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    const going = t.controller.navigateTo(dir.id);
    t.controller.resize(640, 480, 1);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.resizeDebounceMs);
    await going;
    await vi.waitFor(() => expect(t.store.get().layout?.width).toBe(640));
    expect(t.store.get().layout?.rootId).toBe(dir.id);
  });

  it("pages the children list", async () => {
    const seed = seedWithLargeDir(4000);
    const t = await ready({ tree: { nodes: 4000, seed } });
    controllers.push(t.controller);
    const big = [...t.tree().byId.values()].find((n) => n.kind === Kind.Dir && n.children.length > CHILDREN_PAGE);
    expect(big).toBeDefined();
    await t.controller.navigateTo(big!.id);
    let list = t.store.get().children!;
    expect(list.items.length).toBe(keptChildren(CHILDREN_PAGE + 2, 0, list.total, CHILDREN_PAGE));
    expect(list.total).toBe(big!.children.length);
    await t.controller.loadMoreChildren();
    list = t.store.get().children!;
    expect(list.total - list.items.length === 0 || list.total - list.items.length > 2).toBe(true);
    expect(list.items.map((c) => c.id)).toEqual(big!.children.slice(0, list.items.length).map((c) => c.id));
  });
});

describe("keptChildren", () => {
  it("keeps one page, or all when one or two rows would be left", () => {
    expect(keptChildren(202, 0, 500, 200)).toBe(200);
    expect(keptChildren(202, 0, 202, 200)).toBe(202);
    expect(keptChildren(201, 0, 201, 200)).toBe(201);
    expect(keptChildren(202, 0, 203, 200)).toBe(200);
    expect(keptChildren(30, 0, 30, 200)).toBe(30);
    expect(keptChildren(2, 200, 202, 200)).toBe(2);
  });
});

describe("Controller rescan", () => {
  it("drops the live preview when Stop returns ready with the old scan id", async () => {
    const t = await ready({ live: { firstRun: false }, scanMs: 8000 });
    controllers.push(t.controller);
    expect(t.store.get().live).toBeNull();
    await t.controller.navigateTo(firstDir(t.tree().root).id);
    const before = t.store.get().layout;
    await t.controller.rescan();
    await flush();
    expect(t.store.get().live?.base).toBe(before?.scanId);
    await t.controller.cancelScan();
    expect(t.store.get().live).toBeNull();
    expect(t.store.get().layout).toBe(before);
  });

  it("stops a rescan and keeps the old map, and stops a first scan with no map", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const oldLayout = t.store.get().layout;
    await t.controller.rescan();
    expect(t.store.get().status?.state).toBe("scanning");
    await t.controller.cancelScan();
    expect(t.store.get().status).toMatchObject({ state: "ready", cancelled: true, scanId: 1 });
    expect(t.store.get().layout).toBe(oldLayout);
    expect(t.store.get().phase).toBe("ready");
    // No scan runs: the server refuses, and the page stays as it is.
    await t.controller.cancelScan();
    expect(t.store.get().error).toBeNull();

    const first = setup();
    controllers.push(first.controller);
    await first.controller.start();
    await first.controller.cancelScan();
    expect(first.store.get().status).toMatchObject({ state: "cancelled", cancelled: true, scanId: null });
    expect(first.store.get().phase).toBe("waiting");
    await first.controller.rescan();
    first.server.finishScan();
    await first.controller.poll();
    expect(first.store.get().status).toMatchObject({ state: "ready", cancelled: false });
  });

  it("keeps the old map during the rescan and returns to the same path after it", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    const sub = dir.children.find((c) => c.kind === Kind.Dir) ?? dir;
    await t.controller.navigateTo(sub.id);
    const oldLayout = t.store.get().layout;

    await t.controller.rescan();
    expect(t.store.get().status?.state).toBe("scanning");
    expect(t.store.get().layout).toBe(oldLayout);

    t.server.finishScan();
    await t.controller.poll();
    const s = t.store.get();
    expect(s.current?.path).toBe(sub.path);
    expect(s.current?.id).not.toBe(sub.id);
    expect(s.current?.scanId).toBe(2);
    expect(s.layout?.scanId).toBe(2);
  });

  it("asks no node of the old tree when the rules change with a rescan", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    await t.controller.navigateTo(dir.id);
    await t.controller.rescan();
    const stale: number[] = [];
    const node = t.api.node.bind(t.api);
    vi.spyOn(t.api, "node").mockImplementation((id, signal) => {
      if (t.api.scanId !== t.store.get().status?.scanId) stale.push(id);
      return node(id, signal);
    });
    t.server.finishScan();
    t.server.rules.changed();
    await t.controller.poll();
    for (let i = 0; i < 20; i++) await flush();
    expect(t.store.get().current?.scanId).toBe(2);
    expect(stale).toEqual([]);
  });

  it("drops the node requests of the old tree when a new tree is pinned, and asks the new one", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    await t.controller.navigateTo(dir.id);
    const child = dir.children[0]!;
    const node = t.api.node.bind(t.api);
    const held: (() => void)[] = [];
    const signals: AbortSignal[] = [];
    vi.spyOn(t.api, "node").mockImplementation(async (id, signal) => {
      if (signal) signals.push(signal);
      await new Promise<void>((resolve) => held.push(resolve));
      return node(id, signal);
    });
    t.controller.select(child.id);
    await flush();
    expect(signals).toHaveLength(1);
    await t.controller.rescan();
    t.server.finishScan();
    void t.controller.poll();
    await flush();
    expect(signals[0]!.aborted).toBe(true);
    for (const release of held.splice(0)) release();
    for (let i = 0; i < 40; i++) {
      await flush();
      for (const release of held.splice(0)) release();
    }
    expect(t.store.get().current?.scanId).toBe(2);
  });

  it("goes to the nearest remaining ancestor when the directory is gone", async () => {
    const probe = makeServer();
    probe.server.finishScan();
    const dir = firstDir(probe.server.currentTree!.root, (d) => d.children.some((c) => c.kind === Kind.Dir));
    const sub = firstDir(dir);
    const t = await ready({ omitInScan: { 2: [sub.path] } });
    controllers.push(t.controller);
    await t.controller.navigateTo(t.tree().byPath.get(sub.path)!.id);
    await t.controller.rescan();
    t.server.finishScan();
    await t.controller.poll();
    expect(t.store.get().current?.path).toBe(dir.path);
  });

  it("recovers from a stale scan by reopening the current path", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    await t.controller.navigateTo(dir.id);
    const child = t.store.get().children!.items[0]!;
    await t.controller.rescan();
    t.server.finishScan();
    // The controller has not polled yet, so this request still names the old scan.
    await t.controller.navigateTo(child.id);
    await flush();
    await vi.waitFor(() => expect(t.store.get().current?.scanId).toBe(2));
    expect(t.store.get().current?.path).toBe(dir.path);
  });

  it("accepts a smaller opaque scan ID after an earlier pin", async () => {
    const t = await ready();
    controllers.push(t.controller);
    // The pinned ID has no ordering relationship to the response.
    t.api.pinScan(85);
    await t.api.rescan();
    t.server.finishScan();
    await t.controller.poll();
    expect(t.api.scanId).toBe(2);
    expect(t.store.get().current?.scanId).toBe(2);
    expect(t.store.get().layout?.scanId).toBe(2);
  });
});

describe("Zoomed map names", () => {
  it("reuses names within a zoom range and ignores a late answer after reset", async () => {
    const t = await ready({ tree: { nodes: 1000 } });
    controllers.push(t.controller);
    const initial = t.store.get().layout!;
    const request = vi.spyOn(t.api, "treemap");
    t.store.update({ camera: zoomAt(FIT, 2.5, 0.5, 0.5) });
    await t.controller.loadZoomNames(new AbortController().signal);
    const names = t.store.get().zoomNames!;
    expect(names.scale).toBe(4);
    expect(names.labels.size).toBeGreaterThan(initial.labels.size);
    expect(t.store.get().layout).toBe(initial);
    t.store.update({ camera: zoomAt(FIT, 3, 0.5, 0.5) });
    await t.controller.loadZoomNames(new AbortController().signal);
    expect(request).toHaveBeenCalledTimes(1);
    t.store.update({ camera: zoomAt(FIT, 8, 0.5, 0.5) });
    const late = t.controller.loadZoomNames(new AbortController().signal);
    t.store.update({ camera: FIT, zoomNames: null });
    await late;
    expect(t.store.get().zoomNames).toBeNull();
    expect(t.store.get().layout).toBe(initial);
  });
});

describe("Controller pointer and commands", () => {
  it("loads the details of the hovered block", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    const slot = layout.firstChild[0]!;
    t.controller.hoverMap(slot, { x: 5, y: 5 });
    expect(t.store.get().hover).toMatchObject({ slot, id: layout.id[slot], source: "map" });
    await flush();
    expect(t.store.get().hoverInfo?.id).toBe(layout.id[slot]);
  });

  it("loads the details of the selection", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const child = t.store.get().children!.items[0]!;
    t.controller.select(child.id);
    expect(t.store.get().selection).toBe(child.id);
    await flush();
    expect(t.store.get().selectionInfo?.id).toBe(child.id);
    t.controller.select(null);
    expect(t.store.get().selectionInfo).toBeNull();
  });

  it("drops the late answer for an older selection", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const [a, b] = t.store.get().children!.items;
    const infos: number[] = [];
    const off = t.store.subscribe((s, prev) => s.selectionInfo !== prev.selectionInfo && s.selectionInfo && infos.push(s.selectionInfo.id));
    t.controller.select(a!.id);
    t.controller.select(b!.id);
    await flush();
    await flush();
    off();
    expect(infos).toEqual([b!.id]);
    expect(t.store.get().selectionInfo?.id).toBe(b!.id);
  });

  it("shows a selection in one update without requesting a breakdown of the selected subtree", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = t.store.get().children!.items.find((c) => c.kind === Kind.Dir)!;
    const breakdown = vi.spyOn(t.api, "breakdown");
    const updates: number[] = [];
    const off = t.store.subscribe((s, prev) => {
      if (s.selectionInfo && s.selectionInfo !== prev.selectionInfo) updates.push(s.selectionInfo.id);
    });
    t.controller.select(dir.id);
    await vi.waitFor(() => expect(t.store.get().selectionInfo?.id).toBe(dir.id));
    off();
    expect(updates).toEqual([dir.id]);
    expect(breakdown).not.toHaveBeenCalled();
  });

  it("reloads the page once when the status has another build", async () => {
    const t = setup();
    let reloads = 0;
    const stored = new Map<string, string>();
    const watch = new BuildWatch(
      { getItem: (k) => stored.get(k) ?? null, setItem: (k, v) => void stored.set(k, v) },
      () => reloads++,
    );
    const c = new Controller(t.api, t.store, { hash: () => "", push: () => undefined, replace: () => undefined }, DEFAULT_TIMING, undefined, watch);
    controllers.push(c, t.controller);
    await c.start();
    await c.poll();
    expect(reloads).toBe(0);
    t.server.build = "other";
    await c.poll();
    await c.poll();
    expect(reloads).toBe(1);
  });

  it("copies the path of the selection", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const copied: string[] = [];
    const c = new Controller(t.api, t.store, { hash: () => "", push: () => undefined, replace: () => undefined }, DEFAULT_TIMING, async (text) => {
      copied.push(text);
    });
    controllers.push(c);
    const child = t.store.get().children!.items[0]!;
    t.store.update({ selection: child.id });
    await c.copyPath();
    expect(copied).toEqual([`${ROOT}/${child.name}`]);
    expect(t.store.get().notice).toBe("Path copied.");
  });

  it("copies the true bytes of a path with hidden characters", async () => {
    const t = await ready({ tree: { nodes: 3000, names: HOSTILE_NAMES } });
    controllers.push(t.controller);
    const copied: string[] = [];
    const c = new Controller(t.api, t.store, { hash: () => "", push: () => undefined, replace: () => undefined }, DEFAULT_TIMING, async (text) => {
      copied.push(text);
    });
    controllers.push(c);
    const hostile = [...t.server.currentTree!.byPath.values()].find((n) => /[\u202e\u200b]/.test(n.name))!;
    expect(hostile).toBeDefined();
    t.store.update({ selection: hostile.id });
    await c.copyPath();
    expect(copied).toEqual([hostile.path]);
    expect(copied[0]).toMatch(/[\u202e\u200b]/);
    expect(copied[0]).not.toContain("\u00a4");
  });

  it("opens the folder of a selected file", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root, (d) => d.children.some((c) => c.kind === Kind.File));
    const file = dir.children.find((c) => c.kind === Kind.File)!;
    t.controller.select(file.id);
    await flush();
    await t.controller.openSelection();
    expect(t.store.get().current?.id).toBe(dir.id);
  });

  it("toggles the key focus", async () => {
    const t = await ready();
    controllers.push(t.controller);
    t.controller.setKeyFocus(6);
    expect(t.store.get().keyFocus).toBe(6);
    t.controller.setKeyFocus(6);
    expect(t.store.get().keyFocus).toBeNull();
  });

  it("switches between type and age without a new layout and clears the key focus", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout;
    expect(layout).not.toBeNull();
    t.controller.setKeyFocus(2);
    const treemap = vi.spyOn(t.api, "treemap");
    const breakdown = vi.spyOn(t.api, "breakdown");
    t.controller.toggleColour();
    expect(t.store.get().colour).toBe("age");
    expect(t.store.get().keyFocus).toBeNull();
    t.controller.setColour("place");
    expect(t.store.get().colour).toBe("place");
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.resizeDebounceMs);
    await flush();
    expect(t.store.get().layout).toBe(layout);
    expect(treemap).not.toHaveBeenCalled();
    expect(breakdown).not.toHaveBeenCalled();
  });

  it("cycles place and age only; the old rules mode is gone", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const treemap = vi.spyOn(t.api, "treemap");
    t.controller.toggleColour();
    expect(t.store.get().colour).toBe("age");
    t.controller.toggleColour();
    expect(t.store.get().colour).toBe("place");
    await flush();
    expect(treemap).not.toHaveBeenCalled();
  });

  it("asks again for the map with places and named places when the rules change", async () => {
    const t = await ready();
    controllers.push(t.controller);
    await flush();
    const treemap = vi.spyOn(t.api, "treemap");
    const breakdown = vi.spyOn(t.api, "breakdown");
    t.server.rules.changed();
    await t.controller.poll();
    await flush();
    expect(treemap).toHaveBeenCalledTimes(1);
    expect(treemap.mock.calls[0]![0]).toMatchObject({ places: true, entities: true });
    expect("rules" in treemap.mock.calls[0]![0]).toBe(false);
    expect(t.store.get().layout!.placesStamp?.revision).toBe(t.server.rules.revision);
    expect(breakdown).not.toHaveBeenCalled();
    // Nothing changed: no new request.
    await t.controller.poll();
    await flush();
    expect(treemap).toHaveBeenCalledTimes(1);
  });

  it("shows the parent directory for an other block", async () => {
    const t = await ready({ tree: { nodes: 3000 } });
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    const other = [...Array(layout.count).keys()].find((s) => layout.kind[s] === Kind.Other);
    expect(other).toBeDefined();
    t.controller.hoverMap(other!, { x: 1, y: 1 });
    await flush();
    expect(t.store.get().hoverInfo?.id).toBe(layout.id[layout.parent[other!]!]);
  });

  it("maps a list hover to the block on the map", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const child = t.store.get().children!.items[0]!;
    t.controller.hoverList(child.id);
    expect(t.store.get().hover).toMatchObject({ id: child.id, slot: t.store.get().layout!.slotOf.get(child.id) });
    t.controller.clearHover();
    expect(t.store.get().hover).toBeNull();
  });

  it("reveals the selection", async () => {
    const onReveal = vi.fn();
    const t = await ready({ onReveal });
    controllers.push(t.controller);
    await t.controller.reveal();
    expect(onReveal).not.toHaveBeenCalled();
    const child = t.store.get().children!.items[0]!;
    t.controller.select(child.id);
    await t.controller.reveal();
    expect(onReveal).toHaveBeenCalledWith(`${ROOT}/${child.name}`);
  });

  it("does not reveal on a server without Reveal", async () => {
    const onReveal = vi.fn();
    const t = await ready({ onReveal, noReveal: true });
    controllers.push(t.controller);
    expect(t.store.get().status!.revealEnabled).toBe(false);
    expect(t.controller.canReveal).toBe(false);
    t.controller.select(t.store.get().children!.items[0]!.id);
    await t.controller.reveal();
    expect(onReveal).not.toHaveBeenCalled();
  });

  it("does not select an other block", async () => {
    const t = await ready();
    controllers.push(t.controller);
    t.controller.select(-1);
    expect(t.store.get().selection).toBeNull();
  });

  it("asks for one new treemap after a burst of resizes", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const treemap = vi.spyOn(t.api, "treemap");
    t.controller.resize(700, 500, 1);
    t.controller.resize(650, 480, 1);
    t.controller.resize(640, 470, 2);
    expect(treemap).not.toHaveBeenCalled();
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.resizeDebounceMs);
    expect(treemap).toHaveBeenCalledTimes(1);
    expect(treemap.mock.calls[0]![0]).toMatchObject({ w: 640, h: 470 });
    await flush();
    expect(t.store.get().layout?.width).toBe(640);
  });

  it("keeps the newest map when an older answer comes last", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const real = t.api.treemap.bind(t.api);
    const held: { w: number; release: () => void }[] = [];
    vi.spyOn(t.api, "treemap").mockImplementation(async (req) => {
      const layout = await real(req);
      await new Promise<void>((release) => held.push({ w: req.w, release }));
      return layout;
    });
    t.controller.resize(700, 500, 1);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.resizeDebounceMs);
    t.controller.resize(640, 470, 1);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.resizeDebounceMs);
    await flush();
    expect(held.map((h) => h.w)).toEqual([700, 640]);
    held[1]!.release();
    await flush();
    expect(t.store.get().layout?.width).toBe(640);
    held[0]!.release();
    await flush();
    expect(t.store.get().layout?.width).toBe(640);
    expect(t.store.get().layoutLoading).toBe(false);
  });

  it("only redraws for a new pixel ratio", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const treemap = vi.spyOn(t.api, "treemap");
    t.controller.resize(800, 600, 2);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.resizeDebounceMs);
    expect(treemap).not.toHaveBeenCalled();
    expect(t.store.get().viewport.pixelRatio).toBe(2);
  });

  it("loads the group names once without replacing the current palette", async () => {
    const t = setup();
    controllers.push(t.controller);
    const groups = vi.spyOn(t.api, "groups").mockResolvedValue([{ id: 82, name: "images" }, { id: 3, name: "archives" }]);
    const inputs = { ...defaultInputs("light"), mapChroma: 0.5 };
    t.controller.setTheme("light", inputs);
    const day = t.store.get().palette;
    await t.controller.start();
    expect(t.store.get().palette).toBe(day);
    expect(day.place(0).fill).toBe("#d7dedf");
    const names = t.store.get().groups;
    expect(names.get(82)).toBe("images");
    expect(names.get(3)).toBe("archives");
    t.controller.setTheme("dark", defaultInputs("dark"));
    expect(t.store.get().palette.scheme).toBe("dark");
    expect(t.store.get().palette.place(0).fill).toBe("#276290");
    t.controller.setTheme("light", defaultInputs("light"));
    expect(t.store.get().palette.place(0).fill).toBe("#d0dfe7");
    await t.controller.poll();
    expect(t.store.get().groups).toBe(names);
    expect(groups).toHaveBeenCalledOnce();
  });

  it("asks for a map with chains and label thresholds", async () => {
    const t = setup();
    controllers.push(t.controller);
    const spy = vi.spyOn(t.api, "treemap");
    await t.controller.start();
    t.server.finishScan();
    await t.controller.poll();
    await flush();
    const req = spy.mock.calls.at(-1)![0];
    expect(req).toMatchObject({ collapse: true, labelW: 39, labelH: 14, minPx: 3 });
    expect(t.store.get().layout?.values.size).toBeGreaterThan(0);
  });

  it("keeps the displayed folder's breakdown until navigation changes the map", async () => {
    const t = await ready();
    controllers.push(t.controller);
    await flush();
    const original = t.store.get().sheetBreakdown;
    expect(original?.id).toBe(t.store.get().current!.id);
    const dir = t.store.get().children!.items.find((c) => c.kind === Kind.Dir)!;
    const breakdown = vi.spyOn(t.api, "breakdown");
    t.controller.select(dir.id);
    await flush();
    expect(t.store.get().sheetBreakdown).toBe(original);
    t.controller.select(null);
    expect(t.store.get().sheetBreakdown).toBe(original);
    expect(breakdown).not.toHaveBeenCalled();
    await t.controller.navigateTo(dir.id);
    expect(t.store.get().sheetBreakdown?.id).toBe(dir.id);
    expect(breakdown).toHaveBeenCalledTimes(1);
  });

  it("refreshes status once when two visits share a stale folder breakdown", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const dir = firstDir(t.tree().root);
    let fail!: (e: Error) => void;
    const breakdown = vi.spyOn(t.api, "breakdown").mockReturnValueOnce(new Promise((_, reject) => {
      fail = reject;
    }));
    const first = t.controller.navigateTo(dir.id);
    await flush();
    await t.controller.navigateTo(t.tree().root.id);
    const second = t.controller.navigateTo(dir.id);
    await flush();
    expect(breakdown).toHaveBeenCalledTimes(1);
    const poll = vi.spyOn(t.controller, "poll");
    fail(new StaleScanError(2));
    await Promise.all([first, second]);
    expect(poll).toHaveBeenCalledTimes(1);
  });

  it("selects the block on a click and clears it on a click on the selected block", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    let deep = -1;
    for (let i = 1; i < layout.count; i++) if (layout.level[i]! >= 2 && layout.id[i]! >= 0) deep = i;
    expect(deep).toBeGreaterThan(0);
    t.controller.clickSlot(deep);
    expect(t.store.get().selection).toBe(layout.id[deep]);
    t.controller.clickSlot(deep);
    expect(t.store.get().selection).toBeNull();
    t.controller.clickSlot(deep);
    expect(t.store.get().selection).toBe(layout.id[deep]);
    t.controller.clickSlot(0);
    expect(t.store.get().selection).toBeNull();
  });

  it("widens the selection along the trail with Up and narrows it back with Down", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    let deep = -1;
    for (let i = 1; i < layout.count; i++) if (layout.level[i]! >= 3 && layout.kind[i] === Kind.File && layout.id[i]! >= 0) deep = i;
    expect(deep).toBeGreaterThan(0);
    t.controller.clickSlot(deep);
    await flush();
    expect(t.store.get().trail?.id).toBe(layout.id[deep]);
    const chain = trailSteps(t.store.get().current, t.store.get().trail)
      .map((s) => s.id)
      .reverse();
    expect(chain.length).toBeGreaterThanOrEqual(3);
    for (const id of chain.slice(1)) {
      t.controller.widen();
      expect(t.store.get().selection).toBe(id);
    }
    // The folder above the top one is the shown folder: Up stays.
    t.controller.widen();
    expect(t.store.get().selection).toBe(chain.at(-1));
    for (const id of [...chain].reverse().slice(1)) {
      t.controller.narrow();
      expect(t.store.get().selection).toBe(id);
    }
    t.controller.narrow();
    expect(t.store.get().selection).toBe(chain[0]);
    expect(t.store.get().trail?.id).toBe(chain[0]);
  });

  it("starts a new trail on a click elsewhere, and keeps it when a folder of the trail is selected", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    const files: number[] = [];
    for (let i = 1; i < layout.count; i++) if (layout.level[i]! >= 3 && layout.kind[i] === Kind.File && layout.id[i]! >= 0) files.push(i);
    const [a, b] = [files[0]!, files.at(-1)!];
    t.controller.clickSlot(a);
    await flush();
    t.controller.select(layout.id[layout.parent[a]!]!, "trail");
    await flush();
    expect(t.store.get().trail?.id).toBe(layout.id[a]);
    t.controller.clickSlot(b);
    await flush();
    expect(t.store.get().trail?.id).toBe(layout.id[b]);
  });

  it("a direct selection of an ancestor starts there instead of carrying the old file", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    const file = [...layout.slotOf.values()].find((i) => layout.level[i]! >= 3 && layout.kind[i] === Kind.File)!;
    const folder = layout.id[layout.parent[file]!]!;
    t.controller.clickSlot(file);
    await flush();
    t.controller.select(folder);
    await flush();
    expect(t.store.get().trail?.id).toBe(folder);
    t.controller.narrow();
    expect(t.store.get().selection).toBe(folder);
    t.controller.widen();
    t.controller.narrow();
    expect(t.store.get().selection).toBe(folder);
    expect(t.store.get().trail?.id).toBe(folder);
  });

  it("selects the folder of the block under the pointer on Up with no selection; Down goes to the block", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    let deep = -1;
    for (let i = 1; i < layout.count; i++) if (layout.level[i]! >= 2 && layout.kind[i] === Kind.File && layout.id[i]! >= 0) deep = i;
    t.controller.hoverMap(deep, { x: 1, y: 1 });
    await flush();
    t.controller.widen();
    await flush();
    expect(t.store.get().selection).toBe(layout.id[layout.parent[deep]!]);
    t.controller.narrow();
    expect(t.store.get().selection).toBe(layout.id[deep]);
  });

  it("M and Mod+Backspace with no selection act on the block under the pointer, fixed at the key press", async () => {
    const t = await ready({ delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } });
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    const files: number[] = [];
    for (let i = 1; i < layout.count; i++) if (layout.level[i]! >= 2 && layout.kind[i] === Kind.File && layout.id[i]! >= 0) files.push(i);
    const [a, b] = [files[0]!, files.at(-1)!];
    const toggled: (number | null)[] = [];
    const started: number[] = [];
    vi.spyOn(t.controller.set, "toggle").mockImplementation(async (id) => void toggled.push(id));
    vi.spyOn(t.controller.itemDelete, "start").mockImplementation(async (id) => void started.push(id ?? -1));
    t.controller.hoverMap(a, { x: 1, y: 1 });
    await flush();
    t.controller.markKeyTarget();
    expect(toggled).toEqual([layout.id[a]]);
    expect(t.store.get().selection).toBeNull();
    // The pointer moves on right after the press (the system dialog is open): the press keeps its item.
    const pressed = t.controller.deleteKeyTarget();
    t.controller.hoverMap(b, { x: 2, y: 2 });
    await pressed;
    expect(started).toEqual([layout.id[a]]);
    // While a delete runs: the notice of every way to start a delete, and no delete; M gets the notice of the marks.
    await flush();
    const notices: string[] = [];
    vi.spyOn(t.controller, "notify").mockImplementation((text: string) => void notices.push(text));
    t.store.update({ deletion: { phase: "removing", name: "x", path: "/x", progress: null, message: null } });
    await t.controller.deleteKeyTarget();
    expect(started).toEqual([layout.id[a]]);
    expect(notices).toEqual(["Wait for the delete to finish."]);
    t.store.update({ deletion: null });
    // With a selection the pointer never takes the key.
    t.controller.select(layout.id[b]!);
    await flush();
    t.controller.hoverMap(a, { x: 1, y: 1 });
    await flush();
    t.controller.markKeyTarget();
    expect(toggled.at(-1)).toBe(layout.id[b]);
  });

  it("after a change of folder the keys never act on an item of the folder before", async () => {
    const t = await ready();
    controllers.push(t.controller);
    const layout = t.store.get().layout!;
    let deep = -1;
    for (let i = 1; i < layout.count; i++) if (layout.level[i]! >= 2 && layout.kind[i] === Kind.File && layout.id[i]! >= 0) deep = i;
    const old = layout.id[deep]!;
    t.controller.hoverMap(deep, { x: 1, y: 1 });
    await flush();
    expect(keyTarget(t.store.get())?.id).toBe(old);
    await t.controller.descend(deep, -1);
    const now = t.store.get();
    expect(now.layout).not.toBe(layout);
    // The pointer is still: a new hover comes for the new map, and until its details are here there is no target.
    const slot = now.layout!.slotOf.get(old) ?? 1;
    t.controller.hoverMap(slot, { x: 1, y: 1 });
    expect(keyTarget(t.store.get())).toBeNull();
    await flush();
    expect(keyTarget(t.store.get())?.id).toBe(t.store.get().hover!.id);
    expect(t.store.get().hoverInfo?.id).toBe(t.store.get().hover!.id);
  });

  it("switches the labels", async () => {
    const t = await ready();
    controllers.push(t.controller);
    expect(t.store.get().labels).toBe(true);
    t.controller.toggleLabels();
    expect(t.store.get().labels).toBe(false);
    t.controller.toggleLabels();
    expect(t.store.get().labels).toBe(true);
  });
});

describe("Controller delete", () => {
  const confirm = { answer: "confirm", confirmMs: 1000, removeMs: 1000 } as const;
  const settle = async () => {
    for (let i = 0; i < 30; i++) await flush();
  };

  async function selected(options: Parameters<typeof makeServer>[0], pick: (t: Awaited<ReturnType<typeof ready>>) => number) {
    const t = await ready(options);
    controllers.push(t.controller);
    const id = pick(t);
    t.controller.select(id);
    await settle();
    expect(t.store.get().selectionInfo?.id).toBe(id);
    return t;
  }

  /** Lets the server time pass and the page poll the progress. */
  async function step(t: Awaited<ReturnType<typeof ready>>, ms: number) {
    t.clock.advance(ms);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.pollDeleteMs);
    await settle();
  }

  it("does nothing when delete is off", async () => {
    const t = await selected({}, (t) => t.store.get().children!.items[0]!.id);
    expect(t.store.get().status!.deleteEnabled).toBe(false);
    expect(t.store.get().selectionInfo!.deletable).toBe(false);
    await t.controller.itemDelete.start();
    expect(t.store.get().deletion).toBeNull();
  });

  it("follows a confirmed delete and shows the new tree with the parent selected", async () => {
    const t = await selected({ delete: confirm }, (t) => firstDir(firstDir(t.tree().root)).id);
    const gone = t.store.get().selectionInfo!;
    const parentPath = gone.path.slice(0, gone.path.lastIndexOf("/"));
    const oldScan = t.api.scanId;
    await t.controller.itemDelete.start();
    expect(t.store.get().deletion).toMatchObject({ phase: "confirming", name: gone.name });
    await step(t, 1000);
    expect(t.store.get().deletion!.phase).toBe("removing");
    expect(t.store.get().deletion!.progress!.total.bytes).toBe(gone.allocated);
    await step(t, 1000);
    const state = t.store.get();
    expect(state.deletion).toMatchObject({ phase: "done", name: gone.name });
    expect(t.api.scanId).not.toBe(oldScan);
    expect(state.current!.scanId).toBe(t.api.scanId);
    expect(state.current!.path).toBe(ROOT);
    expect(state.layout!.scanId).toBe(t.api.scanId);
    expect(state.selectionInfo!.path).toBe(parentPath);
    expect(t.tree().byPath.has(gone.path)).toBe(false);
    expect(state.current!.allocated).toBe(t.tree().root.allocated);
    // Moving on clears the line of the delete.
    t.controller.select(null);
    expect(t.store.get().deletion).toBeNull();
  });

  it("puts the done progress in before the new tree, so the map shows the place erased first", async () => {
    const t = await selected({ delete: confirm }, (t) => t.store.get().children!.items[0]!.id);
    const oldScan = t.store.get().layout!.scanId;
    const seen: string[] = [];
    t.store.subscribe((state, prev) => {
      if (state.layout !== prev.layout) seen.push(`layout ${state.layout!.scanId === oldScan ? "old" : "new"}`);
      if (state.deletion?.progress?.state !== prev.deletion?.progress?.state) seen.push(`progress ${state.deletion?.progress?.state}`);
    });
    await t.controller.itemDelete.start();
    await step(t, 1000);
    await step(t, 1000);
    expect(seen).toEqual(["progress confirming", "progress removing", "progress done", "layout new"]);
  });

  it("selects nothing more when the item was right in the shown folder", async () => {
    const t = await selected({ delete: confirm }, (t) => t.store.get().children!.items[0]!.id);
    await t.controller.itemDelete.start();
    await step(t, 1000);
    await step(t, 1000);
    expect(t.store.get().deletion!.phase).toBe("done");
    expect(t.store.get().selection).toBeNull();
    expect(t.store.get().current!.path).toBe(ROOT);
  });

  it("shows a cancel and keeps the tree", async () => {
    const t = await selected({ delete: { ...confirm, answer: "cancel" } }, (t) => t.store.get().children!.items[0]!.id);
    const scan = t.api.scanId;
    await t.controller.itemDelete.start();
    await step(t, 1000);
    expect(t.store.get().deletion!.phase).toBe("cancelled");
    expect(t.api.scanId).toBe(scan);
    await step(t, 1000);
    expect(t.store.get().deletion!.phase).toBe("cancelled");
  });

  it("shows the errors of a partial delete and the rescan after it", async () => {
    const t = await selected({ delete: { ...confirm, errors: 2 } }, (t) => t.store.get().children!.items[0]!.id);
    await t.controller.itemDelete.start();
    await step(t, 1000);
    await step(t, 1000);
    const deletion = t.store.get().deletion!;
    expect(deletion.phase).toBe("failed");
    expect(deletion.progress!.errors).toBe(2);
    expect(deletion.progress!.rescan).toBe(true);
    expect(t.store.get().status!.state).toBe("scanning");
  });

  it("sends no second delete while one runs", async () => {
    const t = await selected({ delete: confirm }, (t) => t.store.get().children!.items[0]!.id);
    await t.controller.itemDelete.start();
    const other = t.store.get().children!.items[1]!.id;
    t.controller.select(other);
    await settle();
    await t.controller.itemDelete.start();
    expect(t.store.get().deletion!.phase).toBe("confirming");
    expect(t.store.get().deletion!.name).not.toBe(t.store.get().selectionInfo!.name);
  });

  it("deletes the shown folder when nothing is selected, and never the scan root", async () => {
    const t = await ready({ delete: confirm });
    controllers.push(t.controller);
    const calls: number[] = [];
    const deleteItem = t.api.deleteItem.bind(t.api);
    t.api.deleteItem = (id, attempt) => (calls.push(id), deleteItem(id, attempt));
    await t.controller.itemDelete.start();
    await t.controller.itemDelete.start(t.store.get().current!.id);
    expect(t.store.get().deletion).toBeNull();
    const dir = firstDir(t.tree().root);
    await t.controller.navigateTo(dir.id);
    await settle();
    expect(t.store.get().selection).toBeNull();
    await t.controller.itemDelete.start();
    expect(calls).toEqual([dir.id]);
    expect(t.store.get().deletion).toMatchObject({ phase: "confirming", name: dir.name });
    await step(t, 1000);
    await step(t, 1000);
    expect(t.store.get().deletion!.phase).toBe("done");
    expect(t.store.get().current!.path).toBe(ROOT);
    expect(t.tree().byPath.has(dir.path)).toBe(false);
  });

  it("deletes a node by its id that is not selected, after the same request", async () => {
    const t = await ready({ delete: confirm });
    controllers.push(t.controller);
    const calls: number[] = [];
    const deleteItem = t.api.deleteItem.bind(t.api);
    t.api.deleteItem = (id, attempt) => (calls.push(id), deleteItem(id, attempt));
    const deep = firstDir(firstDir(t.tree().root));
    await t.controller.itemDelete.start(deep.id);
    expect(calls).toEqual([deep.id]);
    expect(t.store.get().deletion).toMatchObject({ phase: "confirming", name: deep.name });
  });

  it("drops the notice of a set change when a delete starts", async () => {
    const t = await selected({ delete: confirm }, (t) => t.store.get().children!.items[0]!.id);
    t.controller.notify("Added x to the delete set.", { label: "Undo", run: () => {} });
    expect(t.store.get().noticeAction).toBe("Undo");
    await t.controller.itemDelete.start();
    expect(t.store.get().notice).toBeNull();
    expect(t.store.get().noticeAction).toBeNull();
  });

  it("shows a refusal of the server plainly", async () => {
    const t = await selected({ delete: confirm }, (t) => t.store.get().children!.items[0]!.id);
    t.server.finishScan();
    await t.api.rescan();
    t.server.finishScan();
    await t.controller.itemDelete.start();
    expect(t.store.get().deletion).toMatchObject({ phase: "refused", message: "The last scan has changed. Select the item again." });
  });
});
