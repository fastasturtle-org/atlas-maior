// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { makeScenarioServer } from "../mock/scenarios.ts";
import { ApiClient } from "../src/api/client.ts";
import { Controller } from "../src/app/controller.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { commandList } from "../src/views/commands.ts";
import { editionModel, shapeDay } from "../src/views/edition.ts";
import { shapeShown } from "../src/views/shapemap.ts";
import { titleBlockModel } from "../src/views/titleblock.ts";
import { manualClock, ROOT, TOKEN } from "./helpers.ts";

const noop = () => {};
const settle = async () => {
  for (let i = 0; i < 5; i++) await new Promise<void>((resolve) => setImmediate(resolve));
};
const controllers: Controller[] = [];
afterEach(() => {
  for (const controller of controllers.splice(0)) controller.stop();
});

async function start(scenario: string) {
  const clock = manualClock(Date.UTC(2026, 11, 13, 12));
  const server = makeScenarioServer(scenario, { token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 4000, now: clock.now });
  const fetch = vi.fn(mockFetch(server));
  const api = new ApiClient({ token: TOKEN, fetch });
  const store = createStore(initialState("light"));
  const c = new Controller(api, store, { hash: () => "", push: noop, replace: noop });
  controllers.push(c);
  c.resize(800, 600, 1);
  await c.start();
  await settle();
  const urls = () => fetch.mock.calls.map((call) => String(call[0]));
  return { clock, store, c, urls };
}

describe("the pale map of the last scan", () => {
  it("shows the shape during the first scan, as a picture only", async () => {
    const { store, c, urls, clock } = await start("first-scan-shape");
    let s = store.get();
    expect(s.phase).toBe("waiting");
    expect(s.shape).not.toBeNull();
    expect(s.shape!.scanId).toBe(-1);
    expect(s.layout).toBeNull();
    expect(shapeShown(s)).toBe(true);
    expect(editionModel(s, clock.now())).toMatchObject({ number: "I", text: "last scan, 12 Dec", action: null });
    expect(s.shape!.labels.size).toBe(0);
    // The pale map fills the place of the map: no sentence that the map comes there.
    expect(titleBlockModel(s)).toMatchObject({ kind: "scanning", note: "" });
    // The names of the guided pass come: the page asks again and gets labels.
    clock.advance(1000);
    await c.poll();
    await settle();
    s = store.get();
    expect(s.shape!.labels.size).toBeGreaterThan(0);
    expect(urls().filter((u) => u.includes("/api/v1/shape")).length).toBe(2);
    expect(urls().some((u) => /\/api\/v1\/(node|children|treemap|resolve)/.test(u))).toBe(false);
    expect(s.selection).toBeNull();
    expect(s.current).toBeNull();
  });

  it("gives its place to the real map when the first tree comes", async () => {
    const { store, c, clock } = await start("first-scan-shape-short");
    expect(store.get().shape).not.toBeNull();
    clock.advance(9000);
    await c.poll();
    await settle();
    await c.poll();
    await settle();
    const s = store.get();
    expect(s.layout).not.toBeNull();
    expect(s.shape).toBeNull();
    expect(shapeShown(s)).toBe(false);
    expect(editionModel(s, clock.now())?.text).toMatch(/^scanned /);
  });

  it("is not there without a shape", async () => {
    const { store, urls } = await start("first-scan");
    const s = store.get();
    expect(s.shape).toBeNull();
    expect(shapeShown(s)).toBe(false);
    expect(editionModel(s)).toBeNull();
    expect(titleBlockModel(s)?.note).toBe("The map appears here when the scan is complete.");
    expect(urls().some((u) => u.includes("/api/v1/shape"))).toBe(false);
    expect(commandList(s, controllers[0]!, noop, store).some((cmd) => cmd.id === "forget-scan")).toBe(false);
  });

  it("goes with Forget the last scan, which only shows when a shape is saved", async () => {
    const { store, c } = await start("first-scan-shape");
    const forget = commandList(store.get(), c, noop, store).find((cmd) => cmd.id === "forget-scan");
    expect(forget?.label).toBe("Forget the last scan");
    forget!.run();
    await settle();
    const s = store.get();
    expect(s.status?.lastScanSaved).toBe(false);
    expect(s.shape).toBeNull();
    expect(commandList(s, c, noop, store).some((cmd) => cmd.id === "forget-scan")).toBe(false);
  });

  it("names the day of the last scan, with the year only when it is another year", () => {
    const now = new Date(2026, 11, 13, 12).getTime();
    expect(shapeDay(new Date(2026, 11, 12, 20).getTime(), now)).toBe("12 Dec");
    expect(shapeDay(new Date(2025, 0, 3, 9).getTime(), now)).toBe("3 Jan 2025");
  });
});
