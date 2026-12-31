import { describe, expect, it } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { hostTreeId } from "../mock/hosts.ts";
import { makeScenarioServer } from "../mock/scenarios.ts";
import { ApiClient } from "../src/api/client.ts";
import { MapReplacedError } from "../src/api/errors.ts";
import { manualClock, ROOT, TOKEN } from "./helpers.ts";

function setup(name = "ssh-sheets") {
  const clock = manualClock();
  const server = makeScenarioServer(name, { token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 1000, now: clock.now });
  const client = (tree?: string) => new ApiClient({ token: TOKEN, tree, fetch: mockFetch(server) });
  const post = (path: string) => server.handle({ method: "POST", url: `/api/v1/${path}`, headers: { "x-maior-token": TOKEN } });
  return { clock, client, local: client(), post };
}

describe("mock source maps", () => {
  it("isolates four SSH roots and the local tree even with identical scan, node and entry numbers", async () => {
    const { local, client } = setup();
    const { hosts, localRoot } = await local.sources();
    expect(localRoot).toBe(ROOT);
    expect(hosts.map((s) => [s.host, s.path])).toEqual([
      ["build-host", "~/work"], ["build-host", "~/archive"], ["nas", "/srv/media"], ["lab", "/opt/datasets"],
    ]);
    const maps = [local, ...hosts.map((s) => client(s.id))];
    const roots = [ROOT, "/home/demo/work", "/home/demo/archive", "/srv/media", "/opt/datasets"];
    const marked = ["Screen recordings", "Build outputs", "Old snapshots", "Transcodes", "Training runs"];
    for (const [i, api] of maps.entries()) {
      expect(await api.status()).toMatchObject({ rootPath: roots[i], scanId: 1, deleteEnabled: true, reviewEnabled: true });
      expect(api.mapInstance).toMatch(/^[a-f0-9]{32}$/);
      api.pinScan(1);
      const path = `${roots[i]}/${marked[i]}`;
      expect(await api.node(1)).toMatchObject({ path, deletable: true });
      expect(await api.deleteSet()).toMatchObject({ scanId: 1, revision: 2, members: [{ entry: 1, id: 1, path }] });
    }
    expect(new Set(maps.map((api) => api.mapInstance)).size).toBe(5);
    await maps[1]!.removeFromSet(1, 2);
    expect(await Promise.all(maps.map(async (api) => (await api.deleteSet()).places))).toEqual([1, 0, 1, 1, 1]);
  });

  it("checks a guard on its owning helper before a mutation and consumes it before route validation", async () => {
    const { local, client, post } = setup();
    const id = hostTreeId("build-host", "~/archive");
    const host = client(id);
    await local.status();
    await host.status();
    const remove = "set/remove?entry=1&revision=2&map_instance=";
    expect(post(remove + host.mapInstance)).toMatchObject({ status: 409, body: { error: "map_replaced" } });
    expect(post(`trees/${id}/${remove}${local.mapInstance}`)).toMatchObject({ status: 409, body: { error: "map_replaced" } });
    expect(post(remove + local.mapInstance + "&map_instance=" + local.mapInstance)).toMatchObject({ status: 400, body: { error: "bad_parameter" } });
    expect((await local.deleteSet()).places).toBe(1);
    expect((await host.deleteSet()).places).toBe(1);
    host.pinScan(1);
    expect((await host.rulePlaces({ folder: 0 })).scanId).toBe(1);
  });

  it("keeps the instance across a rescan but rejects an old edit after reopening the same root", async () => {
    const { local, client, clock } = setup();
    const id = hostTreeId("build-host", "~/work");
    const old = client(id);
    await old.status();
    const instance = old.mapInstance;
    await old.rescan();
    clock.advance(10);
    expect((await old.status()).scanId).toBe(2);
    expect(old.mapInstance).toBe(instance);
    await local.closeHost(id);
    expect(await local.openHost("build-host", "~/work")).toEqual({ id, created: true });
    const fresh = client(id);
    expect((await fresh.status()).scanId).toBe(1);
    expect(fresh.mapInstance).not.toBe(instance);
    await expect(old.removeFromSet(1, 2)).rejects.toMatchObject({ status: 409, code: "map_replaced" });
    expect(old.session.reason).toBeInstanceOf(MapReplacedError);
    expect((await fresh.deleteSet()).places).toBe(1);
  });

  it("starts a different helper on reconnect and keeps the local one", async () => {
    const { local, client, clock } = setup("ssh-dropped");
    const id = hostTreeId("build-host", "~");
    const host = client(id);
    clock.advance(700);
    await local.status();
    await host.status();
    const instance = local.mapInstance;
    clock.advance(6000);
    expect(await host.treeStatus()).toMatchObject({ wait: true, remote: { problem: "dropped" } });
    await host.reconnect();
    clock.advance(700);
    await expect(host.status()).rejects.toBeInstanceOf(MapReplacedError);
    await local.status();
    expect(local.mapInstance).toBe(instance);
  });
});
