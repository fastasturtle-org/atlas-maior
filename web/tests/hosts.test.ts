import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { hostAccepted, hostTreeId } from "../mock/hosts.ts";
import { HOST_ROOT, makeScenarioServer } from "../mock/scenarios.ts";
import { ApiClient } from "../src/api/client.ts";
import { routePath } from "../src/api/hosts.ts";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { confirmText, deleteNowHint, hostMoves, hostSheetModel, hostWaiting, pageTitle, refusalText } from "../src/model/hosts.ts";
import { initialState, type AppState, type RemoteView } from "../src/state/app-state.ts";
import { joinTreeHash, pathFromHash, sheetFromHash, splitTreeHash } from "../src/state/location.ts";
import { createStore } from "../src/state/store.ts";
import { commandList } from "../src/views/commands.ts";
import { hostChoices } from "../src/views/hostdialog.ts";
import { runAction } from "../src/views/keys.ts";
import { moreItems } from "../src/views/menu.ts";
import { deleteLine } from "../src/views/placemodel.ts";
import { reviewPhase } from "../src/views/setmodel.ts";
import { setListModel } from "../src/views/setlistmodel.ts";
import { toolbarModel } from "../src/views/toolbar.ts";
import { manualClock, ROOT, TOKEN } from "./helpers.ts";

const ID = "h-0123456789";

describe("the address of a host tree", () => {
  it("splits the tree from the folder and the sheet", () => {
    expect(splitTreeHash(`#@${ID}/`)).toEqual({ tree: ID, rest: "" });
    expect(splitTreeHash(`#@${ID}`)).toEqual({ tree: ID, rest: "" });
    expect(splitTreeHash(`#@${ID}/home/u/src`)).toEqual({ tree: ID, rest: "#/home/u/src" });
    expect(splitTreeHash(`#@${ID}/;2`)).toEqual({ tree: ID, rest: "#;2" });
    expect(splitTreeHash(`#@${ID}/home/u;2`)).toEqual({ tree: ID, rest: "#/home/u;2" });
  });

  it("keeps the old hashes of the local tree", () => {
    expect(splitTreeHash("")).toEqual({ tree: null, rest: "" });
    expect(splitTreeHash("#/Users/x/dev;2")).toEqual({ tree: null, rest: "#/Users/x/dev;2" });
  });

  it("never routes a malformed host address to this computer", async () => {
    const fetch = vi.fn();
    for (const hash of ["#@h-12/x", "#@h-0123456789abc/", "#@nope/", "#@../"]) {
      const { tree } = splitTreeHash(hash);
      expect(tree).not.toBeNull();
      const api = new ApiClient({ token: "t", tree, fetch });
      await expect(api.treeStatus()).rejects.toMatchObject({ code: "no_tree" });
      await expect(api.reconnect()).rejects.toMatchObject({ code: "no_tree" });
      api.pinScan(12);
      await expect(api.deleteItem(7)).rejects.toMatchObject({ code: "no_tree" });
      await expect(api.deleteTheSet(12, 4)).rejects.toMatchObject({ code: "no_tree" });
    }
    expect(fetch).not.toHaveBeenCalled();
    const bad = new ApiClient({ token: "t", fetch: async () => new Response('{"created":true,"id":null}') });
    await expect(bad.openHost("box", "~")).rejects.toMatchObject({ code: "remote_bad_answer" });
  });

  it("joins them again, the root of a host as #@<id>/", () => {
    expect(joinTreeHash(ID, "")).toBe(`#@${ID}/`);
    expect(joinTreeHash(ID, "#;2")).toBe(`#@${ID}/;2`);
    expect(joinTreeHash(ID, "#/home/u%20x")).toBe(`#@${ID}/home/u%20x`);
    expect(joinTreeHash(null, "#/Users/x")).toBe("#/Users/x");
    for (const rest of ["", "#;2", "#/home/u/src", "#/home/u;2"]) expect(splitTreeHash(joinTreeHash(ID, rest)).rest).toBe(rest);
    expect(sheetFromHash(`#@${ID}/home/u;2`)).toBe("set");
  });
});

describe("the routes of a host tree", () => {
  it("puts tree routes under trees/<id>/ and keeps the routes of the server", () => {
    expect(routePath("status", ID)).toBe(`trees/${ID}/status`);
    expect(routePath("set/delete", ID)).toBe(`trees/${ID}/set/delete`);
    expect(routePath("reconnect", ID)).toBe(`trees/${ID}/reconnect`);
    for (const route of ["groups", "sources", "sources/open", "sources/close", "ssh/hosts"]) expect(routePath(route, ID)).toBe(route);
    expect(routePath("status", null)).toBe("status");
  });

  it("asks only routes with the id, and the routes of the server without it", async () => {
    const urls: string[] = [];
    const fetch = async (url: string) => {
      urls.push(url);
      return new Response(JSON.stringify({ groups: [], sources: [], hosts: [] }), { status: 200 });
    };
    const api = new ApiClient({ token: "t", tree: ID, fetch });
    await api.groups();
    await api.sources();
    await api.sshHosts();
    await api.reconnect();
    await api.children(3, 0, 10).catch(() => undefined);
    api.pinScan(12);
    await api.deleteItem(7);
    await api.deleteTheSet(12, 4);
    expect(urls).toEqual([
      "/api/v1/groups",
      "/api/v1/sources",
      "/api/v1/ssh/hosts",
      `/api/v1/trees/${ID}/reconnect`,
      `/api/v1/trees/${ID}/children?id=3&offset=0&limit=10`,
      `/api/v1/trees/${ID}/delete?id=7&scan=12`,
      `/api/v1/trees/${ID}/set/delete?scan=12&revision=4`,
    ]);
  });
});

describe("refusals of Open SSH host", () => {
  it("says each in plain words", () => {
    expect(refusalText("bad_host")).toMatch(/^This is not a host name/);
    expect(refusalText("bad_parameter")).toBe("The folder must be ~, start with ~/ or start with /.");
    expect(refusalText("too_many")).toMatch(/^4 hosts are open/);
    expect(refusalText("not_supported")).toMatch(/cannot open SSH hosts/);
    expect(refusalText("internal")).toBeNull();
  });

  it("offers the names of the SSH config that fit what is typed", () => {
    const names = ["build-host", "nas", "old-builder"];
    expect(hostChoices(names, "")).toEqual(names);
    expect(hostChoices(names, "bu")).toEqual(["build-host", "old-builder"]);
    expect(hostChoices(names, "nas")).toEqual([]);
    const mixed = Object.freeze(["old-build", "Build-z", "BUILD", "build-a", "new-build"]);
    expect(hostChoices(mixed, " Build ")).toEqual(["Build-z", "build-a", "old-build", "new-build"]);
    expect(hostChoices(Array.from({ length: 20 }, (_, i) => `h${i}`), "").length).toBe(8);
  });
});

function remote(over: Partial<RemoteView>): RemoteView {
  return { host: "build-host", path: "~", state: "connecting", problem: null, message: "", localVersion: "0.4.2", ...over };
}

describe("the connection sheet", () => {
  it("shows the step while the host connects", () => {
    const connecting = hostSheetModel({ tree: ID, remote: remote({}) })!;
    expect(connecting).toMatchObject({ kind: "connecting", label: "Connecting", host: "build-host", folder: "Folder ~", step: "Connecting to build-host…", actions: ["back"] });
    expect(hostSheetModel({ tree: ID, remote: remote({ state: "installing" }) })).toMatchObject({
      kind: "installing", step: "Installing Atlas Maior on build-host…", actions: ["back"],
    });
    expect(hostSheetModel({ tree: ID, remote: remote({ state: "checking" }) })!.step).toBe("Checking Atlas Maior on build-host…");
  });

  it("shows a problem with the server's explanation and Connect again", () => {
    const client = hostSheetModel({ tree: ID, remote: remote({ state: "failed", problem: "client_missing" }) })!;
    expect(client.message).toContain("OpenSSH Client");
    expect(client.message).toContain("Optional features");
    expect(client.actions).toEqual(["reconnect", "back"]);
    const missing = hostSheetModel({
      tree: ID,
      remote: remote({ state: "failed", problem: "missing", message: "No Linux helper matches this processor." }),
    })!;
    expect(missing).toMatchObject({ kind: "failed", label: "Not installed", step: "", message: "No Linux helper matches this processor." });
    expect(missing.actions).toEqual(["reconnect", "back"]);
    const key = hostSheetModel({ tree: ID, remote: remote({ state: "failed", problem: "host_key" }) })!;
    expect(key.message).toBe("The key of build-host is not known. Connect once in a terminal: ssh build-host");
    for (const problem of ["version", "auth", "unreachable", "timeout", "dropped"] as const) {
      const model = hostSheetModel({ tree: ID, remote: remote({ state: "failed", problem }) })!;
      expect(model.label.length).toBeGreaterThan(0);
      expect(model.message).toContain("build-host");
    }
  });

  it("says when the host is not open, and is absent on a ready host and on this computer", () => {
    expect(hostSheetModel({ tree: ID, remote: remote({ host: "", path: "", state: "gone" }) })).toMatchObject({ kind: "gone", host: "This host", folder: "", actions: ["back"] });
    expect(hostSheetModel({ tree: ID, remote: remote({ state: "ready" }) })).toBeNull();
    expect(hostSheetModel({ tree: null, remote: null })).toBeNull();
  });
});

describe("the commands of hosts", () => {
  const base = initialState("light");
  const hosts = [
    { id: ID, host: "build-host", path: "~", state: "ready" as const, problem: null },
    { id: "h-aaaaaaaaaa", host: "nas", path: "/srv", state: "failed" as const, problem: "dropped" as const },
  ];
  const labels = (state: Partial<AppState>) => hostMoves({ ...base, ...state }).map((m) => m.label);

  it("has none on a server that cannot open hosts", () => {
    expect(labels({ hosts })).toEqual([]);
  });

  it("goes to each open host from this computer", () => {
    const status = { sshSources: true } as AppState["status"];
    expect(labels({ status, hosts })).toEqual(["Open SSH host…", "Go to build-host", "Go to nas"]);
    expect(hostMoves({ ...base, status, hosts })[2]).toMatchObject({ kind: "go", id: "h-aaaaaaaaaa", detail: "/srv" });
  });

  it("goes back and closes on a host", () => {
    expect(labels({ tree: ID, remote: remote({ state: "ready" }), hosts })).toEqual(["Open SSH host…", "Back to this computer", "Close build-host", "Go to nas"]);
    expect(labels({ tree: ID, remote: remote({ state: "gone", host: "" }) })).toEqual(["Back to this computer"]);
  });
});

describe("Rescan on the connection sheet", () => {
  const status = { state: "ready", deleteEnabled: false } as AppState["status"];
  const waiting = (over: Partial<RemoteView>): AppState => ({ ...initialState("light"), tree: ID, phase: "waiting", remote: remote(over), status: null });
  const ready = (): AppState => ({ ...initialState("light"), tree: ID, phase: "ready", remote: remote({ state: "ready" }), status });
  const commandIds = (state: AppState) => commandList(state, {} as never, () => undefined, createStore(state)).map((c) => c.id);
  const moreLabels = (state: AppState) => moreItems({ state, toggleTheme: () => undefined }, {} as never).map((i) => i.label);

  it("is nowhere until the host tree is ready", () => {
    for (const state of [waiting({}), waiting({ state: "installing" }), waiting({ state: "checking" }), waiting({ state: "failed", problem: "missing" }), waiting({ state: "gone", host: "" })]) {
      expect(hostWaiting(state)).toBe(true);
      expect(toolbarModel(state)).toMatchObject({ showsRescan: false, rescanButton: false, canRescan: false });
      // A status left from before the sheet does not bring it back.
      expect(toolbarModel({ ...state, status })).toMatchObject({ showsRescan: false, rescanButton: false });
      expect(commandIds({ ...state, status })).not.toContain("rescan");
      expect(moreLabels(state)).not.toContain("Rescan");
    }
  });

  it("is back with the map of the host", () => {
    expect(hostWaiting(ready())).toBe(false);
    expect(toolbarModel(ready())).toMatchObject({ showsRescan: true, rescanButton: true });
    expect(commandIds(ready())).toContain("rescan");
    expect(moreLabels(ready())[0]).toBe("Rescan");
  });

  it("the key does not ask the server for a rescan", () => {
    const state = waiting({ state: "failed", problem: "host_key" });
    let calls = 0;
    runAction("rescan", createStore(state), { rescan: async () => void calls++ } as never, () => undefined);
    expect(calls).toBe(0);
    runAction("rescan", createStore(ready()), { rescan: async () => void calls++ } as never, () => undefined);
    expect(calls).toBe(1);
  });
});

describe("delete texts on a host", () => {
  it("say that the dialog is on this computer and name the host", () => {
    expect(confirmText()).toBe("Confirm in the system dialog.");
    expect(confirmText("build-host")).toBe("Dialog on this computer, for build-host");
    expect(deleteLine({ phase: "confirming", name: "x", path: "/r/x", progress: null, message: null } as never, "build-host").before).toBe(confirmText("build-host"));
    expect(reviewPhase({ phase: "confirming", progress: null, message: null }, "/r", "nas").text).toBe(confirmText("nas"));
    expect(deleteNowHint("x", null, "⌘⌫")).toBe("Delete x forever. A system dialog asks first (⌘⌫)");
    expect(deleteNowHint("x", "build-host", "⌘⌫")).toBe("Delete x on build-host forever. A system dialog on this computer asks first (⌘⌫)");
    expect(pageTitle("demo", "build-host")).toBe("demo · build-host · Atlas Maior");
    expect(pageTitle(null, null)).toBe("Atlas Maior");
  });
});

describe("the mock hosts", () => {
  function local(name: string) {
    const clock = manualClock();
    const server = makeScenarioServer(name, { token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 4000, now: clock.now });
    const call = (method: string, path: string) => server.handle({ method, url: `/api/v1/${path}`, headers: { "x-maior-token": TOKEN } });
    return { server, clock, call };
  }

  it("checks the host and the folder, opens a host once and at most 4", () => {
    const { call } = local("ssh-local");
    expect(call("GET", "status").body).toMatchObject({ ssh_sources: true });
    expect(call("POST", "sources/open?kind=ssh&host=-oProxyCommand%3Dx").body).toMatchObject({ error: "bad_host" });
    expect(call("POST", "sources/open?kind=ssh&host=a%20b").body).toMatchObject({ error: "bad_host" });
    expect(call("POST", "sources/open?kind=ssh&host=box&path=work").body).toMatchObject({ error: "bad_parameter" });
    expect(call("POST", "sources/open?kind=local&path=/tmp").body).toMatchObject({ error: "bad_parameter" });
    const first = call("POST", "sources/open?kind=ssh&host=box&path=~/work").body as { id: string; created: boolean };
    expect(first).toEqual({ id: hostTreeId("box", "~/work"), created: true });
    expect(call("POST", "sources/open?kind=ssh&host=box&path=~/work").body).toEqual({ ...first, created: false });
    for (const h of ["a", "b", "c"]) call("POST", `sources/open?kind=ssh&host=${h}`);
    expect(call("POST", "sources/open?kind=ssh&host=e").body).toMatchObject({ error: "too_many" });
    expect((call("GET", "sources").body as { sources: unknown[] }).sources).toHaveLength(5);
    expect(hostAccepted("demo@build-host")).toBe(true);
    expect(hostAccepted("a@b@c")).toBe(false);
  });

  it("connects, checks, serves the host tree, and closes", () => {
    const { call, clock } = local("ssh-local");
    const { id } = call("POST", "sources/open?kind=ssh&host=build-host").body as { id: string };
    expect(id).toMatch(/^h-[0-9a-f]{10}$/);
    expect(call("GET", `trees/${id}/status`).body).toEqual({ remote: expect.objectContaining({ state: "connecting" }), build: "mock" });
    expect(call("GET", `trees/${id}/node?id=0`)).toMatchObject({ status: 502, body: { error: "remote_down" } });
    clock.advance(1600);
    expect(call("GET", `trees/${id}/status`).body).toMatchObject({ remote: { state: "checking" } });
    clock.advance(1500);
    expect(call("GET", `trees/${id}/status`).body).toMatchObject({ state: "scanning", root_path: HOST_ROOT, reveal_enabled: false, remote: { state: "ready" } });
    expect(call("POST", `trees/${id}/reveal?id=0`).status).toBe(501);
    expect(call("POST", `trees/${id}/reconnect`)).toMatchObject({ status: 409, body: { error: "connected" } });
    expect(call("POST", `sources/close?source=${id}`).status).toBe(204);
    expect(call("GET", `trees/${id}/status`)).toMatchObject({ status: 404, body: { error: "no_tree" } });
  });

  it("gives a problem without a setup command, and drops and connects again", () => {
    const missing = local("ssh-missing");
    const id = hostTreeId("build-host", "~");
    missing.clock.advance(700);
    expect(missing.call("GET", `trees/${id}/status`).body).toMatchObject({ remote: { state: "failed", problem: "missing", command: null } });

    const dropped = local("ssh-dropped");
    dropped.clock.advance(700);
    expect(dropped.call("GET", `trees/${id}/status`).body).toMatchObject({ remote: { state: "ready" } });
    dropped.clock.advance(6000);
    expect(dropped.call("GET", `trees/${id}/status`).body).toMatchObject({ remote: { state: "failed", problem: "dropped" } });
    expect(dropped.call("POST", `trees/${id}/reconnect`).status).toBe(202);
    expect(dropped.call("GET", `trees/${id}/status`).body).toMatchObject({ remote: { state: "connecting" } });
  });
});

describe("the page of a host tree", () => {
  beforeEach(() => vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] }));
  afterEach(() => vi.useRealTimers());

  function page(name: string, tree: string | null) {
    const clock = manualClock();
    const server = makeScenarioServer(name, { token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 4000, now: clock.now });
    const urls: string[] = [];
    const fetch = mockFetch(server);
    const api = new ApiClient({ token: TOKEN, tree, fetch: (url, init) => (urls.push(url), fetch(url, init)) });
    const store = createStore<AppState>({ ...initialState("light"), tree });
    let hash = "";
    const history: HashHistory = { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
    const went: (string | null)[] = [];
    const controller = new Controller(api, store, history, DEFAULT_TIMING, undefined, undefined, (to) => went.push(to));
    controller.resize(800, 600, 1);
    return { server, clock, store, controller, urls, went, api };
  }

  it("polls during installation and uses the remote review permissions when the map opens", async () => {
    const t = page("ssh-install", hostTreeId("build-host", "~"));
    await t.controller.start();
    t.clock.advance(500);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.pollWaitingMs);
    expect(t.store.get().remote?.state).toBe("installing");
    t.clock.advance(2100);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.pollWaitingMs);
    expect(t.store.get().remote?.state).toBe("checking");
    t.clock.advance(500);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.pollWaitingMs);
    expect(t.store.get().status).toMatchObject({ deleteEnabled: false, reviewEnabled: false });
    expect(setListModel({ ...t.store.get(), sheet: "set" }, "place").note).toContain("View only");
    expect(t.urls.some((url) => url.includes("/set"))).toBe(false);
    t.controller.stop();
  });

  it("makes no host requests on a local build without helpers", async () => {
    const t = page("ssh-no-bundle", null);
    await t.controller.start();
    expect(t.store.get().status).toMatchObject({ sshSources: false, sshBundleMissing: true });
    t.controller.showHome();
    t.controller.hosts.openDialog();
    await t.controller.hosts.connect("build-host", "~");
    await t.controller.hosts.loadSources();
    expect(t.store.get().hostDialog).toBeNull();
    expect(t.urls.filter((url) => /\/(sources|ssh|trees)\b/.test(url))).toEqual([]);
    t.controller.stop();
  });

  it.each([true, false])("ignores an accepted Connect after Cancel (created=%s)", async (created) => {
    const t = page("ssh-local", null);
    await t.controller.start();
    const id = hostTreeId("build-host", "~");
    const close = vi.spyOn(t.api, "closeHost").mockResolvedValue();
    vi.spyOn(t.api, "openHost").mockResolvedValue({ id, created });
    t.controller.hosts.openDialog();
    const pending = t.controller.hosts.connect("build-host", "~");
    t.controller.hosts.closeDialog();
    await pending;
    expect(t.went).toEqual([]);
    expect(close.mock.calls).toEqual(created ? [[id]] : []);
    t.controller.stop();
  });

  it("a late success or refusal cannot navigate or overwrite a second dialog", async () => {
    const t = page("ssh-local", null);
    await t.controller.start();
    const open = vi.spyOn(t.api, "openHost")
      .mockResolvedValueOnce({ id: hostTreeId("build-host", "~"), created: true })
      .mockRejectedValueOnce(new Error("Late error"));
    const close = vi.spyOn(t.api, "closeHost");
    t.controller.hosts.openDialog();
    for (let i = 0; i < 2; i++) {
      const request = t.controller.hosts.connect("build-host", "~");
      t.controller.hosts.closeDialog();
      t.controller.hosts.openDialog();
      await request;
      expect(t.store.get().hostDialog).toMatchObject({ error: null, busy: false });
    }
    expect(open).toHaveBeenCalledTimes(2);
    expect(close).not.toHaveBeenCalled();
    expect(t.went).toEqual([]);
    t.controller.stop();
  });

  it("shows the sheet until the host is ready, then its map, asking only routes of the tree", async () => {
    const id = hostTreeId("build-host", "~");
    const t = page("ssh-connect-fast", id);
    await t.controller.start();
    expect(t.store.get()).toMatchObject({ phase: "waiting", status: null, remote: { state: "connecting", host: "build-host" } });
    t.clock.advance(1300);
    await t.controller.poll();
    expect(t.store.get().phase).toBe("ready");
    expect(t.store.get().current?.path).toBe(HOST_ROOT);
    expect(t.store.get().remote?.state).toBe("ready");
    const tree = t.urls.filter((u) => !u.startsWith("/api/v1/groups") && !u.startsWith("/api/v1/sources"));
    expect(tree.length).toBeGreaterThan(2);
    expect(tree.every((u) => u.startsWith(`/api/v1/trees/${id}/`))).toBe(true);
    expect(tree.some((u) => u.startsWith(`/api/v1/trees/${id}/treemap`))).toBe(true);
    t.controller.stop();
  });

  it("loads the page again when a shown host drops", async () => {
    const id = hostTreeId("build-host", "~");
    const t = page("ssh-dropped", id);
    t.clock.advance(700);
    await t.controller.start();
    expect(t.store.get().phase).toBe("ready");
    t.clock.advance(6000);
    await t.controller.poll();
    expect(t.went).toEqual([id]);
  });

  it("posts reconnect and shows the first step at once", async () => {
    const id = hostTreeId("build-host", "~");
    const t = page("ssh-host-key", id);
    t.clock.advance(700);
    await t.controller.start();
    expect(t.store.get().remote).toMatchObject({ state: "failed", problem: "host_key" });
    await t.controller.hosts.reconnect();
    expect(t.urls).toContain(`/api/v1/trees/${id}/reconnect`);
    expect(t.store.get().remote?.state).toBe("connecting");
    t.controller.stop();
  });

  it("accepts only the newest source list and keeps references stable on identical refreshes", async () => {
    const t = page("ssh-local", null);
    await t.controller.start();
    const host = { id: ID, host: "box", path: "~/work", state: "ready" as const, problem: null };
    let resolve!: (value: Awaited<ReturnType<ApiClient["sources"]>>) => void;
    vi.spyOn(t.api, "sources").mockImplementationOnce(() => new Promise((done) => { resolve = done; }))
      .mockResolvedValue({ localRoot: ROOT, hosts: [host] });
    const slow = t.controller.hosts.loadSources();
    await t.controller.hosts.loadSources();
    const latest = t.store.get().hosts;
    expect(latest).toEqual([host]);
    resolve({ localRoot: "/older", hosts: [] });
    await slow;
    await t.controller.hosts.loadSources();
    expect(t.store.get().localRoot).toBe(ROOT);
    expect(t.store.get().hosts).toBe(latest);
    t.controller.stop();
  });

  it("keeps sheet targets in place if a host was reopened between two snapshots", async () => {
    const t = page("ssh-sheets", null);
    await t.controller.start();
    await t.controller.hosts.loadSources();
    const before = t.store.get().hosts;
    const first = before[0]!;
    await t.api.closeHost(first.id);
    await t.api.openHost(first.host, first.path);
    expect((await t.api.sources()).hosts.at(-1)?.id).toBe(first.id);
    await t.controller.hosts.loadSources();
    expect(t.store.get().hosts).toBe(before);
    await t.api.closeHost(first.id);
    await t.controller.hosts.loadSources();
    expect(t.store.get().hosts).toEqual(before.slice(1));
    t.controller.stop();
  });

  it("keeps all other sources available when a bookmarked host is gone", async () => {
    const t = page("ssh-sheets", "h-0000000000");
    await t.controller.start();
    await t.controller.hosts.loadSources();
    expect(t.store.get()).toMatchObject({ remote: { state: "gone" }, localRoot: ROOT });
    expect(t.store.get().hosts).toHaveLength(4);
    expect(t.urls.filter((url) => url.includes("/trees/")).every((url) => url.endsWith("/h-0000000000/status"))).toBe(true);
    t.controller.stop();
  });

  it("checks again before leaving on a late Connect or Close reply", async () => {
    const t = page("ssh-local", null);
    await t.controller.start();
    const close = vi.spyOn(t.api, "closeHost");
    t.controller.hosts.openDialog();
    const connect = t.controller.hosts.connect("build-host", "~/work");
    t.store.update({ pendingMarks: 1 });
    await connect;
    expect(close).toHaveBeenCalledOnce();
    expect(t.went).toEqual([]);
    t.controller.stop();

    const h = page("ssh-connect", hostTreeId("build-host", "~"));
    await h.controller.start();
    const closing = h.controller.hosts.close();
    h.store.update({ setDeletion: { phase: "checking", progress: null, message: null } });
    await closing;
    expect(h.went).toEqual([]);
    h.controller.stop();
  });

  it("says when the host is not open", async () => {
    const t = page("ssh-local", "h-0000000000");
    await t.controller.start();
    expect(t.store.get()).toMatchObject({ phase: "waiting", remote: { state: "gone" } });
    t.controller.stop();
  });

  it("connects from the dialog, keeps a refusal in it, and closes the host", async () => {
    const t = page("ssh-local", null);
    t.server.finishScan();
    await t.controller.start();
    expect(t.store.get().status?.sshSources).toBe(true);
    t.controller.hosts.openDialog();
    await vi.waitFor(() => expect(t.store.get().hostDialog?.names).toEqual(["build-host", "nas"]));
    await t.controller.hosts.connect("-x", "~");
    expect(t.store.get().hostDialog).toMatchObject({ busy: false, error: refusalText("bad_host") });
    await t.controller.hosts.connect("build-host", "");
    expect(t.urls).toContain(`/api/v1/sources/open?kind=ssh&host=build-host&path=%7E&map_instance=${t.api.mapInstance}`);
    expect(t.went).toEqual([hostTreeId("build-host", "~")]);
    await t.controller.hosts.loadSources();
    expect(t.store.get().hosts.map((h) => h.host)).toEqual(["build-host"]);
    t.controller.stop();

    const host = page("ssh-connect", hostTreeId("build-host", "~"));
    await host.controller.start();
    await host.controller.hosts.close();
    expect(host.urls).toContain(`/api/v1/sources/close?source=${hostTreeId("build-host", "~")}`);
    expect(host.went).toEqual([null]);
    host.controller.stop();
  });
});
