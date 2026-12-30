import { describe, expect, it } from "vitest";
import { makeScenarioServer } from "../mock/scenarios.ts";
import { manualClock, ROOT, TOKEN } from "./helpers.ts";

function ready(name = "entities") {
  const clock = manualClock();
  const server = makeScenarioServer(name, { token: TOKEN, rootPath: ROOT, nodes: 600, sizeSpread: 1, scanMs: 4000, now: clock.now });
  const call = (path: string, method = "GET") =>
    server.handle({ method, url: "/api/v1/" + path, headers: { "x-maior-token": TOKEN } });
  const get = <T>(path: string) => {
    const response = call(path);
    expect(response.status, path).toBe(200);
    return response.body as T;
  };
  return { server, call, get };
}

type Rule = { id: string; title: string; group: string; explain: string };
type Match = { id: number; path: string; name: string; allocated: number; rule: Rule; entity?: { name: string; probe: unknown } };
type Matches = { total: number; items: Match[]; folder: { id: number; path: string } };
type Group = { id: string; places: number; rules: { id: string; off: boolean; places: number }[] };
type Catalog = { groups: Group[]; revision: number };

const project = ROOT + "/work/dirtree";
const packages = project + "/node_modules";
const nested = packages + "/playwright/node_modules";

describe("descriptive rules in the mock", () => {
  it("counts every match, including nested packages, and pages by size within a group", () => {
    const { get } = ready();
    const checkout = get<Match>("resolve?path=" + encodeURIComponent(project));
    const query = "?scan=1&id=" + checkout.id;
    const view = get<Catalog>("rules" + query);
    expect(get("rules/groups" + query)).toEqual(view);
    const group = view.groups.find((g) => g.id === "developer-tools")!;
    expect(group.places).toBe(group.rules.reduce((sum, rule) => sum + rule.places, 0));
    const route = "rules/places" + query + "&group=developer-tools";
    const page = get<Matches>(route);
    expect(page.folder).toEqual({ id: checkout.id, path: project });
    expect(page.total).toBe(group.places);
    expect(page.items.map((row) => row.path)).toEqual(expect.arrayContaining([project, packages, nested]));
    expect(page.items.every((row) => row.path === project || row.path.startsWith(project + "/"))).toBe(true);
    expect(page.items.every((row) => row.rule.group === group.id)).toBe(true);
    expect(page.items.every((row, i) => !i || row.allocated <= page.items[i - 1]!.allocated)).toBe(true);
    expect(get<Matches>(route + "&offset=1&limit=2").items).toEqual(page.items.slice(1, 3));
    expect(get<Matches>("rules/places?group=unknown")).toMatchObject({ total: 0, items: [] });
    expect(Object.keys(page).sort()).toEqual(["folder", "items", "offset", "revision", "scan_id", "total"]);
    const item = page.items.find((row) => row.path === nested)!;
    expect(item.name).toBe("node_modules");
    expect(Object.keys(item).sort()).toEqual(["allocated", "dir", "files", "id", "name", "path", "rule"]);
    expect(Object.keys(item.rule).sort()).toEqual(["draft", "entity", "explain", "file", "group", "group_title", "id", "label", "probe", "source", "title"]);
    expect(item.rule.explain).toContain("Packages");
    const detail = get<{ rule: Rule; inside: unknown; places: { title: string }[] }>("node?id=" + item.id);
    expect(detail.rule).toEqual(item.rule);
    expect(detail.inside).toMatchObject({ id: page.items.find((m) => m.path === packages)!.id });
    expect(detail.places.map((p) => p.title)).toEqual(["Git checkout", "Node packages (node_modules)", "Node packages (node_modules)"]);
  });

  it("keeps the real name and the identified checkout separate", () => {
    const { get } = ready("named-places");
    const page = get<Matches>("rules/places?group=places&limit=1000");
    const bazel = page.items.find((m) => m.rule.id === "places/bazel-output")!;
    expect(bazel.name).toMatch(/^[a-f0-9]{32}$/);
    expect(bazel.entity?.name).toMatch(/^Bazel output · (main|stable)$/);
    expect(bazel.entity?.probe).toMatchObject({ kind: "line-file", state: "ready" });
    const map = get<{ rects: number[][]; place_rules: { label: string }[]; entities: Record<string, unknown> }>(
      "treemap?id=0&w=1600&h=1000&places=1&entities=1",
    );
    expect(map.rects.every((rect) => rect.length === 10)).toBe(true);
    expect(map.place_rules.length).toBeGreaterThan(0);
    for (const row of map.place_rules) {
      expect(Object.keys(row).every((key) => ["rule", "title", "untitled", "label"].includes(key))).toBe(true);
    }
    expect(map.entities[String(bazel.id)]).toMatchObject({ name: bazel.entity?.name });
    expect(Object.keys(get<object>("breakdown?id=0")).sort()).toEqual(["ages", "groups", "id", "scan_id"]);
  });

  it("changes a rule without editing marks, exclusions or the undo stack", () => {
    const { server, call, get } = ready();
    const first = get<Match>("resolve?path=" + encodeURIComponent(packages));
    server.set.add(packages);
    server.set.keep(nested);
    const previous = structuredClone(server.set.members);
    const revision = server.set.revision;
    const steps = server.set.undoSteps;
    for (const off of [1, 0]) {
      const url = "rules/rule?rule=" + encodeURIComponent(first.rule.id) + "&off=" + off;
      expect(call(url, "POST").status).toBe(200);
      const view = get<Catalog>("rules");
      const row = view.groups.flatMap((group) => group.rules).find((rule) => rule.id === first.rule.id)!;
      expect(row.off).toBe(Boolean(off));
      expect(row.places > 0).toBe(!off);
      const node = get<{ rule: Rule | null }>("node?id=" + first.id);
      expect(node.rule).toEqual(off ? null : first.rule);
      expect(server.set.members).toEqual(previous);
      expect(server.set.revision).toBe(revision);
      expect(server.set.undoSteps).toBe(steps);
    }
  });

  it.each(["delete-off", "review-only", "entities"])("rejects removed routes without changing any state in %s", (scenario) => {
    const { server, call, get } = ready(scenario);
    if (scenario === "entities") server.set.add(packages);
    const before = get("rules");
    const marks = structuredClone(server.set.members);
    const revision = server.set.revision;
    const steps = server.set.undoSteps;
    for (const route of ["all-safe", "level", "suggest", "no-suggest", "missing"]) {
      const query = "?scan=1&id=0&rule=developer-tools/build&revision=" + server.set.revision;
      expect(call("rules/" + route + query, "POST")).toMatchObject({ status: 404, body: { error: "not_found" } });
    }
    expect(call("rules/rule?rule=developer-tools/build", "POST").status).toBe(400);
    expect(call("rules/rule?rule=developer-tools/build&off=2", "POST").status).toBe(400);
    expect(call("rules/rule?rule=missing&off=1", "POST").status).toBe(404);
    for (const param of ["level=old", "offset=-1", "limit=0", "limit=1001"]) {
      expect(call("rules/places?" + param)).toMatchObject({ status: 400, body: { error: "bad_parameter" } });
    }
    expect(call("rules/places?id=9999999").status).toBe(404);
    expect(call("rules/places?scan=2")).toMatchObject({ status: 409, body: { error: "stale_scan" } });
    expect(get("rules")).toEqual(before);
    expect(server.set.members).toEqual(marks);
    expect(server.set.revision).toBe(revision);
    expect(server.set.undoSteps).toBe(steps);
  });

  it("answers consistently when no catalogue is loaded", () => {
    const { server, call, get } = ready();
    server.withRules = false;
    for (const path of ["rules", "rules/groups", "rules/places", "treemap?id=0&w=200&h=100&places=1"]) {
      expect(call(path)).toMatchObject({ status: 404, body: { error: "no_rules" } });
    }
    for (const path of ["node?id=0", "resolve?path=" + encodeURIComponent(project)]) {
      expect(get(path)).toMatchObject({ rules_state: "none", rule: null, inside: null, places: [] });
    }
  });
});
