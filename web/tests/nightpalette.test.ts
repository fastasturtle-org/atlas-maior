import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { contrast, oklabDistance, oklchToHex } from "../src/colors/oklch.ts";
import { createPalette, hexAlpha, mixHex } from "../src/colors/palette.ts";
import { SET_VEIL_ALPHA } from "../src/render/canvas2d.ts";
import { colouring } from "../src/render/plan.ts";
import { TONES_PER_WASH, WASH_COUNT } from "../src/model/regions.ts";

/** The inputs of a look as tokens.css sets them: the root block, and the night block over it. */
function tokenInputs(scheme: "light" | "dark"): Record<string, number> {
  const css = readFileSync("src/styles/tokens.css", "utf8");
  const block = (head: string) => {
    const at = css.indexOf(head);
    return at < 0 ? "" : css.slice(at, css.indexOf("}", at));
  };
  const values: Record<string, number> = {};
  for (const text of [block(":root {"), scheme === "dark" ? block(':root[data-scheme="dark"] {') : ""]) {
    for (const m of text.matchAll(/--in-([a-z-]+):\s*([\d.]+)/g)) values[m[1]!] = Number(m[2]);
  }
  return values;
}

/** The chrome colours as tokens.css derives them: paper, the desk of the rail, ink and its steps, the overprint. */
function chrome(scheme: "light" | "dark") {
  const v = tokenInputs(scheme);
  const paper = { l: v["paper-l"]!, c: v["paper-c"]!, h: v["paper-h"]! };
  const ink = oklchToHex({ l: v["ink-l"]!, c: v["ink-c"]!, h: v["ink-h"]! });
  const page = oklchToHex(paper);
  const desk = oklchToHex({ l: paper.l - v["desk-dl"]!, c: paper.c * 1.4, h: paper.h });
  const on = (ground: string, alpha: number) => mixHex(ground, ink, alpha * (v.contrast ?? 1));
  return { page, desk, ink, on, overprint: oklchToHex({ l: v["overprint-l"]!, c: v["overprint-c"]!, h: v["overprint-h"]! }) };
}

describe("the colours of the new parts on both sheets", () => {
  for (const scheme of ["light", "dark"] as const) {
    it(`keeps the words of the rail, the column and the list readable (${scheme})`, () => {
      const c = chrome(scheme);
      // Secondary text (0.74): the quiet tab at night, the reason and the folders of the set list, the note of an empty set.
      for (const ground of [c.page, c.desk]) expect(contrast(c.on(ground, 0.74), ground)).toBeGreaterThanOrEqual(4.5);
      // Quiet text (0.6): the quiet tab by day, "empty" and "off".
      for (const ground of [c.page, c.desk]) expect(contrast(c.on(ground, 0.6), ground)).toBeGreaterThanOrEqual(3);
      // The red of the one delete button and of the selection.
      expect(contrast(c.overprint, c.page)).toBeGreaterThanOrEqual(4.5);
      // The border of a quiet tab and of the switches stays in sight on the desk.
      expect(contrast(c.on(c.desk, 0.38), c.desk)).toBeGreaterThanOrEqual(2);
    });

    for (const mode of ["place", "age"] as const) {
      const palette = createPalette(scheme);
      const colours = colouring(palette, mode);
      const fills = Array.from({ length: colours.count }, (_, i) => colours.ink(i).fill);
      const { paper, inkHex, setHatch } = palette.map;
      const dark = scheme === "dark";

      it(`moves every veiled fill toward paper on sheet II (${scheme}, ${mode})`, () => {
        for (const [i, fill] of fills.entries()) {
          const veiled = mixHex(fill, paper, SET_VEIL_ALPHA);
          expect(oklabDistance(veiled, paper), fill).toBeLessThan(0.35 * oklabDistance(fill, paper));
          // The small regions and background already use a paler tint than the six main washes.
          const main = i < WASH_COUNT * TONES_PER_WASH && i % TONES_PER_WASH === 0;
          if (mode === "age" || main) {
            const minimum = dark ? 12 : mode === "age" ? 4 : 6;
            expect(oklabDistance(fill, veiled), fill).toBeGreaterThanOrEqual(minimum);
          }
        }
      });

      it(`draws the hatch clearly on every fill (${scheme}, ${mode})`, () => {
        const line = dark ? paper : inkHex;
        const halo = dark ? inkHex : paper;
        const lineAlpha = dark ? 0.92 : 0.78;
        const haloAlpha = dark ? 0.3 : 0.55;
        expect(setHatch).toEqual({ line: hexAlpha(line, lineAlpha), halo: hexAlpha(halo, haloAlpha) });
        for (const fill of fills) {
          // A dark tile can be close to the line itself. The light edge keeps the hatch visible there.
          const stroke = mixHex(fill, line, lineAlpha);
          const edge = mixHex(fill, halo, haloAlpha);
          expect(Math.max(contrast(stroke, fill), contrast(edge, fill)), fill).toBeGreaterThanOrEqual(1.8);
          expect(contrast(mixHex(edge, line, lineAlpha), edge), fill).toBeGreaterThanOrEqual(3);
        }
      });
    }
  }
});
