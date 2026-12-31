import { Kind, type ColourMode } from "../api/types.ts";
import { AGE_UNKNOWN, type MapInk, type Palette } from "../colors/palette.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { regions, TONES_PER_WASH, WASH_COUNT } from "../model/regions.ts";
import { SetMark } from "../model/setmarks.ts";

export interface Colouring {
  readonly mode: ColourMode;
  readonly count: number;
  classOf(layout: TreemapLayout, slot: number): number;
  ink(cls: number): MapInk;
}

export function colouring(palette: Palette, mode: ColourMode): Colouring {
  if (mode === "age") {
    return {
      mode,
      count: AGE_UNKNOWN + 1,
      classOf: (layout, slot) => {
        const a = layout.age[slot]!;
        return a >= 0 && a < AGE_UNKNOWN ? a : AGE_UNKNOWN;
      },
      ink: palette.age,
    };
  }
  return {
    mode,
    count: (WASH_COUNT + 1) * TONES_PER_WASH,
    classOf: (layout, slot) => regions(layout).tone[slot]!,
    ink: palette.place,
  };
}

export interface DrawPlan {
  grounds: { color: string; slots: number[] }[];
  blocks: { color: string; slots: number[] }[];
  leaves: { ink: MapInk; slots: number[] }[];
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
  const leaves = new Map<MapInk, number[]>();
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
