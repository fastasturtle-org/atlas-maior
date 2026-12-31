import { describe, expect, it } from "vitest";
import { MockSet } from "../mock/deleteset.ts";
import { layoutTreemap, squarify } from "../mock/layout.ts";
import { generateTree } from "../mock/tree.ts";
import { Kind } from "../src/api/types.ts";
import { makeServer, TOKEN } from "./helpers.ts";

// The mock stands in for the server during development, so it must keep the contract.
describe("mock treemap keeps the contract", () => {
  const tree = generateTree({ rootPath: "/Users/x", nodes: 8000, seed: 5 });
  const map = layoutTreemap(tree.root, 1400, 900, { minPx: 2, maxRects: 50000, metric: "allocated" });
  const byId = new Map(map.rects.filter((r) => r[0] >= 0).map((r) => [r[0], r]));

  it("starts with the root at depth 0 filling the box", () => {
    expect(map.rects[0]!.slice(0, 4)).toEqual([0, -1, 0, Kind.Dir]);
    expect(map.rects[0]!.slice(5, 9)).toEqual([0, 0, 1400, 900]);
  });

  it("gives each rect an age class, and a folder the class of its newest file", () => {
    for (const r of map.rects) {
      const age = r[9]!;
      expect(age >= -1 && age <= 5).toBe(true);
    }
    const root = map.rects[0]![9]!;
    expect(map.rects.every((r) => r[9]! < 0 || r[9]! >= root)).toBe(true);
  });

  it("paints each directory before its children", () => {
    const seen = new Set<number>();
    for (const r of map.rects) {
      if (r !== map.rects[0]) expect(seen.has(r[1])).toBe(true);
      if (r[0] >= 0) seen.add(r[0]);
    }
  });

  it("gives the depth of the parent plus one", () => {
    for (const r of map.rects.slice(1)) expect(r[2]).toBe(byId.get(r[1])![2] + 1);
  });

  it("gives no labels without a label threshold", () => {
    expect(map.labels).toEqual({});
  });

  it("joins small children into other blocks with id -1 and group -1", () => {
    const others = map.rects.filter((r) => r[3] === Kind.Other);
    expect(others.length).toBeGreaterThan(0);
    for (const r of others) {
      expect(r[0]).toBe(-1);
      expect(r[4]).toBe(-1);
      expect(byId.get(r[1])![3]).toBe(Kind.Dir);
    }
  });

  it("gives files their group and directories -1", () => {
    for (const r of map.rects) {
      if (r[3] === Kind.File) expect(r[4]).toBeGreaterThanOrEqual(0);
      else expect(r[4]).toBe(-1);
    }
  });

  it("keeps real blocks at least min_px on a side and rounds to one decimal", () => {
    for (const r of map.rects) {
      if (r[3] !== Kind.Other) expect(Math.min(r[7], r[8])).toBeGreaterThanOrEqual(2 - 0.05);
      for (const v of r.slice(5)) expect(Math.round(v * 10) / 10).toBe(v);
    }
  });

  it("stops at max_rects and says so", () => {
    const small = layoutTreemap(tree.root, 1400, 900, { minPx: 2, maxRects: 100, metric: "allocated" });
    expect(small.rects.length).toBe(100);
    expect(small.truncated).toBe(true);
    expect(map.truncated).toBe(false);
  });

  it("can produce 50 000 rects for the draw benchmark", () => {
    const big = generateTree({ rootPath: "/b", nodes: 200000, seed: 9, sizeSpread: 0.25 });
    const huge = layoutTreemap(big.root, 2560, 1440, { minPx: 2, maxRects: 50000, metric: "allocated" });
    expect(huge.rects.length).toBe(50000);
  });
});

describe("mock treemap with chains and labels", () => {
  const tree = generateTree({ rootPath: "/Users/x", nodes: 6000, seed: 7, chainShare: 0.3 });
  const map = layoutTreemap(tree.root, 1200, 800, {
    minPx: 3,
    maxRects: 50000,
    metric: "allocated",
    collapse: true,
    labelW: 40,
    labelH: 14,
  });
  const byId = new Map(map.rects.filter((r) => r[0] >= 0).map((r) => [r[0], r]));

  it("fills the parent box", () => {
    const eps = 0.11;
    for (const r of map.rects.slice(1)) {
      const p = byId.get(r[1])!;
      expect(r[5]).toBeGreaterThanOrEqual(p[5] - eps);
      expect(r[6]).toBeGreaterThanOrEqual(p[6] - eps);
      expect(r[5] + r[7]).toBeLessThanOrEqual(p[5] + p[7] + 2 * eps);
      expect(r[6] + r[8]).toBeLessThanOrEqual(p[6] + p[8] + 2 * eps);
    }
    const kids = map.rects.filter((r) => r[1] === 0);
    const area = kids.reduce((s, r) => s + r[7] * r[8], 0);
    expect(area).toBeGreaterThan(1200 * 800 * 0.98);
  });

  it("collapses chains of single directories and labels every member", () => {
    const tops = Object.keys(map.chains);
    expect(tops.length).toBeGreaterThan(0);
    for (const top of tops) {
      const members = map.chains[top]!;
      expect(members.length).toBeGreaterThan(0);
      expect(map.labels[top]).toBeDefined();
      for (const id of members) {
        expect(map.labels[String(id)]).toBeDefined();
        expect(byId.has(id)).toBe(false);
      }
      const kids = tree.byId.get(members[members.length - 1]!)!.children;
      expect(kids.length === 1 && kids[0]!.kind === Kind.Dir).toBe(false);
    }
  });

  it("labels every rect at least label_w by label_h and gives its value", () => {
    for (const r of map.rects) {
      if (r[0] >= 0 && r[7] >= 40 && r[8] >= 14) {
        expect(map.labels[String(r[0])]).toBeDefined();
        expect(map.values[String(r[0])]).toBe(tree.byId.get(r[0])!.allocated);
      }
    }
  });
});

describe("mock breakdown", () => {
  it("sums the files below a directory by group", async () => {
    const { server, api } = makeServer();
    server.finishScan();
    api.pinScan((await api.status()).scanId);
    const root = await api.breakdown(0);
    const total = root.groups.reduce((s, g) => s + g.allocated, 0);
    expect(root.groups.length).toBeGreaterThan(0);
    expect(total).toBeGreaterThan(0);
    for (const g of root.groups) expect(g.files).toBeGreaterThanOrEqual(0);
  });
});

describe("squarify", () => {
  it("fills the box with areas in proportion", () => {
    const boxes = squarify([6, 6, 4, 3, 2, 2, 1], { x: 0, y: 0, w: 6, h: 4 });
    const area = boxes.reduce((s, b) => s + b.w * b.h, 0);
    expect(area).toBeCloseTo(24, 6);
    expect(boxes[0]!.w * boxes[0]!.h).toBeCloseTo(6, 6);
    for (const b of boxes) {
      expect(b.x).toBeGreaterThanOrEqual(-1e-9);
      expect(b.y).toBeGreaterThanOrEqual(-1e-9);
      expect(b.x + b.w).toBeLessThanOrEqual(6 + 1e-9);
      expect(b.y + b.h).toBeLessThanOrEqual(4 + 1e-9);
    }
  });
});

describe("generateTree", () => {
  it("is deterministic and sums sizes up the tree", () => {
    const a = generateTree({ rootPath: "/r", nodes: 500, seed: 1 });
    const b = generateTree({ rootPath: "/r", nodes: 500, seed: 1 });
    expect(a.count).toBe(b.count);
    expect(a.root.allocated).toBe(b.root.allocated);
    const sum = a.root.children.reduce((s, c) => s + c.allocated, 0);
    expect(a.root.allocated).toBe(sum);
  });

  it("changes ids but not paths with an id offset", () => {
    const a = generateTree({ rootPath: "/r", nodes: 300, seed: 2 });
    const b = generateTree({ rootPath: "/r", nodes: 300, seed: 2, idOffset: 1000 });
    const child = a.root.children[0]!;
    expect(b.byPath.get(child.path)!.id).toBe(child.id + 1000);
    expect(b.root.id).toBe(0);
  });

  it("leaves out omitted paths", () => {
    const a = generateTree({ rootPath: "/r", nodes: 300, seed: 2 });
    const dir = a.root.children.find((c) => c.kind === Kind.Dir)!;
    const b = generateTree({ rootPath: "/r", nodes: 300, seed: 2, omit: [dir.path] });
    expect(b.byPath.has(dir.path)).toBe(false);
  });
});

describe("mock delete set", () => {
  it("forgets the start-up warnings at the first change, as the server does", () => {
    const set = new MockSet();
    set.warnings = ["a was not marked to delete: not a plain path"];
    set.add("/r/b");
    expect(set.warnings).toEqual([]);
  });
});

describe("mock undo and list remove of the set", () => {
  it("undoes the last 20 changes, refuses a stale revision, and has nothing to undo after that", () => {
    const set = new MockSet();
    expect(set.undo(set.revision)).toBe("nothing_to_undo");
    for (let i = 0; i < 21; i++) set.add(`/r/p${i}`);
    expect(set.undo(set.revision - 1)).toBe("stale_revision");
    for (let i = 0; i < 20; i++) expect(typeof set.undo(set.revision)).toBe("number");
    expect(set.members.map((m) => m.path)).toEqual(["/r/p0"]);
    expect(set.undo(set.revision)).toBe("nothing_to_undo");
  });

  it("puts back absorbed members and kept items with their entries; a clear of nothing is no step", () => {
    const set = new MockSet();
    set.add("/r/t/a/b");
    set.add("/r/t/c");
    set.keep("/r/t/a/b/x");
    const before = structuredClone(set.members);
    set.add("/r/t");
    expect(set.members.map((m) => m.path)).toEqual(["/r/t"]);
    set.undo(set.revision);
    expect(set.members).toEqual(before);
    set.removeEntries(set.members.map((m) => m.entry));
    set.clear();
    expect(set.undoSteps).toBe(4);
    set.undo(set.revision);
    expect(set.members).toEqual(before);
  });

  it("binds a group selection to the member count and revision, with one Undo", () => {
    const { server } = makeServer({ review: true });
    server.finishScan();
    const call = (path: string) => server.handle({ method: "POST", url: "/api/v1/" + path, headers: { "x-maior-token": TOKEN } });
    for (const name of ["d", "c", "a", "e", "b"]) server.set.add("/root/" + name);
    server.set.keep("/root/c/kept");
    const before = structuredClone(server.set.members);
    const rev = server.set.revision;
    for (const bad of ["5-00", "05-91", "5-9", "5-93", "5-Z1", "5-91&entry=1", "5-91&selection=5-91", "5-91&revision=" + rev])
      expect(call("set/remove?revision=" + rev + "&selection=" + bad).status).toBe(400);
    expect(call("set/remove?revision=" + (rev - 1) + "&selection=5-91").status).toBe(409);
    expect(call("set/remove?revision=" + rev + "&selection=4-9").status).toBe(409);
    expect(server.set.members).toEqual(before);
    expect(call("set/remove?revision=" + rev + "&selection=5-91")).toMatchObject({
      status: 200, body: { removed: 3, revision: rev + 1 },
    });
    expect(server.set.members).toEqual(before.slice(1, 3));
    expect(call("set/undo?revision=" + (rev + 1)).status).toBe(200);
    expect(server.set.members).toEqual(before);
  });

  it("answers set/remove with a list as one change, set/undo, and the rule of each member", () => {
    const { server } = makeServer({ delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } });
    server.finishScan();
    const call = (method: string, path: string) =>
      server.handle({ method, url: `/api/v1/${path}`, headers: { "x-maior-token": TOKEN } });
    const dirs = server.currentTree!.root.children.filter((c) => c.kind === Kind.Dir).slice(0, 3);
    for (const d of dirs) server.set.add(d.path);
    const revision = server.set.revision;
    const entries = server.set.members.map((m) => m.entry);
    expect(call("POST", `set/remove?entry=${entries[0]},${entries[2]},999&revision=${revision}`)).toMatchObject({
      status: 200,
      body: { removed: 2, revision: revision + 1 },
    });
    expect(server.set.members.map((m) => m.path)).toEqual([dirs[1]!.path]);
    expect(call("POST", `set/remove?entry=999&revision=${revision + 1}`)).toMatchObject({ status: 404 });
    for (const bad of ["", "1,", "0", "1, 2", "x"]) expect(call("POST", `set/remove?entry=${bad}&revision=${revision + 1}`).status).toBe(400);
    expect(call("POST", `set/undo?revision=${revision}`)).toMatchObject({ status: 409, body: { error: "stale_revision" } });
    expect(call("POST", `set/undo?revision=${revision + 1}`)).toMatchObject({ status: 200, body: { revision: revision + 2 } });
    expect(server.set.members).toHaveLength(3);
    const members = (call("GET", "set").body as { members: { rule: unknown }[] }).members;
    expect(members.every((m) => m.rule === null || typeof m.rule === "object")).toBe(true);
  });

  it("drops the undo steps after a set delete, keeps them after a cancel", () => {
    for (const answer of ["confirm", "cancel"] as const) {
      const { server, clock } = makeServer({ delete: { answer, confirmMs: 1000, removeMs: 1000 } });
      server.finishScan();
      const call = (method: string, path: string) =>
        server.handle({ method, url: `/api/v1/${path}`, headers: { "x-maior-token": TOKEN } });
      const dir = server.currentTree!.root.children.find((c) => c.kind === Kind.Dir)!;
      server.set.add(dir.path);
      const scan = (call("GET", "status").body as { scan_id: number }).scan_id;
      expect(call("POST", `set/delete?scan=${scan}`).status).toBe(400);
      expect(call("POST", `set/delete?scan=${scan}&revision=${server.set.revision}`).status).toBe(202);
      clock.advance(1000);
      call("GET", "set/delete");
      clock.advance(1000);
      call("GET", "set/delete");
      expect(server.set.undoSteps).toBe(answer === "confirm" ? 0 : 1);
    }
  });
});

describe("mock map of explicitly marked items", () => {
  const start = () => {
    const { server } = makeServer({ delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } });
    server.finishScan();
    const call = (method: string, path: string) =>
      server.handle({ method, url: `/api/v1/${path}`, headers: { "x-maior-token": TOKEN } });
    return { server, call };
  };

  it("lays out only the members and the folders on the way, and counts hidden members", () => {
    const { server, call } = start();
    const tree = server.currentTree!;
    const [a, b] = tree.root.children.filter((c) => c.kind === Kind.Dir);
    server.set.add(a!.path);
    const url = `treemap?id=${tree.root.id}&w=400&h=300&min_px=1`;
    const plain = call("GET", url);
    expect(call("GET", `${url}&set=0`).body).toEqual(plain.body);
    const body = call("GET", `${url}&set=1`).body as { rects: number[][]; set: unknown };
    const ids = new Set(body.rects.map((r) => r[0]));
    expect(ids.has(a!.id)).toBe(true);
    expect(ids.has(b!.id)).toBe(false);
    expect(body.set).toEqual({ revision: server.set.revision, hidden: 0, hidden_allocated: 0 });
    const tiny = call("GET", `treemap?id=${tree.root.id}&w=4&h=4&min_px=8&set=1`).body as { set: { hidden: number } };
    expect(tiny.set.hidden).toBe(1);
    const { server: off } = makeServer();
    off.finishScan();
    const refused = off.handle({ method: "GET", url: `/api/v1/${url}&set=1`, headers: { "x-maior-token": TOKEN } });
    expect(refused).toMatchObject({ status: 403, body: { error: "delete_off" } });
  });

  it("keeps the descriptions and sizes independent of the review list", () => {
    const { server, call } = start();
    type Page = { items: { path: string; rule: { id: string; title: string; untitled?: boolean } }[] };
    const before = call("GET", "rules/places?scan=1").body as Page;
    const first = before.items[0]!;
    server.set.add(first.path);
    expect(call("GET", "rules/places?scan=1").body).toEqual(before);
    const set = call("GET", "set").body as { members: { rule: unknown }[] };
    const { id, title, untitled } = first.rule;
    expect(set.members[0]!.rule).toStrictEqual({ id, title, ...(untitled ? { untitled } : {}) });
  });
});
