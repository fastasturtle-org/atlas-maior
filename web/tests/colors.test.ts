import { describe, expect, it } from "vitest";
import { contrast, mixOklab, oklabDistance, oklchToHex } from "../src/colors/oklch.ts";
import { AGE_UNKNOWN, createPalette, hexAlpha, mixHex } from "../src/colors/palette.ts";
import { colouring } from "../src/render/plan.ts";
import { TONES_PER_WASH, WASH_COUNT } from "../src/model/regions.ts";
import { DEFAULT_INPUTS, defaultInputs, readThemeInputs, resolveScheme, themeFromUrl } from "../src/theme/inputs.ts";

describe("place colours", () => {
  for (const scheme of ["light", "dark"] as const) {
    const palette = createPalette(scheme);
    const colours = colouring(palette, "place");
    const inks = Array.from({ length: colours.count }, (_, i) => colours.ink(i));
    const bases = Array.from({ length: WASH_COUNT }, (_, i) => inks[i * TONES_PER_WASH]!.fill);

    it(`keeps the main region washes distinct after mixing with paper (${scheme})`, () => {
      // The light map mixes its washes with 54% paper before they appear on screen.
      const distance = scheme === "light" ? 3 : 5;
      for (const [i, fill] of bases.entries()) {
        for (const other of bases.slice(i + 1)) expect(oklabDistance(fill, other)).toBeGreaterThan(distance);
      }
      expect(new Set(inks.map((ink) => ink.fill)).size).toBe(70);
    });

    it(`keeps small regions closer to paper than the same tone at full size (${scheme})`, () => {
      const distance = (fill: string) => Math.abs(oklch(fill).l - oklch(palette.map.paper).l);
      for (let wash = 0; wash < inks.length; wash += TONES_PER_WASH) {
        for (let shade = 0; shade < 5; shade++) {
          const fill = inks[wash + shade]!.fill;
          const small = inks[wash + shade + 5]!.fill;
          expect(distance(small)).toBeLessThan(distance(fill));
        }
      }
    });

    it(`keeps text and selection legible on every tone (${scheme})`, () => {
      const { paper, inkHex, overprint } = palette.map;
      expect(contrast(inkHex, paper)).toBeGreaterThan(7);
      expect(oklch(overprint).c).toBeGreaterThan(0.15);
      for (const { fill, name, figure } of inks) {
        expect(contrast(fill, name), fill).toBeGreaterThanOrEqual(4.5);
        expect(contrast(fill, figure), fill).toBeGreaterThanOrEqual(4.5);
        expect(contrast(fill, inkHex), fill).toBeGreaterThanOrEqual(4.5);
        expect(oklabDistance(fill, overprint), fill).toBeGreaterThan(19);
      }
    });
  }

  it("uses the established day washes and spanning-folder ground after sRGB rounding", () => {
    const palette = createPalette("light");
    expect([0, 10, 20, 30, 40, 50, 60].map((tone) => palette.place(tone).fill)).toEqual([
      "#d0dfe7", "#e5d2e0", "#d0e0c5", "#efd4ab", "#c0ded7", "#f0d1ca", "#f2ebd2",
    ]);
  });

  it("keeps the six night washes muted and distinct from the ground", () => {
    const palette = createPalette("dark");
    const ground = oklch(palette.map.paper).l;
    for (let wash = 0; wash < WASH_COUNT; wash++) {
      const colour = oklch(palette.place(wash * TONES_PER_WASH).fill);
      expect(colour.l - ground).toBeGreaterThanOrEqual(0.22);
      expect(colour.l).toBeLessThanOrEqual(0.51);
      expect(colour.c).toBeLessThan(0.11);
    }
    expect(palette.place(WASH_COUNT * TONES_PER_WASH).fill).toBe("#36515f");
  });

  it("applies chroma to the day washes and both age scales, leaving the night washes fixed", () => {
    for (const scheme of ["light", "dark"] as const) {
      const grey = createPalette(scheme, { ...defaultInputs(scheme), mapChroma: 0 });
      expect(oklch(grey.age(5).fill).c).toBeLessThan(0.01);
      const strong = createPalette(scheme, { ...defaultInputs(scheme), mapChroma: 1.3 });
      expect(strong.age(5).fill).toBe(scheme === "light" ? "#d07800" : "#e79900");
      expect(grey.place(0).fill).toBe(scheme === "light" ? "#dedcd7" : "#276290");
      expect(strong.place(0).fill).toBe(scheme === "light" ? "#cce0ec" : "#276290");
    }
  });

  it("follows the theme inputs", () => {
    const strong = createPalette("light", { ...DEFAULT_INPUTS, contrast: 0.5 });
    expect(strong.map.ink(1)).toMatch(/0\.5\)$/);
    expect(strong.map.serif).toBe(DEFAULT_INPUTS.serif);
  });
});

describe("age scales", () => {
  const classes = [0, 1, 2, 3, 4, 5];
  const sheets = [
    { scheme: "light", step: 0.05 },
    { scheme: "dark", step: 0.04 },
  ] as const;

  for (const { scheme, step } of sheets) {
    const palette = createPalette(scheme);
    const fills = classes.map((a) => palette.age(a).fill);
    const unknown = palette.age(-1).fill;
    const ground = oklch(palette.map.paper).l;

    it(`moves away from the ground in lightness from fresh to old (${scheme})`, () => {
      const away = fills.map((f) => Math.abs(oklch(f).l - ground));
      for (let i = 1; i < away.length; i++) expect(away[i]! - away[i - 1]!, `${scheme} ${i}`).toBeGreaterThanOrEqual(step - 0.002);
    });

    it(`gives the oldest class the most chroma (${scheme})`, () => {
      const chroma = fills.map((f) => oklch(f).c);
      expect(Math.max(...chroma)).toBe(chroma[5]);
      expect(chroma[5]!).toBeGreaterThan(2 * chroma[0]!);
    });

    it(`keeps the labels readable on every age fill (${scheme})`, () => {
      for (const a of [...classes, -1]) {
        const { fill, figure, name } = palette.age(a);
        expect(contrast(fill, figure)).toBeGreaterThanOrEqual(4.5);
        expect(contrast(fill, name)).toBeGreaterThanOrEqual(4.5);
      }
    });

    it(`keeps every age fill apart from the selection red (${scheme})`, () => {
      for (const f of [...fills, unknown]) expect(oklabDistance(f, palette.map.overprint), f).toBeGreaterThanOrEqual(12);
    });

    it(`fills unknown with a neutral grey apart from every class (${scheme})`, () => {
      expect(oklch(unknown).c).toBeLessThan(0.02);
      for (const f of fills) expect(oklabDistance(f, unknown), f).toBeGreaterThanOrEqual(5);
      expect(palette.age(AGE_UNKNOWN)).toBe(palette.age(-1));
      expect(palette.age(99)).toBe(palette.age(-1));
    });
  }

  it("fills every night age tile clearly above the ground", () => {
    const palette = createPalette("dark");
    const ground = oklch(palette.map.paper).l;
    for (const a of [...classes, -1]) {
      const ink = palette.age(a);
      expect(oklch(ink.fill).l - ground, String(a)).toBeGreaterThanOrEqual(0.18);
    }
  });

  it("reserves the most saturated night pigment for old files", () => {
    const palette = createPalette("dark");
    for (const a of classes.slice(0, -1)) expect(oklch(palette.age(a).fill).c).toBeLessThan(0.11);
    expect(oklch(palette.age(5).fill).h).toBeGreaterThan(60);
    expect(oklch(palette.age(5).fill).c).toBeLessThan(0.14);
  });

  it("keeps neighbours of the scale apart", () => {
    for (const scheme of ["light", "dark"] as const) {
      const palette = createPalette(scheme);
      for (const a of [1, 2, 3, 4, 5]) {
        expect(oklabDistance(palette.age(a).fill, palette.age(a - 1).fill)).toBeGreaterThanOrEqual(4.5);
      }
    }
  });
});

it("has no rating-based colour scale in either theme", () => {
  for (const scheme of ["light", "dark"] as const) {
    expect(createPalette(scheme)).not.toHaveProperty("rule");
  }
});

describe("mixOklab", () => {
  it("keeps the ends and the hue of the way", () => {
    expect(mixOklab("#336699", "#000000", 0)).toBe("#336699");
    expect(mixOklab("#336699", "#ffffff", 1)).toBe("#ffffff");
    expect(oklabDistance("#336699", "#336699")).toBe(0);
    const mid = oklch(mixOklab("#d9a441", "#12161d", 0.5));
    expect(Math.abs(mid.h - oklch("#d9a441").h)).toBeLessThan(25);
  });
});

describe("mixHex", () => {
  it("mixes in sRGB", () => {
    expect(mixHex("#000000", "#ffffff", 0)).toBe("#000000");
    expect(mixHex("#000000", "#ffffff", 1)).toBe("#ffffff");
    expect(mixHex("#000000", "#ffffff", 0.5)).toBe("#808080");
    expect(hexAlpha("#ff0000", 0.5)).toBe("rgba(255, 0, 0, 0.5)");
  });
});

describe("oklchToHex", () => {
  it("converts known colours", () => {
    expect(oklchToHex({ l: 1, c: 0, h: 0 })).toBe("#ffffff");
    expect(oklchToHex({ l: 0, c: 0, h: 0 })).toBe("#000000");
    expect(oklchToHex({ l: 0.628, c: 0.2577, h: 29.23 })).toBe("#ff0000");
  });

  it("keeps lightness and hue of colours outside sRGB", () => {
    const hex = oklchToHex({ l: 0.9, c: 0.4, h: 140 });
    expect(hex).toMatch(/^#[0-9a-f]{6}$/);
    expect(Math.abs(oklch(hex).l - 0.9)).toBeLessThan(0.01);
  });
});

describe("theme inputs", () => {
  it("reads numbers and the fonts from custom properties", () => {
    const props: Record<string, string> = {
      "--in-contrast": " 1.3",
      "--in-map-chroma": "bad",
      "--in-paper-l": "0.5",
      "--font-serif": "Georgia, serif",
    };
    const inputs = readThemeInputs((name) => props[name] ?? "", "dark");
    expect(inputs.contrast).toBe(1.3);
    expect(inputs.mapChroma).toBe(defaultInputs("dark").mapChroma);
    expect(inputs.paper.l).toBe(0.5);
    expect(inputs.paper.h).toBe(defaultInputs("dark").paper.h);
    expect(inputs.serif).toBe("Georgia, serif");
    expect(inputs.sans).toBe(defaultInputs("dark").sans);
  });

  it("takes the scheme from the address and the system", () => {
    expect(themeFromUrl(new URL("http://h/?theme=dark"))).toBe("dark");
    expect(themeFromUrl(new URL("http://h/?theme=pink"))).toBeNull();
    expect(resolveScheme("auto", true)).toBe("dark");
    expect(resolveScheme("light", true)).toBe("light");
  });
});

/** OKLCH of a hex colour, for checks. */
function oklch(hex: string): { l: number; c: number; h: number } {
  const n = Number.parseInt(hex.slice(1, 7), 16);
  const lin = (v: number) => {
    const s = v / 255;
    return s <= 0.04045 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4;
  };
  const [r, g, b] = [lin((n >> 16) & 255), lin((n >> 8) & 255), lin(n & 255)];
  const l = Math.cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
  const m = Math.cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
  const s = Math.cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
  const L = 0.2104542553 * l + 0.793617785 * m - 0.0040720468 * s;
  const A = 1.9779984951 * l - 2.428592205 * m + 0.4505937099 * s;
  const B = 0.0259040371 * l + 0.7827717662 * m - 0.808675766 * s;
  return { l: L, c: Math.hypot(A, B), h: ((Math.atan2(B, A) * 180) / Math.PI + 360) % 360 };
}
