import { readFileSync } from "node:fs";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { MOCK_GROUPS } from "../mock/tree.ts";
import { contrast, luminance, mixOklab, oklabDistance, oklchToHex } from "../src/colors/oklch.ts";
import { AGE_UNKNOWN, createPalette, GROUP_KEYS, GROUP_OF_NAME, groupKey, hexAlpha, mixHex } from "../src/colors/palette.ts";
import { DEFAULT_INPUTS, defaultInputs, readThemeInputs, resolveScheme, themeFromUrl } from "../src/theme/inputs.ts";

describe("groupKey", () => {
  it("maps every group name of the contract to its own key", () => {
    const keys = MOCK_GROUPS.map((g) => groupKey(g.name));
    expect(keys).toEqual([
      "other",
      "images",
      "media",
      "archives",
      "documents",
      "code",
      "build",
      "apps",
      "diskImages",
      "data",
      "caches",
      "packages",
    ]);
  });

  it("has a key for each group of the server and no other names", () => {
    // The names of the server table, `Group{kX, "name"}` in src/query/groups.cpp.
    const source = readFileSync(join(__dirname, "../../src/query/groups.cpp"), "utf8");
    const names = [...source.matchAll(/Group\{k\w+, "([^"]+)"\}/g)].map((m) => m[1]!);
    expect(names).toHaveLength(GROUP_KEYS.length);
    expect(Object.keys(GROUP_OF_NAME).sort()).toEqual([...names].sort());
    expect(new Set(names.map(groupKey))).toEqual(new Set(GROUP_KEYS));
    expect(MOCK_GROUPS.map((g) => g.name)).toEqual(names);
  });

  it("puts unknown names into other", () => {
    expect(groupKey("fonts")).toBe("other");
    expect(groupKey("video")).toBe("other");
    expect(groupKey("toString")).toBe("other");
  });

  it("matches names exactly, not by words in them", () => {
    expect(groupKey("disk images and VM")).toBe("diskImages");
    expect(groupKey("Disk images and VM")).toBe("other");
    expect(groupKey("images")).toBe("images");
  });
});

describe("createPalette", () => {
  for (const scheme of ["light", "dark"] as const) {
    it(`has distinct colours for all groups (${scheme})`, () => {
      const palette = createPalette(MOCK_GROUPS, scheme);
      const colors = GROUP_KEYS.map((k) => palette.key(k));
      expect(new Set(colors).size).toBe(GROUP_KEYS.length);
    });

    it(`keeps the ink readable on the paper (${scheme})`, () => {
      const palette = createPalette(MOCK_GROUPS, scheme);
      const ink = oklchToHex(defaultInputs(scheme).ink);
      expect(contrast(ink, palette.map.paper)).toBeGreaterThan(7);
    });

    it(`gives every class a lighter-to-paper row of tones (${scheme})`, () => {
      const palette = createPalette(MOCK_GROUPS, scheme);
      for (const key of GROUP_KEYS) {
        const ink = palette.ink(key);
        expect(ink.tones).toHaveLength(6);
        const toPaper = (hex: string) => Math.abs(luminance(hex) - luminance(palette.map.paper));
        expect(toPaper(ink.tones[5]!)).toBeLessThan(toPaper(ink.fill));
        expect(ink.edge).not.toBe(ink.fill);
      }
    });
  }

  it("keeps every pair of classes apart on both sheets", () => {
    // The night classes are muted on purpose, so their pairs may be a little closer than by day.
    for (const [scheme, min] of [["light", 6], ["dark", 5]] as const) {
      const palette = createPalette(MOCK_GROUPS, scheme);
      for (const a of GROUP_KEYS) {
        for (const b of GROUP_KEYS) {
          if (a < b) expect(oklabDistance(palette.key(a), palette.key(b)), `${scheme} ${a}/${b}`).toBeGreaterThan(min);
        }
      }
    }
  });

  it("fills every night tile clearly above the ground, with joints in the ground colour", () => {
    const palette = createPalette(MOCK_GROUPS, "dark");
    const ground = oklch(palette.map.paper).l;
    for (const key of GROUP_KEYS) {
      const ink = palette.ink(key);
      expect(oklch(ink.fill).l - ground, key).toBeGreaterThanOrEqual(0.22);
      expect(ink.edge, key).toBe(palette.map.paper);
      expect(ink.line, key).toBe(palette.map.paper);
      for (const tone of ink.tones) {
        expect(oklch(tone).l, key).toBeLessThan(oklch(ink.fill).l);
        expect(oklch(tone).l - ground, key).toBeGreaterThan(0.15);
      }
    }
  });

  it("keeps the night classes muted and the labels readable on them", () => {
    const palette = createPalette(MOCK_GROUPS, "dark");
    const label = oklchToHex(defaultInputs("dark").ink);
    for (const key of GROUP_KEYS) {
      const fill = oklch(palette.key(key));
      expect(fill.l, key).toBeGreaterThanOrEqual(0.4);
      expect(fill.l, key).toBeLessThanOrEqual(0.65);
      expect(fill.c, key).toBeLessThan(0.09);
      expect(contrast(palette.key(key), label), key).toBeGreaterThan(3);
    }
    expect(oklch(palette.key("other")).c).toBeLessThan(0.02);
  });

  it("maps server group ids to their class and unknown ids to other", () => {
    const palette = createPalette(MOCK_GROUPS, "light");
    const media = MOCK_GROUPS.find((g) => groupKey(g.name) === "media")!;
    expect(palette.keyOf(media.id)).toBe("media");
    expect(palette.file(media.id)).toBe(palette.key("media"));
    expect(palette.keyOf(999)).toBe("other");
    expect(palette.group(-1)).toBe(palette.ink("other"));
  });

  it("works before the groups are known", () => {
    const palette = createPalette([], "light");
    expect(palette.keyOf(3)).toBe("other");
    expect(palette.file(3)).toMatch(/^#[0-9a-f]{6}$/);
  });

  it("follows the theme inputs", () => {
    const grey = createPalette(MOCK_GROUPS, "light", { ...DEFAULT_INPUTS, mapChroma: 0 });
    expect(oklch(grey.key("media")).c).toBeLessThan(0.01);
    const strong = createPalette(MOCK_GROUPS, "light", { ...DEFAULT_INPUTS, contrast: 0.5 });
    expect(strong.map.ink(1)).toMatch(/0\.5\)$/);
    expect(strong.map.serif).toBe(DEFAULT_INPUTS.serif);
  });

  it("keeps the selection red apart from every class", () => {
    for (const scheme of ["light", "dark"] as const) {
      const palette = createPalette(MOCK_GROUPS, scheme);
      for (const key of GROUP_KEYS) expect(palette.key(key)).not.toBe(palette.map.overprint);
      expect(oklch(palette.map.overprint).c).toBeGreaterThan(0.15);
    }
  });
});

describe("age scales", () => {
  const classes = [0, 1, 2, 3, 4, 5];
  const sheets = [
    { scheme: "light", step: 0.05, labels: 4.5 },
    { scheme: "dark", step: 0.04, labels: 3 },
  ] as const;

  for (const { scheme, step, labels } of sheets) {
    const palette = createPalette(MOCK_GROUPS, scheme);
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

  it("fills every night age tile clearly above the ground, with joints in the ground colour", () => {
    const palette = createPalette(MOCK_GROUPS, "dark");
    const ground = oklch(palette.map.paper).l;
    for (const a of [...classes, -1]) {
      const ink = palette.age(a);
      expect(oklch(ink.fill).l - ground, String(a)).toBeGreaterThanOrEqual(0.18);
      expect(ink.edge).toBe(palette.map.paper);
    }
  });

  it("reserves the most saturated night pigment for old files", () => {
    const palette = createPalette(MOCK_GROUPS, "dark");
    for (const a of classes.slice(0, -1)) expect(oklch(palette.age(a).fill).c).toBeLessThan(0.11);
    expect(oklch(palette.age(5).fill).h).toBeGreaterThan(60);
    expect(oklch(palette.age(5).fill).c).toBeLessThan(0.14);
  });

  it("keeps neighbours of the scale apart", () => {
    for (const scheme of ["light", "dark"] as const) {
      const palette = createPalette(MOCK_GROUPS, scheme);
      for (const a of [1, 2, 3, 4, 5]) {
        expect(oklabDistance(palette.age(a).fill, palette.age(a - 1).fill)).toBeGreaterThanOrEqual(4.5);
      }
    }
  });
});

it("has no rating-based colour scale in either theme", () => {
  for (const scheme of ["light", "dark"] as const) {
    expect(createPalette(MOCK_GROUPS, scheme)).not.toHaveProperty("rule");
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
