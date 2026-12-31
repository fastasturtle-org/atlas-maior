import { afterEach, describe, expect, it, vi } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { hostTreeId } from "../mock/hosts.ts";
import { makeScenarioServer } from "../mock/scenarios.ts";
import { ApiClient } from "../src/api/client.ts";
import { Controller } from "../src/app/controller.ts";
import { canSwitchSource } from "../src/model/hosts.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { forgetToken, loadToken, sheetFromHash, type TabStorage } from "../src/state/location.ts";
import { SourceHistory } from "../src/state/source-history.ts";
import { readPosition, savePosition, sourceSession } from "../src/state/source-memory.ts";
import { createStore } from "../src/state/store.ts";
import { manualClock, ROOT, TOKEN } from "./helpers.ts";

const work = hostTreeId("build-host", "~/work");
const archive = hostTreeId("build-host", "~/archive");
const controllers: Controller[] = [];
afterEach(() => {
  for (const controller of controllers.splice(0)) controller.stop();
});

function browser() {
  const values = new Map<string, string>();
  const tab = {
    getItem: (key: string) => values.get(key) ?? null,
    setItem: (key: string, value: string) => { values.set(key, value); },
    removeItem: (key: string) => { values.delete(key); },
  };
  const url = new URL("http://localhost/?theme=dark&colour=age");
  const history = {
    state: null as unknown,
    pushState(data: unknown, _title: string, target?: string | URL | null) {
      this.state = data;
      if (target) url.href = new URL(target, url).href;
    },
    replaceState(data: unknown, title: string, target?: string | URL | null) {
      this.pushState(data, title, target);
    },
  };
  loadToken(new URL(`http://localhost/?token=${TOKEN}`), tab);
  const clock = manualClock();
  const server = makeScenarioServer("ssh-sheets", { token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 1000, now: clock.now });
  const apiFor = (tree: string | null) => new ApiClient({ token: TOKEN, tree, fetch: mockFetch(server) });
  const mount = async (storage: TabStorage = tab) => {
    controllers.at(-1)?.stop();
    const route = new SourceHistory(url, history, storage, TOKEN);
    const tree = route.tree;
    const api = apiFor(tree);
    const node = vi.spyOn(api, "node");
    const store = createStore<AppState>({ ...initialState("light"), tree, sheet: sheetFromHash(route.hash()) });
    const go = vi.fn((tree: string | null, sheet?: AppState["sheet"]) => route.open(tree, sheet));
    const controller = new Controller(api, store, route, undefined, undefined, undefined, go, storage);
    controllers.push(controller);
    controller.resize(900, 600, 1);
    await controller.start();
    await new Promise<void>((done) => setImmediate(done));
    return { api, controller, node, store, route, go, hosts: controller.hosts };
  };
  return { tab, url, values, history, mount, clock, apiFor };
}

describe("source switches", () => {
  it("restores each folder and either its last sheet or the requested sheet, with no selection", async () => {
    const { mount, url, values } = browser();
    const local = await mount();
    await local.controller.navigateTo(1);
    local.controller.select(local.store.get().children!.items[0]!.id);
    local.hosts.showSheet(null, "set");
    expect(local.go).not.toHaveBeenCalled();
    local.hosts.showSheet(work, "disk");
    expect(url.hash).toBe(`#@${work}/`);
    const first = await mount();
    expect(first.store.get()).toMatchObject({ tree: work, current: { id: 0 }, selection: null });
    await first.controller.navigateTo(1);
    first.hosts.showSheet(work, "set");
    first.hosts.showSheet(archive, "set");
    expect(url.hash).toBe(`#@${archive}/;2`);
    const second = await mount();
    expect(second.store.get()).toMatchObject({ sheet: "set", tree: archive, current: { id: 0 }, selection: null });
    expect(second.store.get().deleteSet?.members[0]?.path).toBe("/home/demo/archive/Old snapshots");
    second.hosts.back();
    const returned = await mount();
    expect(returned.store.get()).toMatchObject({ sheet: "set", tree: null, current: { path: ROOT + "/Screen recordings" }, selection: null });
    expect(url.hash).toBe("#" + ROOT + "/Screen%20recordings;2");
    returned.hosts.goTo(work);
    const again = await mount();
    expect(again.store.get()).toMatchObject({ sheet: "set", tree: work, current: { path: "/home/demo/work/Build outputs" } });
    expect(url.hash).toBe(`#@${work}/home/demo/work/Build%20outputs;2`);
    again.hosts.showSheet(null, "disk");
    const disk = await mount();
    expect(disk.store.get()).toMatchObject({ sheet: "disk", current: { id: 1 }, selection: null });
    expect(url.search).toBe("?theme=dark&colour=age");
    expect([...values.values()].join(" ")).not.toMatch(/Screen|Build|demo|Users|archive/);
  });

  it.each(["scan", "instance", "legacy", "unknown folder"])("ignores stale coordinates after a change of %s", async (change) => {
    const { tab, mount, apiFor, url, clock } = browser();
    const local = await mount();
    const host = apiFor(work);
    await host.status();
    const saved = sourceSession(tab, work);
    savePosition(saved, "disk", change === "legacy" ? null : host.mapInstance, 1, change === "unknown folder" ? 9_000_000 : 1);
    if (change === "instance") {
      await local.api.closeHost(work);
      await local.api.openHost("build-host", "~/work");
    } else if (change === "scan") {
      await host.rescan();
      clock.advance(10);
    }
    local.hosts.goTo(work);
    const target = await mount();
    expect(target.store.get().current?.id).toBe(0);
    expect(target.node.mock.calls.map(([id]) => id)).not.toContain(1);
    expect(url.hash).toBe(`#@${work}/`);
  });

  it("lets a direct link, reload and browser history choose their own folders", async () => {
    const { url, mount } = browser();
    const local = await mount();
    await local.controller.navigateTo(1);
    local.hosts.showSheet(work, "set");
    const remote = await mount();
    url.hash = "";
    expect(remote.route.pop(() => true)).toBe("reload");
    const root = await mount();
    expect(root.store.get().current?.id).toBe(0);
    url.hash = "#" + ROOT + "/Screen%20recordings";
    expect(root.route.pop(() => true)).toBe("travel");
    await root.controller.historyChanged();
    expect(root.store.get().current?.id).toBe(1);
    expect((await mount()).store.get().current?.id).toBe(1);
  });

  it("rejects foreign history entries during a write without adopting the other URL", async () => {
    const { url, mount } = browser();
    const t = await mount();
    await t.controller.navigateTo(1);
    const localHash = url.hash;
    for (const pending of [
      { pendingMarks: 1 }, { switchingRoot: true },
      { deletion: { name: "file", path: "/test", phase: "checking" as const, progress: null, message: null } },
      { status: { ...t.store.get().status!, setDeleteState: "removing" as const } },
    ]) {
      const previous = t.store.get();
      t.store.update(pending);
      expect(canSwitchSource(t.store.get())).toBe(false);
      t.hosts.showSheet(work, "disk");
      t.hosts.goTo(work);
      t.hosts.openDialog();
      expect(t.store.get().hostDialog).toBeNull();
      url.hash = `#@${work}/home/demo/work;2`;
      expect(t.route.pop(() => t.hosts.maySwitch())).toBe("stay");
      expect(url.hash).toBe(localHash);
      expect(t.go).not.toHaveBeenCalled();
      t.store.update(previous);
    }
    t.store.update({ pendingMarks: 1 });
    t.hosts.showSheet(null, "set");
    expect(t.store.get().sheet).toBe("set");
  });

  it("does not create a host or lose the page when storage is disabled", async () => {
    const { mount } = browser();
    const denied = () => { throw new Error("storage blocked"); };
    const t = await mount({ getItem: denied, setItem: denied, removeItem: denied });
    const open = vi.spyOn(t.api, "openHost");
    t.hosts.openDialog();
    await t.hosts.connect("new-host", "~");
    t.hosts.showSheet(work, "disk");
    expect(open).not.toHaveBeenCalled();
    expect(t.go).not.toHaveBeenCalled();
    expect(t.store.get().notice).toContain("session storage");
    expect(t.store.get().current?.path).toBe(ROOT);
  });

  it("forgets the closed host alone and clears the whole session on token changes and expiry", async () => {
    const { tab, mount } = browser();
    const local = await mount();
    local.hosts.showSheet(null, "set");
    local.hosts.showSheet(work, "set");
    const remote = await mount();
    await remote.hosts.close();
    expect(readPosition(sourceSession(tab, work))).toEqual({ sheet: "disk" });
    expect(readPosition(tab).sheet).toBe("set");
    for (const clear of [() => loadToken(new URL("http://localhost/?token=next"), tab), () => forgetToken(tab)]) {
      savePosition(sourceSession(tab, archive), "set", "valid", 1, 42);
      savePosition(tab, "set", "valid", 1, 2);
      clear();
      expect(readPosition(tab)).toEqual({ sheet: "disk" });
      expect(readPosition(sourceSession(tab, archive))).toEqual({ sheet: "disk" });
    }
  });
});
