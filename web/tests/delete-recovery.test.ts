// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { ApiError } from "../src/api/errors.ts";
import { Controller, DEFAULT_TIMING } from "../src/app/controller.ts";
import { anyDeleteRuns, initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountPlace } from "../src/views/place.ts";
import { mountSetList } from "../src/views/setlist.ts";
import { makeServer } from "./helpers.ts";

const settle = () => new Promise<void>((done) => setImmediate(done));
const { retryMs, pollDeleteMs } = DEFAULT_TIMING;
let controller: Controller;

beforeEach(() => vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] }));
afterEach(() => {
  controller?.stop();
  document.body.replaceChildren();
  vi.useRealTimers();
});

async function page(kind: "item" | "set", answer: "confirm" | "cancel" = "confirm", problem?: string) {
  const { api, server, clock } = makeServer({ delete: { answer, confirmMs: 1000, removeMs: 1000, problem } });
  const store = createStore(initialState("light"));
  controller = new Controller(api, store, { hash: () => "", push() {}, replace() {} });
  const place = document.createElement("section");
  const review = document.createElement("section");
  document.body.replaceChildren(place, review);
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
  const line = document.querySelector(kind === "item" ? ".delete-state" : ".set-list-phase")!;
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
  return { api, store, server, id, state, button, line, lostPost, step };
}

describe.each(["item", "set"] as const)("interrupted %s deletion", (kind) => {
  it("follows the accepted POST through the real button, dialog and updated map without replay", async () => {
    const { api, store, state, button, line, lostPost, step } = await page(kind);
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
    expect(store.get().current?.scanId).not.toBe(before);
    expect(store.get().deleteSet?.places).toBe(0);
    expect(store.get().sheet).toBe("disk");
    expect(post).toHaveBeenCalledTimes(1);
  });

  it("blocks both kinds of removal during an outage and recovers the cancellation after a timeout", async () => {
    const { api, store, id, state, button, line, lostPost, step } = await page(kind, "cancel");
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
    expect(anyDeleteRuns(store.get())).toBe(false);
    expect(store.get().deleteSet?.places).toBe(1);
    expect(post).toHaveBeenCalledTimes(1);
    expect(other).not.toHaveBeenCalled();
  });

  it("never attributes an older result to a new attempt on the very same scan and target", async () => {
    const { api, store, state, button, line, step } = await page(kind, "cancel");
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
    const { api, store, id, state, button, step } = await page(kind, "cancel");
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
    const { api, server, store, state, button, lostPost, step } = await page(kind);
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
    expect(post).toHaveBeenCalledTimes(1);
  });
});

it("does not claim that nothing was deleted if the server failed after removal started", async () => {
  const { state, button, line, lostPost, step } = await page("item", "confirm", "Removal was interrupted");
  const post = lostPost();
  button.click();
  await settle();
  await step(1000);
  await step(1000);
  expect(state()?.phase).toBe("failed");
  expect(line.textContent).toContain("Removal was interrupted");
  expect(line.textContent).not.toContain("Not deleted");
  expect(post).toHaveBeenCalledTimes(1);
});
