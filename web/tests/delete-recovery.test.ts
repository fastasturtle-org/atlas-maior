// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { MockHosts } from "../mock/hosts.ts";
import type { MockDeleteOptions } from "../mock/server.ts";
import { ApiClient } from "../src/api/client.ts";
import { ApiError, MapReplacedError } from "../src/api/errors.ts";
import { Controller, DEFAULT_TIMING } from "../src/app/controller.ts";
import { anyDeleteRuns, canDeleteSet, initialState } from "../src/state/app-state.ts";
import { ITEM_ATTEMPT_KEY, type TabStorage } from "../src/state/location.ts";
import { createStore } from "../src/state/store.ts";
import { sourceSession } from "../src/state/source-memory.ts";
import { mountDeleteLog } from "../src/views/deletelog.ts";
import { mountPlace } from "../src/views/place.ts";
import { mountSetList } from "../src/views/setlist.ts";
import { makeServer, TOKEN } from "./helpers.ts";

const settle = () => new Promise<void>((done) => setImmediate(done));
const { retryMs, pollDeleteMs } = DEFAULT_TIMING;
const logError = "cannot write /private/test/deletes.log: Permission denied";
let controller: Controller;

beforeEach(() => vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] }));
afterEach(() => {
  controller?.stop();
  document.body.replaceChildren();
  vi.useRealTimers();
});

const history = { hash: () => "", push() {}, replace() {} };
async function page(kind: "item" | "set", options: Partial<MockDeleteOptions> = {}, remote = false, session?: TabStorage) {
  const { api: localApi, server, clock } = makeServer({ delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000, ...options } });
  let api = localApi;
  const stateAtStart = initialState("light");
  if (remote) {
    const local = makeServer().server;
    local.hosts = new MockHosts({
      token: TOKEN, names: ["build-host"], plan: { connectMs: 0, checkMs: 0 },
      now: clock.now, build: () => local.build, makeServer: () => server,
    });
    stateAtStart.tree = local.hosts.openHost("build-host");
    api = new ApiClient({ token: TOKEN, tree: stateAtStart.tree, fetch: mockFetch(local) });
  }
  const store = createStore(stateAtStart);
  controller = new Controller(api, store, history, undefined, undefined, undefined, undefined, session);
  const place = document.createElement("section");
  const review = document.createElement("section");
  const log = document.createElement("div");
  document.body.replaceChildren(log, place, review);
  mountDeleteLog(log, store);
  mountPlace(place, store, controller, false);
  mountSetList(review, store, controller);
  controller.resize(900, 600, 1);
  server.finishScan();
  await controller.start();
  await settle();
  const id = store.get().children!.items[0]!.id;
  await controller.set.toggle(id);
  controller.select(id);
  if (kind === "set") controller.showSheet("set");
  await settle();
  const button = document.querySelector<HTMLButtonElement>(kind === "item" ? ".delete-now" : ".set-list-delete")!;
  const line = document.querySelector<HTMLElement>(kind === "item" ? ".delete-state" : ".set-list-phase")!;
  const state = () => kind === "item" ? store.get().deletion : store.get().setDeletion;
  const lostPost = (error: Error = new TypeError("Failed to fetch")) => {
    if (kind === "item") {
      const submit = api.deleteItem.bind(api);
      return vi.spyOn(api, "deleteItem").mockImplementation(async (node, attempt) => {
        await submit(node, attempt);
        throw error;
      });
    }
    const submit = api.deleteTheSet.bind(api);
    return vi.spyOn(api, "deleteTheSet").mockImplementation(async (scan, revision, attempt) => {
      await submit(scan, revision, attempt);
      throw error;
    });
  };
  const step = async (ms: number, wait = pollDeleteMs) => {
    clock.advance(ms);
    await vi.advanceTimersByTimeAsync(wait);
    await settle();
  };
  expect(button.hidden || button.disabled).toBe(false);
  return { api, store, server, id, state, button, line, log, lostPost, step };
}

describe("reloading during Delete now", () => {
  beforeEach(() => sessionStorage.clear());
  afterEach(() => sessionStorage.clear());

  async function reload(api: ApiClient, tree: string | null = null, session: TabStorage = sessionStorage) {
    controller.stop();
    const store = createStore({ ...initialState("light"), tree });
    controller = new Controller(api, store, history, undefined, undefined, undefined, undefined, session);
    const report = document.createElement("section");
    const review = document.createElement("section");
    document.body.replaceChildren(report, review);
    mountDeleteLog(report, store);
    mountSetList(review, store, controller);
    controller.resize(900, 600, 1);
    await controller.start();
    await settle();
    return { store, report, review };
  }

  async function replacement() {
    const { api, server } = makeServer({ delete: { answer: "cancel", confirmMs: 1000, removeMs: 1000 } });
    server.finishScan();
    const item = vi.spyOn(api, "deleteItem");
    const set = vi.spyOn(api, "deleteTheSet");
    const next = await reload(api);
    expect(item).not.toHaveBeenCalled();
    expect(set).not.toHaveBeenCalled();
    return { ...next, api };
  }

  describe.each(["item", "set"] as const)("replacing a helper during %s deletion", (kind) => {
    it.each([false, true])("distinguishes a refused POST from a later replacement (replaced on POST=%s)", async (replaced) => {
      const t = await page(kind, {}, false, sessionStorage);
      const post = vi.spyOn(t.api, kind === "item" ? "deleteItem" : "deleteTheSet").mockImplementation(async () => {
        if (!replaced) throw new ApiError(409, "changed", "The item changed.");
        const error = new MapReplacedError(true);
        t.api.expire(error);
        throw error;
      });
      t.button.click();
      await settle();
      if (!replaced) {
        expect(t.state()?.phase).toBe("refused");
        t.api.expire(new MapReplacedError());
      }
      const next = await replacement();
      expect(post).toHaveBeenCalledOnce();
      expect(next.report.hidden).toBe(!replaced);
      expect(next.report.textContent.includes("Request declined")).toBe(replaced);
      expect(next.report.textContent).not.toContain("unknown");
    });

    it.each([false, true])("keeps the terminal reply when refreshing the new map fails (log failure=%s)", async (failed) => {
      const t = await page(kind, failed ? { logError } : {}, false, sessionStorage);
      const post = vi.spyOn(t.api, kind === "item" ? "deleteItem" : "deleteTheSet");
      t.button.click();
      await settle();
      await t.step(1000);
      const read = t.api.node.bind(t.api);
      let bytes: number | undefined;
      vi.spyOn(t.api, "node").mockImplementation(async (id, signal) => {
        const progress = t.state()?.progress;
        if (progress?.state !== "done") return read(id, signal);
        bytes = progress.removed.bytes;
        const replacement = new MapReplacedError();
        t.api.expire(replacement);
        throw replacement;
      });
      await t.step(1000);
      expect(t.api.replaced).toBe(true);
      expect(post).toHaveBeenCalledOnce();
      expect(sessionStorage.getItem(ITEM_ATTEMPT_KEY)).toBeNull();
      const saved = sessionStorage.getItem("maior.interrupted");
      expect(saved).toBeTruthy();
      expect(JSON.parse(saved!)).toEqual(kind === "item" ? { kind, logFailed: failed }
        : { kind, logFailed: failed, removed: 1, total: 1, bytes });
      const next = await replacement();
      expect(next.report.hidden).toBe(false);
      expect(next.report.textContent).toContain(kind === "item" ? "Item deleted." : "Deleted 1 item, ");
      expect(next.report.textContent.includes("Could not write")).toBe(failed);
      expect(next.report.textContent).not.toContain("/private");
      const shown = next.report.textContent;
      next.api.expire(new MapReplacedError());
      const again = await replacement();
      expect(again.report.textContent).toBe(shown);
      again.report.querySelector("button")!.click();
      again.api.expire(new MapReplacedError());
      expect((await replacement()).report.hidden).toBe(true);
    });

    it("carries an undismissed log warning with the actual partial result", async () => {
      const t = await page(kind, { logError, errors: 2 }, false, sessionStorage);
      t.button.click();
      await settle();
      await t.step(1000);
      await t.step(1000);
      const shown = t.log.textContent;
      expect(shown).toContain("2 deletion errors.");
      expect(shown).toContain("Could not write");
      t.api.expire(new MapReplacedError());
      const next = await replacement();
      expect(next.report.textContent).toBe(shown);
    });

    it("uses the current request even when the previous operation has a completed result", async () => {
      const t = await page(kind, { logError }, false, sessionStorage);
      t.button.click();
      await settle();
      await t.step(1000);
      await t.step(1000);
      expect(t.log.hidden).toBe(false);
      const id = t.store.get().children!.items[0]!.id;
      if (kind === "item") {
        await controller.set.toggle(id);
        await controller.set.deleteAll();
      } else {
        await controller.itemDelete.start(id);
      }
      const active = kind === "item" ? t.store.get().setDeletion : t.store.get().deletion;
      expect(active?.phase).toBe("confirming");
      t.api.expire(new MapReplacedError());
      const next = await replacement();
      expect(next.report.textContent).toContain("Deletion status unknown");
      expect(next.report.textContent).not.toContain("Could not write");
    });
  });

  it("does not turn a rejected list into an unknown deletion if the follow-up read loses the helper", async () => {
    const t = await page("set", {}, false, sessionStorage);
    const post = vi.spyOn(t.api, "deleteTheSet").mockRejectedValueOnce(new ApiError(409, "stale_revision", "Changed"));
    let phase: string | undefined;
    let enabled = false;
    vi.spyOn(t.api, "deleteSet").mockImplementationOnce(async () => {
      phase = t.state()?.phase;
      enabled = canDeleteSet(t.store.get());
      const error = new MapReplacedError();
      t.api.expire(error);
      throw error;
    });
    t.button.click();
    await settle();
    expect(t.api.replaced).toBe(true);
    expect(post).toHaveBeenCalledOnce();
    expect((await replacement()).report.hidden).toBe(true);
    expect(phase).toBe("refused");
    expect(enabled).toBe(false);
  });

  it("keeps the previous warning while a list operation from another tab finishes", async () => {
    const t = await page("item", { logError }, false, sessionStorage);
    t.button.click();
    await settle();
    await t.step(1000);
    await t.step(1000);
    const shown = t.log.textContent;
    expect(shown).toContain("Could not write");
    t.api.expire(new MapReplacedError());

    const { api, server, clock } = makeServer({ delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } });
    server.finishScan();
    server.set.add(server.currentTree!.byId.get(t.id)!.path);
    const set = await api.deleteSet();
    await api.deleteTheSet(set.scanId!, set.revision, 71);
    const { store, report } = await reload(api);
    expect(store.get().setDeletion?.phase).toBe("confirming");
    for (let i = 0; i < 2; ++i) {
      clock.advance(1000);
      await vi.advanceTimersByTimeAsync(pollDeleteMs);
      await settle();
    }
    expect(store.get().setDeletion?.phase).toBe("done");
    expect(report.textContent).toBe(shown);
  });

  it.each(["item", "set"] as const)("carries only an unknown result through a helper restart after an accepted %s POST", async (kind) => {
    const t = await page(kind, {}, false, sessionStorage);
    const submit = t.lostPost();
    const read = kind === "item" ? "deleteProgress" : "setDeleteProgress";
    vi.spyOn(t.api, read).mockRejectedValueOnce(new TypeError("disconnected"));
    t.button.click();
    await settle();
    expect(t.state()?.phase).toBe("checking");
    t.api.expire(new ApiError(409, "map_replaced", "The map session changed."));
    expect(submit).toHaveBeenCalledOnce();
    expect(sessionStorage.getItem(ITEM_ATTEMPT_KEY)).toBeNull();
    const next = await replacement();
    const { report } = next;
    expect(report.hidden).toBe(false);
    expect(report.textContent).toContain("Deletion status unknown");
    expect(report.textContent).not.toContain(t.server.currentTree!.root.path);
    report.querySelector("button")!.click();
    expect((await reload(next.api)).report.hidden).toBe(true);
  });

  it("retries a lost first read of a running list removal without replaying it", async () => {
    const t = await page("set", { logError }, false, sessionStorage);
    const post = vi.spyOn(t.api, "deleteTheSet");
    t.button.click();
    await settle();
    const reads = vi.spyOn(t.api, "setDeleteProgress").mockRejectedValueOnce(new TypeError("disconnected"));
    const { store } = await reload(t.api);
    expect(reads).toHaveBeenCalledOnce();
    await controller.poll();
    await settle();
    expect(store.get().setDeletion?.phase).toBe("confirming");
    await t.step(1000);
    expect(store.get().setDeletion?.phase).toBe("removing");
    await t.step(1000);
    expect(store.get().setDeletion?.phase).toBe("done");
    expect(store.get().deletionReport).not.toBeNull();
    expect(post).toHaveBeenCalledOnce();
  });

  it.each([false, true])("resumes this tab's exact attempt and remembers dismissal (remote=%s)", async (remote) => {
    const t = await page("item", { logError }, remote, sessionStorage);
    const post = vi.spyOn(t.api, "deleteItem");
    const setPost = vi.spyOn(t.api, "deleteTheSet");
    t.button.click();
    await settle();
    const tree = t.store.get().tree;
    const session = sourceSession(sessionStorage, tree)!;
    if (remote) expect(sessionStorage.getItem(ITEM_ATTEMPT_KEY)).toBeNull();
    expect(JSON.parse(session.getItem(ITEM_ATTEMPT_KEY)!)).toEqual({
      tree, attempt: t.state()!.progress!.attempt, scanId: 1, id: t.id,
    });
    await t.step(1000);
    const read = t.api.deleteProgress.bind(t.api);
    let release!: () => void;
    vi.spyOn(t.api, "deleteProgress").mockImplementationOnce(async () => {
      await new Promise<void>((ready) => { release = ready; });
      return read();
    });
    const { store, report, review } = await reload(t.api, tree);
    expect(store.get().deletion?.phase).toBe("checking");
    controller.showSheet("set");
    await settle();
    expect(review.querySelector<HTMLButtonElement>(".set-list-delete")!.disabled).toBe(true);
    await controller.set.clear();
    await controller.set.deleteAll();
    await controller.itemDelete.start(t.id);
    expect(store.get().deleteSet?.present).toBe(1);
    release();
    await settle();
    expect(store.get().deletion).toMatchObject({ phase: "removing", path: t.store.get().deletion!.path });
    await t.step(1000);
    expect(store.get().current?.scanId).toBe(2);
    expect(report.hidden).toBe(false);
    expect(report.textContent).toContain("Item deleted. Could not write to the deletion log.");
    expect(document.body.innerHTML).not.toContain("/private/test");
    const next = await reload(t.api, tree);
    expect(next.report.textContent).toBe(report.textContent);
    next.report.querySelector("button")!.click();
    expect(session.getItem(ITEM_ATTEMPT_KEY)).toBeNull();
    const dismissed = await reload(t.api, tree);
    expect(dismissed.report.hidden).toBe(true);
    expect(dismissed.store.get().deletion).toBeNull();
    expect(post).toHaveBeenCalledOnce();
    expect(setPost).not.toHaveBeenCalled();
  });

  it("keeps a recovered success without a false log warning, even after a lost progress read", async () => {
    const t = await page("item", {}, false, sessionStorage);
    const post = t.lostPost();
    t.button.click();
    await settle();
    vi.spyOn(t.api, "deleteProgress").mockRejectedValueOnce(new TypeError("Failed to fetch"));
    const { store, report } = await reload(t.api);
    expect(store.get().deletion?.phase).toBe("checking");
    await t.step(1000, retryMs);
    await t.step(1000);
    expect(report.hidden).toBe(false);
    expect(report.textContent).toContain("Item deleted.");
    expect(report.textContent).not.toContain("Could not write");
    t.api.expire();
    expect(report.hidden).toBe(true);
    expect(sessionStorage.getItem(ITEM_ATTEMPT_KEY)).toBeNull();
    expect(post).toHaveBeenCalledOnce();
  });

  it.each(["attempt", "scanId", "id"])("rejects a previous result with a different %s", async (field) => {
    const t = await page("item", { logError }, false, sessionStorage);
    t.button.click();
    await settle();
    await t.step(1000);
    await t.step(1000);
    const stored = JSON.parse(sessionStorage.getItem(ITEM_ATTEMPT_KEY)!);
    sessionStorage.setItem(ITEM_ATTEMPT_KEY, JSON.stringify({ ...stored, [field]: stored[field] + 1 }));
    const { store, report } = await reload(t.api);
    await t.step(0, 2 * retryMs);
    expect(store.get().deletion).toMatchObject({ phase: "unknown", progress: null, path: "" });
    expect(report.hidden).toBe(true);
    expect(sessionStorage.getItem(ITEM_ATTEMPT_KEY)).toBeNull();
  });

  it("keeps an interrupted host result through local navigation and repeated reloads until dismissal", async () => {
    const t = await page("item", { logError }, true, sessionStorage);
    const tree = t.store.get().tree!;
    t.button.click();
    await settle();
    await t.step(1000);
    await t.step(1000);
    t.api.expire(new MapReplacedError());
    const local = makeServer();
    local.server.finishScan();
    const other = await reload(local.api);
    expect(other.report.hidden).toBe(true);
    const host = await reload(local.api, tree);
    expect(host.report.textContent).toContain("Could not write to the deletion log.");
    const again = await reload(local.api, tree);
    expect(again.report.textContent).toBe(host.report.textContent);
    again.report.querySelector("button")!.click();
    expect((await reload(local.api, tree)).report.hidden).toBe(true);
  });

  it("does not claim a foreign job when the tree differs or storage is inaccessible", async () => {
    const t = await page("item", {}, false, sessionStorage);
    t.button.click();
    await settle();
    const read = vi.spyOn(t.api, "deleteProgress");
    const other = await reload(t.api, "h-0000000000");
    expect(other.store.get().deletion).toBeNull();
    const denied = () => { throw new Error("Storage denied"); };
    const blocked = await reload(t.api, null, { getItem: denied, setItem: denied, removeItem: denied });
    await controller.set.clear();
    expect(blocked.store.get().deleteSet?.present).toBe(1);
    expect(read).not.toHaveBeenCalled();
    expect(blocked.store.get().deletion).toBeNull();
    await t.step(1000, 0);
    await controller.poll();
    await t.step(1000, 0);
    await controller.poll();
    await settle();
    const id = blocked.store.get().children!.items[0]!.id;
    await controller.itemDelete.start(id);
    expect(blocked.store.get().deletion?.phase).toBe("confirming");
  });
});

describe.each(["item", "set"] as const)("interrupted %s deletion", (kind) => {
  it("follows the accepted POST through the real button, dialog and updated map without replay", async () => {
    const { api, store, state, button, line, log, lostPost, step } = await page(kind);
    const before = api.scanId;
    const post = lostPost();
    button.click();
    await settle();
    await controller.poll();
    expect(state()?.phase).toBe("confirming");
    expect(state()?.progress?.attempt).toBeGreaterThan(0);
    expect(line.textContent).not.toContain("Not deleted");
    button.click();
    await step(1000);
    expect(state()?.phase).toBe("removing");
    await step(1000);
    expect(state()?.phase).toBe("done");
    expect(state()?.progress?.logError).toBeNull();
    expect(log.hidden).toBe(true);
    expect(store.get().current?.scanId).not.toBe(before);
    expect(store.get().deleteSet?.places).toBe(0);
    expect(store.get().sheet).toBe("disk");
    expect(post).toHaveBeenCalledTimes(1);
  });

  it("blocks both kinds of removal during an outage and recovers the cancellation after a timeout", async () => {
    const { api, store, id, state, button, line, log, lostPost, step } = await page(kind, { answer: "cancel", logError });
    const post = lostPost(new ApiError(502, "remote_timeout", "timeout"));
    const check = vi.spyOn(api, kind === "item" ? "deleteProgress" : "setDeleteProgress");
    check.mockRejectedValueOnce(new TypeError("Failed to fetch")).mockRejectedValueOnce(new DOMException("timeout", "TimeoutError"));
    button.click();
    await settle();
    expect(line.textContent).toContain("Checking deletion status");
    expect(anyDeleteRuns(store.get())).toBe(true);
    const other = vi.spyOn(api, kind === "item" ? "deleteTheSet" : "deleteItem");
    button.click();
    await controller.itemDelete.start(id);
    await controller.set.deleteAll();
    await controller.set.clear();
    await step(1000, retryMs);
    expect(state()?.phase).toBe("checking");
    await step(0, retryMs);
    expect(state()?.phase).toBe("cancelled");
    expect(line.textContent).toContain("Cancelled");
    expect(log.hidden).toBe(true);
    expect(anyDeleteRuns(store.get())).toBe(false);
    expect(store.get().deleteSet?.places).toBe(1);
    expect(post).toHaveBeenCalledTimes(1);
    expect(other).not.toHaveBeenCalled();
  });

  it("never attributes an older result to a new attempt on the very same scan and target", async () => {
    const { api, store, state, button, line, step } = await page(kind, { answer: "cancel" });
    button.click();
    await settle();
    await step(1000);
    expect(state()?.phase).toBe("cancelled");
    const post = vi.spyOn(api, kind === "item" ? "deleteItem" : "deleteTheSet")
      .mockRejectedValue(new DOMException("timeout", "TimeoutError"));
    button.click();
    await settle();
    expect(state()?.phase).toBe("checking");
    await step(0, 2 * retryMs);
    expect(state()?.phase).toBe("unknown");
    expect(line.textContent).toContain("Deletion status unknown");
    expect(line.textContent).not.toContain("Not deleted");
    expect(anyDeleteRuns(store.get())).toBe(false);
    expect(post).toHaveBeenCalledTimes(1);
  });

  it("drops the outstanding progress check on session expiry", async () => {
    const { api, store, button, lostPost, step } = await page(kind);
    const post = lostPost();
    const check = vi.spyOn(api, kind === "item" ? "deleteProgress" : "setDeleteProgress");
    check.mockRejectedValueOnce(new TypeError("Failed to fetch"));
    button.click();
    await settle();
    expect(anyDeleteRuns(store.get())).toBe(true);
    api.expire();
    await step(2000, 3 * retryMs);
    expect(store.get()).toMatchObject({ phase: "no-token", deletion: null, setDeletion: null });
    expect(check).toHaveBeenCalledTimes(1);
    expect(post).toHaveBeenCalledTimes(1);
  });

  it("does not unlock on idle progress while the other endpoint is busy", async () => {
    const { api, store, id, state, button, step } = await page(kind, { answer: "cancel" });
    // Another tab started a different job. Our POST never reached the server.
    if (kind === "item") await api.deleteTheSet(api.scanId!, store.get().deleteSet!.revision);
    else await api.deleteItem(id);
    const post = vi.spyOn(api, kind === "item" ? "deleteItem" : "deleteTheSet")
      .mockRejectedValue(new TypeError("Failed to fetch"));
    button.click();
    await settle();
    await step(0, 3 * retryMs);
    expect(state()?.phase).toBe("checking");
    expect(anyDeleteRuns(store.get())).toBe(true);
    await step(1000, 3 * retryMs);
    expect(state()?.phase).toBe("unknown");
    expect(post).toHaveBeenCalledTimes(1);
  });

  it("drops a status that arrived after a completed removal changed the tree", async () => {
    const { api, store, button, step } = await page(kind);
    const old = await api.status();
    let release!: () => void;
    const held = new Promise<void>((ready) => { release = ready; });
    vi.spyOn(api, "status").mockImplementationOnce(async () => { await held; return old; });
    const published: number[] = [];
    store.subscribe((state) => { if (state.status === old) published.push(state.status.scanId!); });
    const poll = controller.poll();
    await settle();
    button.click();
    await settle();
    await step(1000);
    await step(1000);
    expect(api.scanId).toBe(2);
    release();
    await poll;
    await settle();
    expect(published).toEqual([]);
    expect(store.get().status?.scanId).toBe(2);
    expect(store.get().current?.scanId).toBe(2);
  });

  it("reads a finished result after the connection recovers, without needing to see intermediate progress", async () => {
    const { api, store, state, button, lostPost, step } = await page(kind);
    const post = lostPost();
    const progress = vi.spyOn(api, kind === "item" ? "deleteProgress" : "setDeleteProgress");
    progress.mockRejectedValueOnce(new TypeError("Failed to fetch"));
    button.click();
    await settle();
    expect(state()?.phase).toBe("checking");
    await step(1000, 0);
    await controller.poll();
    await step(1000, 0);
    await controller.poll();
    await step(0, retryMs);
    expect(state()?.phase).toBe("done");
    expect(store.get().current?.scanId).toBe(2);
    expect(store.get().deleteSet?.present).toBe(0);
    expect(post).toHaveBeenCalledTimes(1);
  });

  it("never pins an older map on a late success after another scan", async () => {
    const { api, server, store, state, button, log, lostPost, step } = await page(kind, { logError });
    const post = lostPost();
    vi.spyOn(api, kind === "item" ? "deleteProgress" : "setDeleteProgress")
      .mockRejectedValueOnce(new TypeError("Failed to fetch"));
    button.click();
    await settle();
    await step(1000, 0);
    await api.status();
    await step(1000, 0);
    await api.rescan();
    server.finishScan();
    await controller.poll();
    const pin = vi.spyOn(api, "pinScan");
    await step(0, retryMs);
    expect(state()?.phase).toBe("done");
    expect(pin).not.toHaveBeenCalledWith(2);
    expect(store.get().current?.scanId).toBe(3);
    expect(log.hidden).toBe(false);
    expect(log.textContent).toContain("Could not write to the deletion log.");
    expect(post).toHaveBeenCalledTimes(1);
  });
});

it("keeps an unresolved set deletion on return to the review until a replacement scan loads", async () => {
  const { api, server, button, line, step, state } = await page("set");
  const request = vi.spyOn(api, "deleteTheSet").mockRejectedValue(new TypeError("Failed to fetch"));
  const check = vi.spyOn(api, "setDeleteProgress");
  button.click();
  await settle();
  expect(state()?.phase).toBe("checking");
  controller.showSheet("disk");
  await step(0, 2 * retryMs);
  expect(state()?.phase).toBe("unknown");
  for (const sheet of ["set", "disk", "set"] as const) {
    controller.showSheet(sheet);
    await settle();
    expect(state()?.phase).toBe("unknown");
    if (sheet === "set") {
      expect(line.hidden).toBe(false);
      expect(line.innerText).toContain("Deletion status unknown");
    }
  }
  await controller.rescan();
  expect(state()?.phase).toBe("unknown");
  server.finishScan();
  await controller.poll();
  await settle();
  expect(state()).toBeNull();
  expect(line.hidden).toBe(true);
  expect(request).toHaveBeenCalledOnce();
  expect(check).toHaveBeenCalledTimes(3);
});

describe.each(["item", "set"] as const)("the %s deletion log", (kind) => {
  it.each([false, true])("shows the success and a separate, path-free warning on Disk (remote=%s)", async (remote) => {
    const { api, store, state, button, log, lostPost, step } = await page(kind, { logError }, remote);
    if (remote) expect(store.get().remote?.host).toBe("build-host");
    const post = lostPost();
    button.click();
    await settle();
    await step(1000);
    expect(log.hidden).toBe(true);
    await step(1000);
    expect(state()).toMatchObject({ phase: "done", progress: { errors: 0, logError } });
    expect(store.get().sheet).toBe("disk");
    expect(store.get().current?.scanId).toBe(2);
    expect(log.hidden).toBe(false);
    expect(log.querySelector("span")?.textContent).toMatch(kind === "item" ? /^Item deleted\.$/ : /^Deleted 1 item, .+\.$/);
    expect(store.get().notice).toBeNull();
    expect(log.querySelector("strong")?.textContent).toBe("Could not write to the deletion log.");
    expect(document.body.innerHTML).not.toContain("/private/test");
    controller.select(null);
    controller.showSheet("set");
    await controller.set.refresh(true);
    controller.showSheet("disk");
    await controller.poll();
    await step(0, 2 * DEFAULT_TIMING.noticeMs);
    expect(log.hidden).toBe(false);
    log.querySelector("button")!.click();
    await controller.set.refresh(true);
    await controller.poll();
    expect(log.hidden).toBe(true);
    expect(post).toHaveBeenCalledTimes(1);
    expect(await api.deleteSet()).toMatchObject({ places: 0 });
  });

  it("keeps the removal errors and the warning through the automatic rescan", async () => {
    const { api, server, store, state, button, line, log, lostPost, step } = await page(kind, { errors: 2, logError });
    const post = lostPost();
    button.click();
    await settle();
    await step(1000);
    await step(1000);
    expect(state()).toMatchObject({ phase: "failed", progress: { errors: 2, rescan: true, logError } });
    if (kind === "item") expect(line.textContent).toContain("2 items could not be deleted");
    else {
      expect(store.get().sheet).toBe("set");
      expect(document.querySelector(".set-list-outcome")?.textContent).toContain("deleted in part");
    }
    expect(log.querySelector("span")?.textContent).toContain("2 deletion errors.");
    expect(log.querySelector("strong")?.textContent).toContain("Could not write");
    expect(log.hidden).toBe(false);
    server.finishScan();
    await controller.poll();
    await controller.set.refresh(true);
    expect(store.get().current?.scanId).toBe(2);
    expect(store.get().deleteSet?.present).toBe(1);
    expect(log.hidden).toBe(false);
    expect(post).toHaveBeenCalledTimes(1);
    api.expire();
    expect(log.hidden).toBe(true);
  });
});

it("reports skipped members accurately after a reload and clears the warning for the next removal", async () => {
  let skip = "";
  const { api, store, state, button, log, lostPost, step } = await page("set", { logError, skip: (path) => path === skip });
  skip = store.get().deleteSet!.members[0]!.path;
  await controller.set.toggle(store.get().children!.items[1]!.id);
  const post = lostPost();
  button.click();
  await settle();
  await step(1000);
  await step(1000);
  expect(state()?.phase).toBe("done");
  expect(store.get().sheet).toBe("set");
  expect(store.get().deleteSet?.members.map((m) => m.path)).toEqual([skip]);
  expect(log.textContent).toContain("Deleted 1 of 2 items.");
  controller.stop();

  const reloaded = createStore(initialState("light"));
  controller = new Controller(api, reloaded, { hash: () => "", push() {}, replace() {} });
  const warning = document.createElement("div");
  mountDeleteLog(warning, reloaded);
  controller.resize(390, 844, 1);
  await controller.start();
  await settle();
  expect(warning.hidden).toBe(false);
  expect(warning.textContent).toBe(log.textContent);
  expect(post).toHaveBeenCalledTimes(1);
  await controller.itemDelete.start(reloaded.get().deleteSet!.members[0]!.id);
  expect(reloaded.get().deletion?.phase).toBe("confirming");
  expect(warning.hidden).toBe(true);
});

it("does not claim that nothing was deleted if the server failed after removal started", async () => {
  const { state, button, line, log, lostPost, step } = await page("item", { problem: "Removal was interrupted", logError });
  const post = lostPost();
  button.click();
  await settle();
  await step(1000);
  await step(1000);
  expect(state()?.phase).toBe("failed");
  expect(line.textContent).toContain("Removal was interrupted");
  expect(line.textContent).not.toContain("Not deleted");
  expect(log.hidden).toBe(false);
  expect(log.textContent).toContain("Deletion interrupted.");
  expect(post).toHaveBeenCalledTimes(1);
});
