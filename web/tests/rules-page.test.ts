import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { commandList } from "../src/views/commands.ts";
import { makeServer } from "./helpers.ts";

const flush = () => new Promise<void>((resolve) => setImmediate(resolve));
const settle = async () => {
  for (let i = 0; i < 30; i++) await flush();
};

describe("rules in the page", () => {
  let controllers: Controller[] = [];
  beforeEach(() => {
    vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
    controllers = [];
  });
  afterEach(() => {
    for (const c of controllers) c.stop();
    vi.useRealTimers();
  });

  async function ready(withDelete: boolean) {
    const { server, api } = makeServer(withDelete ? { delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } } : {});
    const store = createStore(initialState("light"));
    let hash = "";
    const history: HashHistory = { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
    const controller = new Controller(api, store, history, DEFAULT_TIMING, async () => {});
    controllers.push(controller);
    controller.resize(800, 600, 1);
    await controller.start();
    server.finishScan();
    await controller.poll();
    await settle();
    return { server, store, controller, api };
  }

  it("loads the rules, opens the list of places and goes to a place", async () => {
    const t = await ready(true);
    const rules = t.store.get().rules!;
    expect(rules.current).toBe(true);
    t.controller.rules.openMatches();
    await settle();
    const state = t.store.get();
    expect(state.matchesOpen).toBe(true);
    expect(state.matchSections.length).toBeGreaterThan(0);
    const place = state.matchSections.find((s) => s.items.length > 0)!.items[0]!;
    await t.controller.rules.goTo(place);
    await settle();
    expect(t.store.get().matchesOpen).toBe(false);
    expect(t.store.get().selection).toBe(place.id);
  });

  it.each([true, false])("recognition never requests a mark, with deletion %s", async (enabled) => {
    const t = await ready(enabled);
    const add = vi.spyOn(t.api, "addToSet");
    const labels = commandList(t.store.get(), t.controller, () => {}, t.store).map((c) => c.label);
    expect(labels).toContain("Show recognized items");
    expect(labels).toContain("Reload rules");
    expect(labels.join(" ")).not.toMatch(/all safe|safe items|can be freed/i);
    t.controller.rules.openMatches();
    await settle();
    expect(t.store.get().matchSections.length).toBeGreaterThan(0);
    await t.controller.rules.reload();
    await settle();
    expect(t.store.get().sheet).toBe("disk");
    expect(t.server.set.members).toEqual([]);
    expect(add).not.toHaveBeenCalled();
  });

  it("scopes matches to the displayed folder without changing the existing list", async () => {
    const t = await ready(true);
    const picks = (await t.api.rulePlaces({ folder: 0, limit: 1000 })).items;
    const root = t.server.currentTree!.root;
    const folder = root.children.find((f) => picks.some((p) => p.path.startsWith(f.path + "/")))!;
    const other = root.children.find((n) => n.id !== folder.id)!;
    await t.controller.set.toggle(other.id);
    await t.controller.navigateTo(folder.id);
    await settle();
    t.controller.rules.openMatches();
    await settle();
    expect(t.store.get().rules!.folder?.path).toBe(folder.path);
    const listed = t.store.get().matchSections.flatMap((s) => s.items);
    expect(listed.length).toBeGreaterThan(0);
    expect(listed.every((p) => p.path === folder.path || p.path.startsWith(folder.path + "/"))).toBe(true);
    t.controller.rules.closeMatches();
    await t.controller.rules.reload();
    await settle();
    expect(t.server.set.members.map((m) => m.path)).toEqual([other.path]);
  });

  it("does not revive a delayed catalogue when a newer revision has loaded for the same folder", async () => {
    const t = await ready(false);
    t.controller.rules.openMatches();
    await settle();
    const old = t.store.get().matchSections[0]!.items[0]!;
    const rules = t.api.rules.bind(t.api);
    let release!: () => void;
    const wait = new Promise<void>((done) => { release = done; });
    vi.spyOn(t.api, "rules").mockImplementationOnce(async (folder) => {
      const first = await rules(folder);
      await wait;
      return first;
    });
    await t.api.reloadRules();
    await t.controller.poll();
    await settle();
    expect(t.store.get().matchSections).toEqual([]);
    await t.controller.rules.goTo(old);
    expect(t.store.get().matchesOpen).toBe(true);
    expect(t.store.get().selection).toBeNull();

    const latest = await t.api.reloadRules();
    await t.controller.poll();
    await settle();
    expect(t.store.get().rules?.revision).toBe(latest);
    const fresh = t.store.get().matchSections;
    expect(fresh[0]!.items.length).toBeGreaterThan(0);
    release();
    await settle();
    expect(t.store.get().matchSections).toBe(fresh);
    await t.controller.rules.goTo(old);
    expect(t.store.get().matchesOpen).toBe(true);
  });

  it("ignores an old page after a rescan even when the displayed folder id repeats", async () => {
    const t = await ready(false);
    const places = t.api.rulePlaces.bind(t.api);
    const first = await places({ folder: 0 });
    let release!: () => void;
    const wait = new Promise<void>((done) => { release = done; });
    vi.spyOn(t.api, "rulePlaces").mockImplementationOnce(async () => { await wait; return first; });
    t.controller.rules.openMatches();
    await settle();
    await t.api.rescan();
    t.server.finishScan();
    await t.controller.poll();
    await settle();
    const current = t.store.get();
    expect(current.rules?.folder?.id).toBe(first.folder.id);
    expect(current.rules?.scanId).not.toBe(first.scanId);
    expect(current.matchSections.flatMap((s) => s.items).length).toBeGreaterThan(0);
    release();
    await settle();
    expect(t.store.get().matchSections).toBe(current.matchSections);
  });

  it("does not navigate to a reused item id at a different path", async () => {
    const t = await ready(false);
    const place = (await t.api.rulePlaces({ folder: 0 })).items[0]!;
    await t.controller.goToPlace(place.id, place.path + "-moved");
    expect(t.store.get().selection).toBeNull();
    expect(t.store.get().current?.id).toBe(0);
  });

  it("discards a delayed result after the overlay closes", async () => {
    const t = await ready(false);
    t.controller.rules.openMatches();
    t.controller.rules.closeMatches();
    await settle();
    expect(t.store.get().matchesOpen).toBe(false);
    expect(t.store.get().matchSections).toEqual([]);
  });

  it("switches a rule off and fetches the rules again", async () => {
    const t = await ready(false);
    const before = t.store.get().rules!.revision;
    await t.controller.rules.setOff("macos/app-cache", true);
    await settle();
    expect(t.server.rules.off.has("macos/app-cache")).toBe(true);
    const after = t.store.get().rules!;
    expect(after.revision).toBeGreaterThan(before);
    expect(after.groups.find((g) => g.id === "macos")!.rules.find((r) => r.id === "macos/app-cache")!.off).toBe(true);
  });
});
