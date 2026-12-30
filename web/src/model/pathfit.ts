import { cutHash, cutMiddle, cutToWidth, middleElide } from "../format/names.ts";

/**
 * A folder of the path line. fixed: the first folders, the folder that holds
 * the item and the neighbours of the selected folder; named: a folder that a
 * rule names; selected: the selected folder; these are never hidden.
 * generic: any other folder.
 */
export type PieceKind = "fixed" | "named" | "selected" | "generic";

export interface PathPiece {
  text: string;
  kind: PieceKind;
}

export interface PathFitInput {
  segments: readonly PathPiece[];
  leaf: string;
  /** Width of the rest of the line: the set sign and the size. */
  fixed: number;
  available: number;
  /** On a narrow line preserve the active name and size even with many rule titles. */
  compact?: boolean;
  /** Width of a text with its separator: `index` of the segment, -1 for the leaf. */
  measure(text: string, index: number, tight: boolean): number;
  /** Width of the "…" of hidden folders with its separator. */
  ellipsis(tight: boolean): number;
}

export interface PathFit {
  /** Letters and separators set tighter. */
  tight: boolean;
  /** The text of each segment, null when hidden (a run of hidden ones shows one "…"). */
  segments: (string | null)[];
  leaf: string;
  /** False when even the shortest form is too wide: the leaf is cut at the end. */
  fits: boolean;
}

/** Fallback budget for a folder on a crowded line. */
export const FOLDER_CAP = 24;
/** The share of the free width of the line that the name of the item may take; a longer one is cut in the middle. */
export const LEAF_SHARE = 0.4;

/** Give the whole path the first chance to fit, then apply the compact forms. */
export function fitPath(input: PathFitInput): PathFit {
  const { segments, available } = input;
  const texts: (string | null)[] = segments.map((s) => s.text);
  let tight = false;
  const leafWidth = (text: string) => input.measure(text, -1, tight);
  let leaf = input.leaf;
  const rest = () => {
    let w = input.fixed;
    let gap = false;
    texts.forEach((t, i) => {
      if (t === null) {
        if (!gap) w += input.ellipsis(tight);
        gap = true;
      } else {
        w += input.measure(t, i, tight);
        gap = false;
      }
    });
    return w;
  };
  const width = () => rest() + leafWidth(leaf);
  const done = () => ({ tight, segments: [...texts], leaf, fits: width() <= available });
  if (width() <= available) return done();
  for (const [i, s] of segments.entries()) texts[i] = cutMiddle(cutHash(s.text), FOLDER_CAP);
  leaf = cutToWidth(cutHash(input.leaf), Math.max(0, available - input.fixed) * LEAF_SHARE, leafWidth);
  if (width() <= available) return done();
  tight = true;
  if (width() <= available) return done();
  const generic = segments.map((s, i) => (s.kind === "generic" ? i : -1)).filter((i) => i >= 0);
  const middle = (segments.length - 1) / 2;
  for (const i of [...generic].sort((a, b) => Math.abs(a - middle) - Math.abs(b - middle) || b - a)) {
    texts[i] = null;
    if (width() <= available) return done();
  }
  if (input.compact) {
    // Drop older ancestors first. Keep the parent and selected level as long
    // as possible, then shorten the selected level as well as the item.
    const selected = segments.findIndex((s) => s.kind === "selected");
    for (let i = 0; i < texts.length; i++) {
      if (i === selected || texts[i] === null) continue;
      texts[i] = null;
      if (width() <= available) return done();
    }
    const label = texts[selected];
    if (label && label.length > 2) {
      const measure = (t: string) => input.measure(t, selected, tight);
      texts[selected] = middleElide(label, available - width() + measure(label), measure);
    }
    leaf = middleElide(leaf, available - rest(), leafWidth);
    return done();
  }
  leaf = cutToWidth(leaf, available - rest(), leafWidth);
  return done();
}

/** A callout of a folder that a rule names: the box of its name in the line and the width of its rule title. */
export interface CalloutIn {
  left: number;
  right: number;
  w: number;
}

export type Tier = "above" | "below";

/** The tiers by the order of the rule folders in the path: the first title goes under the path, the second over it, and so on. */
export const TIER_ORDER: readonly Tier[] = ["below", "above"];

/** The leader: 45°, ACROSS px across and as many down (up over the path), then a SHOULDER, then CLEAR px to the title. */
export const LEADER_ACROSS = 9.5;
export const LEADER_SHOULDER = 5;
export const LEADER_CLEAR = 2;

/**
 * Where a callout goes: its tier, the x where the leader leaves the rule, the
 * left edge of its title, and whether the title shows (else only the rule;
 * the title shows on pointer). covers: the shown titles that its title
 * hides while it shows on pointer (only for a callout whose title has no room).
 */
export interface CalloutPlace {
  tier: Tier;
  anchor: number;
  x: number;
  shown: boolean;
  covers: number[];
}

/** The leader with its title: from the anchor to the end of the title, cut at the end of the line. */
function reach(p: CalloutPlace, w: number, width: number): [number, number] {
  return [p.anchor, Math.min(p.x + w, width)];
}

/**
 * The callouts of the path line, in the order of the path. The side of a
 * title comes only from its place among the rule folders of the path
 * (TIER_ORDER, by turns), so it never changes while that set is the same,
 * and a title never moves when only the folders after it change. A title
 * shows when its leader and title keep `gap` from every earlier shown title
 * of its tier and the title ends inside the line; else the folder keeps only
 * its rule, and covers lists the shown titles of its tier that its title
 * would meet when it shows on pointer.
 */
export function placeCallouts(items: readonly CalloutIn[], width: number, gap: number): CalloutPlace[] {
  const out: CalloutPlace[] = items.map((it, i) => {
    const anchor = (it.left + it.right) / 2;
    return { tier: TIER_ORDER[i % TIER_ORDER.length]!, anchor, x: anchor + LEADER_ACROSS + LEADER_SHOULDER + LEADER_CLEAR, shown: false, covers: [] };
  });
  const meets = (i: number, j: number) => {
    const [a, b] = reach(out[i]!, items[i]!.w, width);
    const [c, d] = reach(out[j]!, items[j]!.w, width);
    return out[i]!.tier === out[j]!.tier && a < d + gap && c < b + gap;
  };
  out.forEach((p, i) => {
    const before = out.slice(0, i).map((_, j) => j).filter((j) => out[j]!.shown && meets(i, j));
    if (p.x + items[i]!.w <= width && before.length === 0) p.shown = true;
  });
  out.forEach((p, i) => {
    if (!p.shown) p.covers = out.map((_, j) => j).filter((j) => out[j]!.shown && meets(i, j));
  });
  return out;
}
