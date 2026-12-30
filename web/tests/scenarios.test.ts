import { describe, expect, it } from "vitest";
import { HOSTILE_NAMES, makeScenarioServer, parseScenario, SCENARIOS } from "../mock/scenarios.ts";
import { mockFetch } from "../mock/fetch.ts";
import { manualClock, ROOT, TOKEN } from "./helpers.ts";

// Each scenario must reach the state it names, so the page can be opened in it.
function open(name: string) {
  const clock = manualClock();
  const server = makeScenarioServer(name, { token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 4000, now: clock.now });
  const call = (method: string, path: string) => server.handle({ method, url: `/api/v1/${path}`, headers: { "x-maior-token": TOKEN } });
  const status = () => call("GET", "status").body as Record<string, any>;
  return { server, clock, call, status };
}

describe("mock scenarios", () => {
  it("parse a name with +slow and refuse unknown ones", () => {
    expect(parseScenario("rescan+slow")).toEqual({ name: "rescan", slow: true, speed: 1 });
    expect(parseScenario("default")).toEqual({ name: "default", slow: false, speed: 1 });
    expect(parseScenario("first-scan-live+x4")).toEqual({ name: "first-scan-live", slow: false, speed: 4 });
    expect(parseScenario("default+x0")).toBeNull();
    expect(parseScenario("nope")).toBeNull();
    expect(parseScenario("rescan+fast")).toBeNull();
    expect(Object.values(SCENARIOS).every((s) => s.description.length > 0)).toBe(true);
  });

  it("first-map: the README uses only a generated media library in review mode", () => {
    const sample = open("first-map");
    expect(sample.status()).toMatchObject({ state: "ready", root_path: "/Media", delete_enabled: false, review_enabled: true });
    const tree = sample.server.currentTree!;
    expect(tree.root.children.map((n) => n.name)).toEqual(["Photos", "Videos", "Music", "Downloads", "Backups", "Books", "Documents", "Artwork"]);
    expect(tree.byPath.get("/Media/Photos/Coast")!.allocated).toBeGreaterThan(tree.byPath.get("/Media/Music")!.allocated);
    expect([...tree.byPath.keys()].every((path) => /^\/Media(?:\/[a-zA-Z0-9 .]+)*$/.test(path))).toBe(true);
  });

  it("default: a first scan, then a ready tree with delete on", () => {
    const s = open("default");
    expect(s.status().state).toBe("scanning");
    s.clock.advance(4000);
    expect(s.status()).toMatchObject({ state: "ready", scan_id: 1, delete_enabled: true });
  });

  it("first-scan: still scanning after a minute, with an estimate from the volume", () => {
    const s = open("first-scan");
    s.clock.advance(60_000);
    expect(s.status()).toMatchObject({ state: "scanning", scan_id: null });
    expect(s.status().scanning.expected).toEqual({ items: 47_000, source: "volume" });
  });

  it("first-scan-unknown: without an estimate", () => {
    const s = open("first-scan-unknown");
    s.clock.advance(60_000);
    expect(s.status().scanning.expected).toBeNull();
  });

  it("first-scan-short: the map is there after 9 s", () => {
    const s = open("first-scan-short");
    s.clock.advance(8000);
    expect(s.status().state).toBe("scanning");
    s.clock.advance(1000);
    expect(s.status()).toMatchObject({ state: "ready", scan_id: 1 });
  });

  it("first-scan-long-root: the root has a long path", () => {
    expect(open("first-scan-long-root").status().root_path.length).toBeGreaterThan(120);
  });

  it("rescan: a ready tree and a scan that runs with an estimate", () => {
    const s = open("rescan");
    s.clock.advance(30_000);
    const st = s.status();
    expect(st).toMatchObject({ state: "scanning", scan_id: 1 });
    expect(st.scanning.expected.source).toBe("last_scan");
  });

  it("scan-error and rescan-error", () => {
    const first = open("scan-error");
    first.clock.advance(1500);
    expect(first.status()).toMatchObject({ state: "failed", scan_id: null });
    expect(first.status().error).toContain("Permission denied");
    const again = open("rescan-error");
    again.clock.advance(3000);
    expect(again.status()).toMatchObject({ state: "ready", scan_id: 1 });
    expect(again.status().error).toContain("Permission denied");
  });

  it("scan-stopped and rescan-stopped", () => {
    const first = open("scan-stopped");
    expect(first.status()).toMatchObject({ state: "cancelled", cancelled: true, scan_id: null });
    first.clock.advance(10_000);
    expect(first.status().state).toBe("cancelled");
    const again = open("rescan-stopped");
    expect(again.status()).toMatchObject({ state: "ready", cancelled: true, scan_id: 1 });
  });

  it("delete-off: no delete and no set", () => {
    const s = open("delete-off");
    expect(s.status()).toMatchObject({ state: "ready", delete_enabled: false, set: null });
    expect(s.call("GET", "set").status).toBe(403);
  });

  const deleteSet = (s: ReturnType<typeof open>) => {
    expect(s.call("POST", `set/delete?scan=1&revision=${s.status().set.revision}`).status).toBe(202);
    s.clock.advance(1500);
    s.call("GET", "status");
    s.clock.advance(2000);
    return s.call("GET", "set/delete").body as Record<string, any>;
  };

  it("delete-partial: a set of 3 places whose delete ends with errors and a rescan", () => {
    const s = open("delete-partial");
    expect(s.status().set.places).toBe(3);
    const progress = deleteSet(s);
    expect(progress).toMatchObject({ state: "failed", errors: 7, rescan: true, problem: null });
    expect(progress.members.some((m: { state: string }) => m.state === "failed")).toBe(true);
  });

  it("delete-part: 14 places, the largest deleted in part with one cause, kept in the set; the rest gone after the rescan", () => {
    const s = open("delete-part");
    expect(s.status().set.places).toBe(14);
    deleteSet(s);
    s.clock.advance(2000);
    const progress = s.call("GET", "set/delete").body as Record<string, any>;
    expect(progress).toMatchObject({ state: "failed", errors: 202_272, rescan: true });
    const failed = progress.members.filter((m: { state: string }) => m.state === "failed");
    expect(failed).toHaveLength(1);
    expect(failed[0]).toMatchObject({ estimate: { files: 1_996_895 }, removed: { files: 1_794_633 }, errors: 202_272, causes: { permission_denied: 12, locked: 202_260, other: 0 } });
    expect(progress.causes).toEqual({ permission_denied: 12, locked: 202_260, other: 0 });
    expect(failed[0].messages).toHaveLength(20);
    expect(failed[0].messages.filter((m: string) => m.endsWith(": locked; left as it is"))).toHaveLength(15);
    expect(failed[0].messages.filter((m: string) => m.endsWith(": permission denied: its folder belongs to another user; left as it is"))).toHaveLength(5);
    const one = open("delete-part-locked");
    deleteSet(one);
    one.clock.advance(2000);
    const locked = one.call("GET", "set/delete").body as Record<string, any>;
    expect(locked.causes).toEqual({ permission_denied: 0, locked: 202_272, other: 0 });
    expect(progress.members.filter((m: { state: string }) => m.state === "removed")).toHaveLength(13);
    expect((s.call("GET", "set").body as { members: { path: string }[] }).members.map((m) => m.path)).toEqual([failed[0].path]);
  });

  it("delete-cancel: the dialog answers Cancel", () => {
    expect(deleteSet(open("delete-cancel")).state).toBe("cancelled");
  });

  it("delete-problem: the job fails as a whole and nothing is reached", () => {
    const progress = deleteSet(open("delete-problem"));
    expect(progress.state).toBe("failed");
    expect(progress.problem).toContain("out of memory");
    expect(progress.members.every((m: { state: string }) => m.state === "not_reached")).toBe(true);
    expect(progress.rescan).toBe(true);
  });

  it("delete-log-error: the delete works and says why the log failed", () => {
    const progress = deleteSet(open("delete-log-error"));
    expect(progress.state).toBe("done");
    expect(progress.log_error).toContain("deletes.log");
  });

  it("set-warnings: the set lists the places left out", () => {
    const view = open("set-warnings").call("GET", "set").body as { warnings: string[]; members: unknown[] };
    expect(view.warnings).toHaveLength(2);
    expect(view.members).toHaveLength(3);
  });

  it("rules-pending: matching after the scan and after a change, ready later", () => {
    const s = open("rules-pending");
    expect(s.status().rules.state).toBe("matching");
    expect(s.call("GET", "rules/places?scan=1")).toMatchObject({ status: 409, body: { error: "rules_pending" } });
    expect((s.call("GET", "node?id=0").body as Record<string, unknown>).rules_state).toBe("matching");
    s.clock.advance(20_000);
    expect(s.status().rules.state).toBe("ready");
    expect(s.call("GET", "rules/places?scan=1").status).toBe(200);
    s.call("POST", "rules/reload");
    expect(s.status().rules.state).toBe("matching");
  });

  it("user-rules: the local file and its descriptions are visible without marking anything", () => {
    const s = open("user-rules");
    const listing = s.call("GET", "rules").body as { groups: { id: string; source: string; file: string }[] };
    expect(listing.groups.find((g) => g.id === "mine")).toMatchObject({ source: "user", file: "mine.toml" });
    expect(listing.groups.find((g) => g.id === "macos")).toMatchObject({ source: "builtin", file: "macos.toml" });
    const places = s.call("GET", "rules/places?group=mine").body as { items: { rule: { source: string; file: string } }[] };
    expect(places.items.length).toBeGreaterThan(0);
    expect(places.items.every((i) => i.rule.source === "user" && i.rule.file === "mine.toml")).toBe(true);
    expect(s.status().set).toEqual({ revision: 1, places: 0 });
  });

  it("restart: no answer for a while, then a new build", async () => {
    const s = open("restart");
    const build = s.status().build;
    s.clock.advance(9000);
    await expect(mockFetch(s.server)("/api/v1/status", { headers: { "X-Maior-Token": TOKEN } })).rejects.toThrow(TypeError);
    s.clock.advance(5000);
    expect(s.status().build).not.toBe(build);
  });

  it("hostile-names and tiny trees", () => {
    const names = [...open("hostile-names").server.currentTree!.byPath.values()].map((n) => n.name);
    expect(HOSTILE_NAMES.some((h) => names.some((n) => n.startsWith(h)))).toBe(true);
    expect(open("tiny").server.currentTree!.count).toBeLessThan(30);
  });
});

describe("live map scenarios", () => {
  it("first-scan-live: a revision in the status, scan/map with cells at any depth, then 404 with the tree", () => {
    const s = open("first-scan-live");
    s.clock.advance(1000);
    const first = s.status().scanning.map;
    expect(first.revision).toBeGreaterThan(0);
    expect(first.final).toBe(false);
    const map = s.call("GET", "scan/map");
    expect(map.status).toBe(200);
    const body = map.body as { cells: { id: number; parent: number; size: number; group: number }[]; revision: number; total: number | null };
    expect(body.cells.length).toBeGreaterThan(0);
    const tops = body.cells.filter((c) => c.parent === 0);
    expect(tops.every((c) => c.size > 0)).toBe(true);
    // The tree of / is split down its chain: cells below the top level.
    expect(body.cells.some((c) => c.parent !== 0 && !tops.some((t) => t.id === c.parent))).toBe(true);
    expect(body.total).toBeNull();
    s.clock.advance(20_000);
    expect(s.status().scanning.map.revision).toBeGreaterThan(first.revision);
    s.clock.advance(18_000);
    expect(s.status().scanning.map.final).toBe(true);
    s.clock.advance(2000);
    expect(s.status().state).toBe("ready");
    expect(s.status().scanning).toBeNull();
    expect(s.call("GET", "scan/map").status).toBe(404);
  });

  it("first-scan-live: a stop ends the live map", () => {
    const s = open("first-scan-live");
    s.clock.advance(2000);
    s.call("POST", "scan/cancel");
    expect(s.call("GET", "scan/map").status).toBe(404);
    expect(s.status().state).toBe("cancelled");
  });

  it("rescan-live: an older tree; Rescan gives a live map over it, delete off; other scenarios have none", () => {
    const s = open("rescan-live");
    expect(s.status().state).toBe("ready");
    expect(s.status().delete_enabled).toBe(true);
    s.call("POST", "rescan");
    s.clock.advance(1000);
    expect(s.status().scan_id).not.toBeNull();
    expect(s.status().scanning.map.revision).toBeGreaterThan(0);
    expect(s.status().delete_enabled).toBe(false);
    const map = s.call("GET", "scan/map").body as { cells: { size: number; parent: number }[] };
    expect(map.cells.filter((c) => c.parent === 0).reduce((t, c) => t + c.size, 0)).toBeGreaterThan(0);
    s.clock.advance(40_000);
    expect(s.status().state).toBe("ready");
    expect(s.status().delete_enabled).toBe(true);
    expect(open("rescan").status().scanning.map).toBeNull();
    expect(open("first-scan-shape").status().scanning.map).toBeNull();
  });

  it("first-scan-live+x4 runs its scan in a quarter of the time", () => {
    const clock = manualClock();
    const server = makeScenarioServer("first-scan-live", { token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 4000, now: clock.now }, 4);
    const status = () => server.handle({ method: "GET", url: "/api/v1/status", headers: { "x-maior-token": TOKEN } }).body as Record<string, any>;
    clock.advance(10_000);
    expect(status().state).toBe("ready");
  });
});
