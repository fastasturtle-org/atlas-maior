import { describe, expect, it } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { hostTreeId } from "../mock/hosts.ts";
import { makeScenarioServer } from "../mock/scenarios.ts";
import { generateTree } from "../mock/tree.ts";
import { ApiClient } from "../src/api/client.ts";
import { makeServer, manualClock, ROOT, TOKEN } from "./helpers.ts";

const work = "/home/demo/work";

async function openHost() {
  const clock = manualClock();
  const server = makeScenarioServer("ssh-mount", {
    token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 4000, now: clock.now,
  });
  const tree = hostTreeId("build-host", "/");
  const fetch = mockFetch(server);
  const local = new ApiClient({ token: TOKEN, fetch });
  const host = new ApiClient({ token: TOKEN, tree, fetch });
  const call = (path: string, method = "POST") => server.handle({
    method, url: `/api/v1/trees/${tree}/${path}`, headers: { "x-maior-token": TOKEN },
  });
  const before = await host.status();
  host.pinScan(before.scanId);
  const mount = before.ready!.notEntered!.items.find((m) => m.path === work)!;
  const start = () => call(`scan/mount?scan=${before.scanId}&id=${mount.id}`);
  return { host, local, clock, call, before, mount, start };
}

describe("scan a skipped mount in the mock", () => {
  it("publishes the new branch only on the chosen host and keeps it across a rescan", async () => {
    const { host, local, before, mount, start, clock, call } = await openHost();
    const localStatus = await local.status();
    const localMarks = await local.deleteSet();
    expect(localStatus.scanId).toBe(before.scanId);
    expect(localStatus.ready!.notEntered!.items).toEqual([{ id: mount.id, path: ROOT + "/Backup" }]);
    expect(call(`scan/mount?scan=${before.scanId}&id=${mount.id}&map_instance=${local.mapInstance}`))
      .toMatchObject({ status: 409, body: { error: "map_replaced" } });
    const marks = await host.deleteSet();
    expect(marks.members).toMatchObject([{ path: "/home/demo/archive" }]);
    expect(start()).toEqual({ status: 202, body: { started: true } });
    clock.advance(1250);
    expect(call("status", "GET").body).toMatchObject({
      state: "scanning", scan_id: before.scanId, delete_enabled: false, review_enabled: false,
      scanning: { mount, expected: null, map: null },
    });
    const running = await host.status();
    expect(running.ready).toEqual(before.ready);
    expect(await host.node(mount.id)).toMatchObject({ path: work, allocated: 0, notEntered: true });
    expect(start()).toMatchObject({ status: 409, body: { error: "scan_running" } });
    expect(await host.rescan()).toBe("already_running");
    await expect(host.clearSet(marks.revision)).rejects.toMatchObject({ code: "scan_running" });
    await expect(host.deleteItem(marks.members[0].id!)).rejects.toMatchObject({ code: "scan_running" });
    expect(await local.status()).toEqual(localStatus);

    clock.advance(1250);
    const after = await host.status();
    expect(after).toMatchObject({ state: "ready", rootPath: "/", deleteEnabled: true, ready: { errors: 1 } });
    expect(after.scanId).not.toBe(before.scanId);
    expect(start()).toMatchObject({ status: 409, body: { error: "stale_scan", scan_id: after.scanId } });
    host.pinScan(after.scanId);
    await expect(host.scanMount(mount.id)).rejects.toMatchObject({ code: "not_found" });
    const added = await host.resolve(work);
    expect(added.files).toBeGreaterThan(0);
    expect(added.notEntered).toBeFalsy();
    expect(after.ready!.allocated).toBe(before.ready!.allocated + added.allocated);
    expect(after.ready!.files).toBe(before.ready!.files + added.files);
    expect(running.scanning!.allocated).toBe(Math.round(added.allocated / 2));
    expect(after.ready!.crossedMounts).toEqual([{ path: work, allocated: added.allocated }]);
    expect(after.ready!.notEntered!.items.map((m) => m.path)).toEqual(["/dev", "/proc"]);
    expect(await host.deleteSet()).toMatchObject({ revision: marks.revision, members: [{ path: marks.members[0].path }] });
    await expect(host.scanMount(added.id)).rejects.toMatchObject({ code: "not_mount" });
    const child = await host.resolve(work + "/projects/notes.txt");
    expect(child.deletable).toBe(false);
    await expect(host.deleteItem(child.id)).rejects.toMatchObject({ code: "protected" });
    await expect(host.addToSet(added.id, marks.revision)).rejects.toMatchObject({ code: "protected" });

    expect(await host.rescan()).toBe("started");
    clock.advance(2500);
    const again = await host.status();
    expect(again.scanId).not.toBe(after.scanId);
    expect(again.ready!.allocated).toBe(after.ready!.allocated);
    expect(again.ready!.crossedMounts).toEqual(after.ready!.crossedMounts);
    expect(await local.status()).toEqual(localStatus);
    expect(await local.deleteSet()).toEqual(localMarks);
  });

  it("stops without changing the map, the marks or the next full scan", async () => {
    const { host, before, mount, clock } = await openHost();
    const marks = await host.deleteSet();
    await host.scanMount(mount.id);
    clock.advance(1500);
    expect(await host.cancelScan()).toBe(true);
    clock.advance(3000);
    expect(await host.status()).toMatchObject({ state: "ready", scanId: before.scanId, cancelled: true, ready: before.ready });
    expect(await host.deleteSet()).toEqual(marks);
    expect(await host.rescan()).toBe("started");
    clock.advance(2500);
    const next = await host.status();
    expect(next.ready!.crossedMounts).toBeUndefined();
    expect(next.ready!.notEntered!.items.map((m) => m.path)).toContain(work);
  });

  it("retains prior additions and drops a mount that disappears before rescan", async () => {
    const { server, api } = makeServer({
      makeTree: (n) => generateTree({ rootPath: ROOT, nodes: 100, seed: 3, notEntered: n < 4 ? ["work", "media"] : ["work"] }),
    });
    server.finishScan();
    for (const name of ["work", "media"]) {
      const current = await api.status();
      api.pinScan(current.scanId);
      await api.scanMount((await api.resolve(ROOT + "/" + name)).id);
      server.finishScan();
    }
    const before = await api.status();
    expect(before.ready!.crossedMounts!.map(m => m.path)).toEqual([ROOT + "/work", ROOT + "/media"]);
    await api.rescan();
    server.finishScan();
    const after = await api.status();
    expect(after.ready!.crossedMounts).toEqual([before.ready!.crossedMounts![0]]);
    expect(after.ready!.allocated).toBe(before.ready!.allocated - before.ready!.crossedMounts![1].allocated);
  });

  it("keeps the previous scan on a failed read and allows a retry", async () => {
    const { server, api } = makeServer({
      tree: { notEntered: ["work"] }, failingScans: [2],
      shape: { agoMs: 2000, namesMs: 10 }, firstEstimate: 1000,
    });
    await expect(api.scanMount(1)).rejects.toMatchObject({ code: "not_ready" });
    server.finishScan();
    const before = await api.status();
    api.pinScan(before.scanId);
    const { id } = before.ready!.notEntered!.items[0];
    await api.scanMount(id);
    server.finishScan();
    expect(await api.status()).toMatchObject({
      state: "failed", error: expect.stringContaining("Permission denied"),
      scanId: before.scanId, ready: before.ready, lastScanSaved: true,
    });
    await api.scanMount(id);
    expect((await api.status()).scanning!.expected).toBeNull();
    server.finishScan();
    expect(await api.status()).toMatchObject({
      state: "ready", error: null, ready: { notEntered: { count: 0 } }, lastScanSaved: false,
    });
  });

  it("rejects malformed, protected, ordinary and busy targets before starting a scan", async () => {
    const { host, before, call, start, mount } = await openHost();
    const target = `scan/mount?scan=1&id=${mount.id}`;
    expect(call(target, "GET")).toMatchObject({ status: 405 });
    for (const path of ["scan/mount", "scan/mount?id=1", "scan/mount?scan=x&id=2", "scan/mount?scan=1&id=-1",
      "scan/mount?scan=-0&id=2", "scan/mount?scan=1&id=4294967295", "scan/mount?scan=18446744073709551616&id=2",
      target + "&path=/tmp", target + "&id=1", target + "&scan=1"]) {
      expect(call(path)).toMatchObject({ status: 400, body: { error: "bad_parameter" } });
    }
    expect(call("scan/mount?scan=18446744073709551615&id=2")).toMatchObject({ status: 409, body: { error: "stale_scan" } });
    for (const { id, path } of before.ready!.notEntered!.items) {
      if (path !== work) await expect(host.scanMount(id)).rejects.toMatchObject({ code: "protected_mount" });
    }
    await expect(host.scanMount(0)).rejects.toMatchObject({ code: "not_mount" });
    await host.deleteItem((await host.resolve("/home/demo/archive")).id);
    expect(start()).toMatchObject({ status: 409, body: { error: "delete_running" } });
    expect((await host.status()).ready).toEqual(before.ready);
  });

  it("does not offer mount scans on Windows", async () => {
    const { server, api } = makeServer({ system: "Windows", tree: { notEntered: ["work"] } });
    server.finishScan();
    const windows = await api.status();
    api.pinScan(windows.scanId);
    await expect(api.scanMount(windows.ready!.notEntered!.items[0].id)).rejects.toMatchObject({ code: "not_supported" });
  });
});
