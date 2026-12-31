import { describe, expect, it, vi } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { ApiClient, TOKEN_HEADER } from "../src/api/client.ts";
import { ApiError, isNotFound, NotReadyError, StaleScanError } from "../src/api/errors.ts";
import { NodeCache } from "../src/api/nodes.ts";
import type { SetView } from "../src/api/set.ts";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import { makeServer, ROOT } from "./helpers.ts";

function recordingFetch(status: number, body: unknown) {
  const calls: { url: string; init: RequestInit }[] = [];
  const fetch = async (url: string, init: RequestInit = {}) => {
    calls.push({ url, init });
    return new Response(body === undefined ? null : JSON.stringify(body), { status });
  };
  return { calls, fetch };
}

describe("ApiClient requests", () => {
  it("rejects malformed lists before they reach a view or its cache", async () => {
    const client = (body: object) => new ApiClient({ token: "t", fetch: recordingFetch(200, body).fetch });
    await expect(client({ ages: {}, groups: [] }).breakdown(1)).rejects.toThrow();
    await expect(client({ ages: [null], groups: [] }).breakdown(1)).rejects.toThrow();
    await expect(client({ ancestors: [null] }).node(1)).rejects.toThrow();
    await expect(client({ groups: [null] }).groups()).rejects.toThrow();
  });

  it.each(["removed", "total", "messages"])("rejects broken %s while polling removal progress", async (field) => {
    const counts = { files: 1, bytes: 42 };
    const body = { state: "removing", id: 8, scan_id: 7, attempt: 9, removed: counts, total: counts, messages: [], [field]: null };
    const api = new ApiClient({ token: "t", fetch: recordingFetch(200, body).fetch });
    await expect(api.deleteProgress()).rejects.toThrow();
  });

  it("normalizes the same item facts while keeping per-route permission defaults", async () => {
    const item = { id: 8, name: "work", kind: Kind.Dir, allocated: 42, logical: 10, files: 1, not_entered: true };
    const node = { ...item, scan_id: 7, path: "/work", dirs: 0, ancestors: [] };
    const page = { scan_id: 7, id: 0, total: 1, offset: 0, items: [{ ...item, group: -1 }] };
    const api = new ApiClient({ token: "t", fetch: async (url) => Response.json(url.includes("/children?") ? page : node) });
    const detail = await api.node(8);
    const { items } = await api.children(0, 0, 1);
    const facts = { id: 8, name: "work", kind: Kind.Dir, allocated: 42, logical: 10, files: 1, created: null, modified: null, notEntered: true };
    expect(detail).toMatchObject({ ...facts, deletable: false, protected: null });
    expect(items).toEqual([{ ...facts, group: -1 }]);
  });

  it("reads common removal counters and keeps the distinct item and list results", async () => {
    const counts = { files: 2, bytes: 42 };
    const summary = {
      state: "done", attempt: 9, busy: false, scan_id: 7, removed: counts, current: null,
      errors: 0, causes: { permission_denied: 0, locked: 0, other: 0 },
      rescan: false, elapsed_ms: 123, log_error: "Log unavailable",
    };
    const item = { ...summary, id: 8, path: "/work", total: counts, messages: [], problem: null, result: { scan_id: 8, parent_id: 0 } };
    const list = {
      ...summary, total: { ...counts, places: 1 }, result: { scan_id: 8 },
      members: [{ path: "/work", state: "removed", reason: null, estimate: counts, removed: counts, errors: 0, messages: [] }],
    };
    const api = new ApiClient({ token: "t", fetch: async (url) => Response.json(url.includes("/set/delete") ? list : item) });
    const common = {
      state: "done", attempt: 9, busy: false, scanId: 7, removed: counts, current: null,
      errors: 0, causes: { denied: 0, locked: 0, other: 0 }, rescan: false,
      elapsedMs: 123, logError: "Log unavailable", problem: null,
    };
    expect(await api.deleteProgress()).toEqual({
      ...common, id: 8, path: "/work", total: counts, messages: [], result: { scanId: 8, parentId: 0 },
    });
    expect(await api.setDeleteProgress()).toEqual({
      ...common, total: list.total, members: [{ ...list.members[0], causes: null }], result: { scanId: 8 },
    });
  });

  it.each([[undefined, "two"], ["one", undefined]])("rejects a helper change from %s to %s even with the same scan ID", async (first, next) => {
    let instance = first;
    const fetch = vi.fn(async () => Response.json({
      root_path: "/r", state: "ready", map_instance: instance, scan_id: 1,
    }));
    const api = new ApiClient({ token: "t", fetch });
    await api.status();
    api.pinScan(1);
    await api.status();
    instance = next;
    await expect(api.status()).rejects.toMatchObject({ code: "map_replaced" });
    await expect(api.deleteItem(7, 42)).rejects.toMatchObject({ code: "map_replaced" });
    expect(fetch).toHaveBeenCalledTimes(3);
  });

  it("binds a map to one instance, including through SSH, without tagging local host management", async () => {
    const calls: string[] = [];
    let instance = "first";
    const api = new ApiClient({ token: "t", tree: "h-0123456789", fetch: async (url) => {
      calls.push(url);
      return Response.json(url.endsWith("/status")
        ? { root_path: "/r", state: "ready", map_instance: instance, scan_id: 1 }
        : { sources: [], revision: 3 });
    } });
    await api.status();
    api.pinScan(1);
    await api.removeFromSet([31], 2);
    expect(calls.at(-1)).toBe("/api/v1/trees/h-0123456789/set/remove?entry=31&revision=2&map_instance=first");
    await api.sources();
    expect(calls.at(-1)).toBe("/api/v1/sources");
    instance = "second";
    await expect(api.status()).rejects.toMatchObject({ code: "map_replaced" });
    expect(api.replaced).toBe(true);
    expect(api.scanId).toBeNull();
    await expect(api.removeFromSet([31], 2)).rejects.toMatchObject({ code: "map_replaced" });
    expect(calls.filter((s) => s.includes("remove"))).toHaveLength(1);
  });

  it("stops a map on a replacement response to an edit, without retrying it", async () => {
    const fetch = vi.fn(async () => Response.json({ error: "map_replaced", message: "Restarted" }, { status: 409 }));
    const api = new ApiClient({ token: "t", fetch });
    api.pinScan(4);
    await expect(api.deleteItem(7, 42)).rejects.toMatchObject({ code: "map_replaced" });
    expect(api.replaced).toBe(true);
    expect(api.session.reason).toMatchObject({ removalRefused: true });
    expect(fetch).toHaveBeenCalledOnce();
  });

  it("distinguishes a refused list deletion from a lost progress read", async () => {
    for (const submit of [true, false]) {
      const api = new ApiClient({ token: "t", fetch: async () => Response.json({ error: "map_replaced" }, { status: 409 }) });
      api.pinScan(4);
      await expect(submit ? api.deleteTheSet(4, 3, 42) : api.setDeleteProgress()).rejects.toMatchObject({ code: "map_replaced" });
      expect(api.session.reason).toMatchObject({ removalRefused: submit });
    }
  });

  it("bounds status and list reads without expiring the session", async () => {
    const clock = new AbortController();
    const timer = vi.spyOn(AbortSignal, "timeout").mockReturnValue(clock.signal);
    try {
      const api = new ApiClient({ token: "t", fetch: (_url, init) => new Promise((_resolve, reject) => {
        init?.signal?.addEventListener("abort", () => reject(init.signal!.reason), { once: true });
      }) });
      const status = api.status();
      const review = api.deleteSet(true);
      clock.abort(new DOMException("Slow read", "TimeoutError"));
      await expect(status).rejects.toMatchObject({ name: "TimeoutError" });
      await expect(review).rejects.toMatchObject({ name: "TimeoutError" });
      expect(api.session.aborted).toBe(false);
    } finally {
      timer.mockRestore();
    }
  });

  it("retires an old read even if a transport ignores cancellation and reuses an ID", async () => {
    let release!: () => void;
    const gate = new Promise<void>((ready) => { release = ready; });
    const api = new ApiClient({ token: "t", fetch: async () => {
      await gate;
      return Response.json({ scan_id: 7, id: 4, offset: 0, items: [], total: 0 });
    } });
    api.pinScan(7);
    const old = api.children(4, 0, 10);
    api.pinScan(3);
    api.pinScan(7);
    release();
    await expect(old).rejects.toMatchObject({ name: "AbortError" });
    expect(api.session.aborted).toBe(false);
    await expect(api.children(4, 0, 10)).resolves.toMatchObject({ scanId: 7, id: 4 });
  });

  it("uses one bounded request in entry order for a large group on a host", async () => {
    const { calls, fetch } = recordingFetch(200, { revision: 12 });
    const api = new ApiClient({ token: "secret", tree: "h-0123456789", fetch });
    const ids = Array.from({ length: 10_000 }, (_, i) => 20_000 + 3 * i);
    const view = { revision: 11, places: ids.length, members: [...ids].reverse().map((entry) => ({ entry })) } as SetView;
    const group = ids.filter((_, i) => i % 4 === 0 || i % 4 === 3);
    await expect(api.removeFromSet(group, 11, view)).resolves.toBe(12);
    expect(calls).toHaveLength(1);
    expect(calls[0]!.init?.method).toBe("POST");
    const url = new URL(calls[0]!.url, "http://localhost");
    expect(url.pathname).toBe("/api/v1/trees/h-0123456789/set/remove");
    expect(url.searchParams.get("selection")).toBe("10000-" + "9".repeat(2500));
    expect(url.searchParams.get("revision")).toBe("11");
    expect(url.searchParams.has("entry")).toBe(false);
    expect(url.href.length).toBeLessThan(2700);
    await expect(api.removeFromSet(group, 10, view)).rejects.toMatchObject({ code: "stale_revision" });
    await expect(api.removeFromSet([...group, 19], 11, view)).rejects.toMatchObject({ code: "stale_revision" });
    expect(calls).toHaveLength(1);
  });

  it("keeps ordinary unmarks simple and switches before long IDs exhaust the URL", async () => {
    const { calls, fetch } = recordingFetch(200, { revision: 2 });
    const api = new ApiClient({ token: "secret", fetch });
    await api.removeFromSet([5, 3], 1);
    expect(calls[0]!.url).toBe("/api/v1/set/remove?entry=5%2C3&revision=1");
    const members = Array.from({ length: 1000 }, (_, i) => ({ entry: i + 999_999 }));
    const view = { members, revision: 2, places: members.length } as SetView;
    await api.removeFromSet(members.map((m) => m.entry), 2, view);
    expect(calls[1]!.url).toContain("selection=1000-" + "f".repeat(250));
  });

  it("sends a reviewed drive folder only to the local, pinned scan", async () => {
    const { calls, fetch } = recordingFetch(200, { result: "added", revision: 12, absorbed: 0 });
    const api = new ApiClient({ token: "secret", fetch });
    api.pinScan(9);
    await api.markDriveFolder(37, 9, 11);
    expect(calls[0]!.init.method).toBe("POST");
    expect(calls[0]!.url).toBe("/api/v1/set/mark-drive-folder?id=37&scan=9&revision=11");
    api.pinScan(10);
    await expect(api.markDriveFolder(37, 9, 11)).rejects.toBeInstanceOf(StaleScanError);
    const remote = new ApiClient({ token: "secret", tree: "h-0123456789abcdef", fetch });
    remote.pinScan(9);
    await expect(remote.markDriveFolder(37, 9, 11)).rejects.toMatchObject({ code: "not_supported" });
    expect(calls).toHaveLength(1);
  });

  it("sends the token header on every call", async () => {
    const { calls, fetch } = recordingFetch(200, { groups: [] });
    const api = new ApiClient({ token: "secret", fetch });
    await api.groups();
    expect(calls[0]!.url).toBe("/api/v1/groups");
    expect((calls[0]!.init.headers as Record<string, string>)[TOKEN_HEADER]).toBe("secret");
  });

  it.each([{ error: "forbidden" }, undefined, null])("ends the client on a refused credential (%j)", async (body) => {
    const { calls, fetch } = recordingFetch(403, body);
    const api = new ApiClient({ token: "expired", fetch });
    api.pinScan(7);
    await expect(api.sshHosts()).rejects.toMatchObject({ status: 403 });
    expect(api.session.aborted).toBe(true);
    expect(api.scanId).toBeNull();
    api.pinScan(8);
    expect(api.scanId).toBeNull();
    await expect(api.status()).rejects.toMatchObject({ name: "AbortError" });
    await expect(api.rescan()).rejects.toMatchObject({ name: "AbortError" });
    expect(calls).toHaveLength(1);
  });

  it("aborts pending requests and discards a successful body that ignores cancellation", async () => {
    let release!: () => void;
    let combined: AbortSignal | undefined;
    const api = new ApiClient({
      token: "expired",
      fetch: async (url, init) => {
        if (url.endsWith("/status")) return new Response(null, { status: 403 });
        combined = init?.signal ?? undefined;
        const response = new Response();
        response.text = () => new Promise((resolve) => {
          release = () => resolve('{"items": [], "total": 0, "scan_id": 7}');
        });
        return response;
      },
    });
    const own = new AbortController();
    const pending = api.search("example", 100, own.signal);
    await expect(api.status()).rejects.toMatchObject({ status: 403 });
    expect(combined?.aborted).toBe(true);
    expect(own.signal.aborted).toBe(false);
    release();
    await expect(pending).rejects.toMatchObject({ name: "AbortError" });
  });

  it("a disabled action leaves the client and scan available", async () => {
    const { fetch } = recordingFetch(403, { error: "delete_off" });
    const api = new ApiClient({ token: "current", fetch });
    api.pinScan(7);
    await expect(api.deleteItem(3)).rejects.toMatchObject({ code: "delete_off" });
    expect(api.session.aborted).toBe(false);
    expect(api.scanId).toBe(7);
  });

  it("pins data requests to the scan but not the status", async () => {
    const { calls, fetch } = recordingFetch(200, {
      scan_id: 7,
      id: 3,
      total: 0,
      offset: 0,
      items: [],
    });
    const api = new ApiClient({ token: "t", fetch });
    api.pinScan(7);
    await api.children(3, 0, 50);
    expect(calls[0]!.url).toBe("/api/v1/children?id=3&offset=0&limit=50&scan=7");
  });

  it("sends the displayed scan and revision once through a host tree", async () => {
    const { calls, fetch } = recordingFetch(502, { error: "remote_down" });
    const api = new ApiClient({ token: "t", tree: "h-0000000000", fetch });
    api.pinScan(8);
    await expect(api.deleteTheSet(7, 42)).rejects.toMatchObject({ code: "remote_down" });
    expect(calls.map(({ url, init }) => [url, init.method])).toEqual([
      ["/api/v1/trees/h-0000000000/set/delete?scan=7&revision=42", "POST"],
    ]);
  });

  it("encodes paths for resolve", async () => {
    const { calls, fetch } = recordingFetch(200, {
      scan_id: 1,
      id: 5,
      name: "a b",
      path: "/r/a b",
      kind: 1,
      allocated: 0,
      logical: 0,
      files: 0,
      dirs: 0,
      ancestors: [],
    });
    const api = new ApiClient({ token: "t", fetch });
    await api.resolve("/r/a b&c");
    expect(calls[0]!.url).toBe("/api/v1/resolve?path=%2Fr%2Fa+b%26c");
  });

  it("rounds the treemap size and leaves out unset options", async () => {
    const { calls, fetch } = recordingFetch(200, {
      scan_id: 1,
      id: 0,
      w: 10,
      h: 10,
      truncated: false,
      rects: [[0, -1, 0, 1, -1, 0, 0, 10, 10]],
      labels: {},
    });
    const api = new ApiClient({ token: "t", fetch });
    await api.treemap({ id: 0, w: 10.4, h: 9.6 });
    expect(calls[0]!.url).toBe("/api/v1/treemap?id=0&w=10&h=10");
  });

  it("sends the chain and label options and reads chains and values", async () => {
    const { calls, fetch } = recordingFetch(200, {
      scan_id: 1,
      id: 0,
      w: 100,
      h: 50,
      truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 100, 50],
        [4, 0, 2, 1, -1, 0, 0, 100, 50],
      ],
      labels: { "4": "a", "5": "b" },
      chains: { "4": [5] },
      values: { "4": 900, "5": 900 },
    });
    const api = new ApiClient({ token: "t", fetch });
    const layout = await api.treemap({ id: 0, w: 100, h: 50, collapse: true, labelW: 40, labelH: 14 });
    expect(calls[0]!.url).toBe("/api/v1/treemap?id=0&w=100&h=50&collapse=1&label_w=40&label_h=14");
    expect(layout.chains.get(4)).toEqual([5]);
    expect(layout.values.get(5)).toBe(900);
    expect(layout.slotOf.get(5)).toBe(1);
  });

  it("asks for places and reads the places, their rules and the stamp", async () => {
    const { calls, fetch } = recordingFetch(200, {
      scan_id: 1,
      id: 0,
      w: 100,
      h: 50,
      truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 100, 50, 1],
        [4, 0, 2, 1, -1, 0, 0, 100, 50, 1],
      ],
      labels: { "4": "a", "5": "b" },
      chains: { "4": [5] },
      rules: { state: "ready", revision: 3 },
      places: { "0": 1, "4": 0, "5": 0, "6": -1, "7": 0.5, "8": "0", "9": 4, "5.0": 1, "-1": 0, bad: 0 },
      place_rules: [{ rule: "g/r", title: "R" }, { rule: "g/s", title: "S", label: "name" }],
    });
    const api = new ApiClient({ token: "t", fetch });
    const layout = await api.treemap({ id: 0, w: 100, h: 50, places: true });
    expect(calls[0]!.url).toBe("/api/v1/treemap?id=0&w=100&h=50&places=1");
    expect(layout.placesStamp).toEqual({ state: "ready", revision: 3 });
    // Only canonical node ids and valid rule indices belong in the map.
    expect([...layout.places.keys()]).toEqual([0, 4, 5]);
    expect(layout.places.get(0)).toEqual({ rule: "g/s", title: "S", label: "name" });
    expect(layout.places.get(5)).toEqual({ rule: "g/r", title: "R", label: "auto" });
    expect(layout.places.get(4)).toBe(layout.places.get(5));
  });

  it("asks for the breakdown of a folder", async () => {
    const { calls, fetch } = recordingFetch(200, { scan_id: 3, id: 8, groups: [{ group: 2, allocated: 10, logical: 9, files: 1 }] });
    const api = new ApiClient({ token: "t", fetch });
    api.pinScan(3);
    const b = await api.breakdown(8);
    expect(calls[0]!.url).toBe("/api/v1/breakdown?id=8&scan=3");
    expect(b).toEqual({ scanId: 3, id: 8, groups: [{ group: 2, allocated: 10, logical: 9, files: 1 }], ages: [] });
  });

  it("reads the bytes by age class of a breakdown", async () => {
    const ages = [
      { age: 5, allocated: 100, logical: 90, files: 2 },
      { age: -1, allocated: 4, logical: 0, files: 1 },
    ];
    const { fetch } = recordingFetch(200, { scan_id: 3, id: 8, groups: [], ages });
    const b = await new ApiClient({ token: "t", fetch }).breakdown(8);
    expect(b.ages).toEqual(ages);
  });

  it("reads the age class of each treemap rect, and -1 from a server without it", async () => {
    const body = {
      scan_id: 1,
      id: 0,
      w: 10,
      h: 10,
      truncated: false,
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 10, 10, 2],
        [5, 0, 1, 0, 3, 0, 0, 10, 10],
      ],
      labels: {},
    };
    const { fetch } = recordingFetch(200, body);
    const layout = await new ApiClient({ token: "t", fetch }).treemap({ id: 0, w: 10, h: 10 });
    expect([...layout.age]).toEqual([2, -1]);
  });

  it("maps error bodies to typed errors", async () => {
    const stale = new ApiClient({ token: "t", fetch: recordingFetch(409, { error: "stale_scan", scan_id: 9 }).fetch });
    await expect(stale.node(1)).rejects.toEqual(new StaleScanError(9));
    const busy = new ApiClient({ token: "t", fetch: recordingFetch(503, { error: "not_ready", message: "wait" }).fetch });
    await expect(busy.node(1)).rejects.toBeInstanceOf(NotReadyError);
    const storage = new ApiClient({ token: "t", fetch: recordingFetch(503, { error: "set_unavailable" }).fetch });
    await expect(storage.deleteSet()).rejects.toMatchObject({ code: "set_unavailable" });
    const missing = new ApiClient({ token: "t", fetch: recordingFetch(404, { error: "not_found" }).fetch });
    const error = await missing.node(1).catch((e: unknown) => e);
    expect(isNotFound(error)).toBe(true);
  });

  it("reads a refused inner map as none (404, 413) or as busy (503 busy)", async () => {
    const answer = async (status: number, error: string) => {
      const { fetch } = recordingFetch(status, { error, message: "" });
      return new ApiClient({ token: "t", fetch }).scanFolder(3, 10, 10);
    };
    expect(await answer(404, "not_read")).toBeNull();
    expect(await answer(413, "too_large")).toBeNull();
    expect(await answer(503, "busy")).toBe("busy");
    await expect(answer(500, "oops")).rejects.toBeInstanceOf(ApiError);
  });

  it("survives an error body that is not JSON", async () => {
    const fetch = async () => new Response("oops", { status: 500 });
    const api = new ApiClient({ token: "t", fetch });
    const error = (await api.status().catch((e: unknown) => e)) as ApiError;
    expect(error).toBeInstanceOf(ApiError);
    expect(error.status).toBe(500);
  });
});

describe("ApiClient against the mock server", () => {
  it("gets 503 before the first scan and data after it", async () => {
    const { server, api } = makeServer();
    const first = await api.status();
    expect(first.state).toBe("scanning");
    expect(first.scanId).toBeNull();
    expect(first.scanning?.files).toBeGreaterThanOrEqual(0);
    await expect(api.node(0)).rejects.toBeInstanceOf(NotReadyError);

    server.finishScan();
    const ready = await api.status();
    expect(ready.state).toBe("ready");
    expect(ready.rootPath).toBe(ROOT);
    expect(ready.ready?.files).toBeGreaterThan(0);
    api.pinScan(ready.scanId);

    const root = await api.node(0);
    expect(root).toMatchObject({ id: 0, name: ROOT, path: ROOT, kind: Kind.Dir, ancestors: [] });
    const page = await api.children(0, 0, 5);
    expect(page.items.length).toBeLessThanOrEqual(5);
    expect(page.items.map((c) => c.allocated)).toEqual([...page.items.map((c) => c.allocated)].sort((a, b) => b - a));

    const child = page.items.find((c) => c.kind === Kind.Dir)!;
    const node = await api.node(child.id);
    expect(node.ancestors).toEqual([{ id: 0, name: ROOT }]);
    expect(await api.resolve(node.path)).toEqual(node);

    const map = await api.treemap({ id: 0, w: 800, h: 600 });
    expect(map.scanId).toBe(ready.scanId);
    expect(map.count).toBeGreaterThan(1);
  });

  it("rejects a wrong token with 403", async () => {
    const { server } = makeServer();
    server.finishScan();
    const api = new ApiClient({ token: "wrong", fetch: mockFetch(server) });
    const error = (await api.status().catch((e: unknown) => e)) as ApiError;
    expect(error.status).toBe(403);
  });

  it("reports a stale scan after a rescan", async () => {
    const { server, api } = makeServer();
    server.finishScan();
    const s1 = await api.status();
    api.pinScan(s1.scanId);
    expect(await api.rescan()).toBe("started");
    expect(await api.rescan()).toBe("already_running");
    const during = await api.status();
    expect(during.state).toBe("scanning");
    expect(during.scanId).toBe(s1.scanId);
    await api.node(0);
    server.finishScan();
    const error = (await api.node(0).catch((e: unknown) => e)) as StaleScanError;
    expect(error).toBeInstanceOf(StaleScanError);
    expect(error.currentScanId).toBe((await api.status()).scanId);
  });

  it("answers 404 for unknown ids and paths, and 400 for bad parameters", async () => {
    const { server, api } = makeServer();
    server.finishScan();
    await expect(api.node(987654321)).rejects.toMatchObject({ status: 404 });
    await expect(api.resolve("/elsewhere")).rejects.toMatchObject({ status: 404 });
    await expect(api.children(0, 0, 5000)).rejects.toMatchObject({ status: 400 });
    await expect(api.treemap({ id: 0, w: 0, h: 10 })).rejects.toMatchObject({ status: 400 });
    await expect(api.treemap({ id: 0, w: 10, h: 10, maxRects: 100001 })).rejects.toMatchObject({ status: 400 });
  });

  it("reveals a node with 204", async () => {
    const onReveal = vi.fn();
    const { server, api } = makeServer({ onReveal });
    server.finishScan();
    await api.reveal(0);
    expect(onReveal).toHaveBeenCalledWith(ROOT);
  });

  it("returns a failed state when the first scan fails", async () => {
    const { server, api } = makeServer({ failingScans: [1] });
    server.finishScan();
    const status = await api.status();
    expect(status.state).toBe("failed");
    expect(status.error).toBeTruthy();
    expect(status.scanId).toBeNull();
  });
});

describe("NodeCache", () => {
  const node = (id: number, scanId = 1): NodeInfo => ({
    scanId,
    id,
    name: `n${id}`,
    path: `/n${id}`,
    kind: Kind.Dir,
    allocated: 0,
    logical: 0,
    files: 0,
    dirs: 0,
    created: null,
    modified: null,
    deletable: false,
    protected: null,
    ancestors: [],
  });

  it("loads each id once per scan", async () => {
    const load = vi.fn(async (id: number) => node(id));
    const cache = new NodeCache(load);
    cache.setScan(1);
    await cache.get(3);
    await cache.get(3);
    expect(load).toHaveBeenCalledTimes(1);
    cache.setScan(2);
    await cache.get(3);
    expect(load).toHaveBeenCalledTimes(2);
  });

  it("forgets failed loads", async () => {
    let fail = true;
    const cache = new NodeCache(async (id) => {
      if (fail) throw new Error("x");
      return node(id);
    });
    await expect(cache.get(1)).rejects.toThrow();
    fail = false;
    await expect(cache.get(1)).resolves.toMatchObject({ id: 1 });
  });

  it("takes nodes of the current scan only", async () => {
    const load = vi.fn(async (id: number) => node(id));
    const cache = new NodeCache(load);
    cache.setScan(2);
    cache.put(node(5, 1));
    cache.put(node(6, 2));
    await cache.get(5);
    expect(await cache.get(6)).toMatchObject({ id: 6, scanId: 2 });
    expect(load).toHaveBeenCalledTimes(1);
    expect(load).toHaveBeenCalledWith(5, expect.any(AbortSignal));
  });

  it("does not evict a new scan's result when a cancelled read fails late", async () => {
    const load = vi.fn((_id: number, signal: AbortSignal) => new Promise<NodeInfo>((_, reject) => {
      signal.addEventListener("abort", () => reject(new Error("cancelled")));
    }));
    const cache = new NodeCache(load);
    cache.setScan(1);
    const old = cache.get(6);
    expect(cache.get(6)).toBe(old);
    cache.setScan(2);
    cache.put(node(6, 2));
    await expect(old).rejects.toThrow("cancelled");
    expect(await cache.get(6)).toMatchObject({ id: 6, scanId: 2 });
    expect(load).toHaveBeenCalledTimes(1);
  });
});

describe("places against the mock server", () => {
  it("gives the places on the map and on the path of a node", async () => {
    const { server, api } = makeServer({ tree: { entities: true } });
    server.finishScan();
    const status = await api.status();
    const layout = await api.treemap({ id: 0, w: 1600, h: 1000, minPx: 3, collapse: true, labelW: 40, labelH: 14, places: true });
    expect(layout.placesStamp?.state).toBe("ready");
    const titles = new Set([...layout.places.values()].map((rule) => rule.title));
    expect(titles.has("Git checkout")).toBe(true);
    expect(titles.has("Bazel build output and caches")).toBe(true);
    const hash = await api.resolve(`${ROOT}/.cache/bazel/_bazel_me/3f9a0c21d8e4b7aa/external/maven`);
    expect(hash.scanId).toBe(status.scanId);
    expect(hash.rules!.places.map((p) => [p.title, p.label])).toEqual([["Bazel build output and caches", "auto"]]);
    const inner = await api.resolve(`${ROOT}/work/dirtree/node_modules/playwright/node_modules`);
    expect(inner.rules!.places.map((p) => p.title)).toEqual(["Git checkout", "Node packages (node_modules)", "Node packages (node_modules)"]);
    expect(inner.rules!.places.at(-1)!.id).toBe(inner.id);
  });

  it("gives no places without asking, and none on a server without rules", async () => {
    const { server, api } = makeServer({ tree: { entities: true } });
    server.finishScan();
    await api.status();
    const plain = await api.treemap({ id: 0, w: 400, h: 300 });
    expect(plain.placesStamp).toBeNull();
    expect(plain.places.size).toBe(0);
    server.withRules = false;
    await expect(api.treemap({ id: 0, w: 400, h: 300, places: true })).rejects.toMatchObject({ status: 404 });
  });
});
