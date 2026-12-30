import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";

describe("the focus of the map", () => {
  const css = readFileSync("src/styles/skin.css", "utf8").replace(/\/\*[\s\S]*?\*\//g, "");
  const rules = [...css.matchAll(/([^{}]+)\{([^{}]*)\}/g)].map((m) => ({ selector: m[1]!.trim(), body: m[2]! }));

  it("has no outline: a closed review gives it the focus and Down must not frame the sheet", () => {
    for (const selector of [".map:focus-visible", ".map-surface:focus-visible"]) {
      const rule = rules.find((r) => r.selector.split(/,\s*/).includes(selector));
      expect(rule?.body).toMatch(/outline:\s*none/);
    }
  });
});
