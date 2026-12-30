import { describe, expect, it } from "vitest";
import { makeScenarioServer } from "../mock/scenarios.ts";

describe("named places", () => {
  it("the mock names hash-named folders by checkout, joins a split thing and a family", () => {
    const server = makeScenarioServer("named-places", { token: "t", rootPath: "/Users/demo", nodes: 300, sizeSpread: 1, scanMs: 10 });
    const tree = server.currentTree!;
    const named = Object.values(server.rules.mapEntities(tree, [...tree.byId.keys()])) as { name: string; key: string; family?: string; places: number }[];
    const names = named.map((e) => e.name);
    expect(names).toContain("accio index · main");
    expect(names).toContain("Bazel output · stable");
    expect(names).toContain("Build output · main");
    expect(named.find((e) => e.name === "Toolbox")!.places).toBe(2);
    expect(new Set(named.filter((e) => e.family === "IntelliJ IDEA settings").map((e) => e.key)).size).toBe(3);
  });
});
