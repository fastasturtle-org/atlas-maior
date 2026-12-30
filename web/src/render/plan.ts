import { Kind, type ColourMode } from "../api/types.ts";
import { mixOklab, oklchToHex } from "../colors/oklch.ts";
import { AGE_UNKNOWN, classInk, type GroupInk, type Palette } from "../colors/palette.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { regions, TONES_PER_WASH } from "../model/regions.ts";
import { SetMark } from "../model/setmarks.ts";

const DAY_KEYS = ["diskImages", "images", "data", "archives", "caches", "build", "other"] as const;
const NIGHT = [
  [0.479, 0.097, 246], [0.479, 0.099, 292], [0.457, 0.083, 173],
  [0.502, 0.102, 14], [0.443, 0.100, 217], [0.451, 0.100, 333],
  [0.420, 0.040, 230],
] as const;

export interface Colouring {
  readonly mode: ColourMode;
  readonly count: number;
  classOf(layout: TreemapLayout, slot: number): number;
  ink(cls: number): GroupInk;
}

const placeInks = new WeakMap<Palette, Colouring>();

export function colouring(palette: Palette, mode: ColourMode): Colouring {
  if (mode === "age") {
    return {
      mode,
      count: AGE_UNKNOWN + 1,
      classOf: (layout, slot) => {
        const a = layout.age[slot]!;
        return a >= 0 && a < AGE_UNKNOWN ? a : AGE_UNKNOWN;
      },
      ink: (cls) => palette.age(cls),
    };
  }
  const cached = placeInks.get(palette);
  if (cached) return cached;
  const { paper, inkHex, scheme } = palette.map;
  const inks: GroupInk[] = [];
  const result: Colouring = {
    mode,
    count: DAY_KEYS.length * TONES_PER_WASH,
    classOf: (layout, slot) => regions(layout).tone[slot]!,
    ink(cls) {
      if (inks[cls]) return inks[cls]!;
      const key = Math.floor(cls / TONES_PER_WASH);
      const small = cls % TONES_PER_WASH >= 5;
      const shade = cls % 5;
      let fill: string;
      if (scheme === "dark") {
        const [l, c, h] = NIGHT[key]!;
        const delta = [0, 0.02, -0.017, -0.039, 0.038][shade]!;
        fill = oklchToHex({ l: l + delta - (small ? 0.024 : 0), c: small ? c * 0.86 : c, h });
      } else {
        const delta = [0, -0.07, 0.05, 0.12, -0.14][shade]!;
        fill = mixOklab(palette.key(DAY_KEYS[key]!), paper, (small ? 0.7 : 0.54) + delta);
      }
      return inks[cls] = classInk(fill, scheme, paper, inkHex);
    },
  };
  placeInks.set(palette, result);
  return result;
}

export interface DrawPlan {
  grounds: { color: string; slots: number[] }[];
  blocks: { color: string; slots: number[] }[];
  leaves: { ink: GroupInk; slots: number[] }[];
  small: { color: string; slots: number[] }[];
  inSet: number[];
  kept: number[];
  main: Int8Array;
  colouring: Colouring;
}

export const KEPT_MIN = 8;

/** A truncated map and a zoomed map can expose subpixel remainders without a child rectangle. */
export function buildPlan(layout: TreemapLayout, palette: Palette, mode: ColourMode = "place", marks: Uint8Array | null = null): DrawPlan {
  const colours = colouring(palette, mode);
  const main = new Int8Array(layout.count);
  const blocks = new Map<string, number[]>();
  const grounds = new Map<string, number[]>();
  const leaves = new Map<GroupInk, number[]>();
  const small = new Map<string, number[]>();
  const inSet: number[] = [];
  const kept: number[] = [];
  const add = <K>(map: Map<K, number[]>, key: K, slot: number) => {
    let list = map.get(key);
    if (!list) map.set(key, (list = []));
    list.push(slot);
  };
  for (let i = 1; i < layout.count; i++) {
    const kind = layout.kind[i]!;
    if (marks && marks[i] === SetMark.In && layout.firstChild[i] === -1) inSet.push(i);
    if (marks && marks[i] === SetMark.Kept && marks[layout.parent[i]!] !== SetMark.Kept && layout.w[i]! >= KEPT_MIN && layout.h[i]! >= KEPT_MIN) kept.push(i);
    const cls = colours.classOf(layout, i);
    main[i] = cls;
    const ink = colours.ink(cls);
    if (kind === Kind.File) add(leaves, ink, i);
    else if (kind === Kind.Other) add(small, ink.fill, i);
    else if (layout.firstChild[i] === -1) add(blocks, ink.fill, i);
    else if (layout.truncated || (layout.source && layout.w[i]! > 0 && layout.h[i]! > 0)) add(grounds, ink.fill, i);
  }
  return {
    grounds: [...grounds].map(([color, slots]) => ({ color, slots })),
    blocks: [...blocks].map(([color, slots]) => ({ color, slots })),
    leaves: [...leaves].map(([ink, slots]) => ({ ink, slots })),
    small: [...small].map(([color, slots]) => ({ color, slots })),
    inSet, kept, main, colouring: colours,
  };
}

/** The chain of rects from a slot up to its top-level region, deepest first; the root is left out. */
export function chainUp(layout: TreemapLayout, slot: number): number[] {
  const chain: number[] = [];
  for (let s = slot; s > 0; s = layout.parent[s]!) chain.push(s);
  return chain;
}
