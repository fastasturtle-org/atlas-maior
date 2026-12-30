import type { EntityRef, PlaceRule } from "../api/rules.ts";
import { Kind, type RulesStamp } from "../api/types.ts";
import { safeText } from "../format/names.ts";
import { tabName, type TabName } from "./entity.ts";

/** One wire rect: [id, parent_id, depth, kind, group, x, y, w, h, age]; an older server sends no age. */
export type WireRect =
  | readonly [number, number, number, number, number, number, number, number, number]
  | readonly [number, number, number, number, number, number, number, number, number, number]
  | readonly [number, number, number, number, number, number, number, number, number, number, number];

/**
 * A treemap as flat typed arrays, one slot per rect, in paint order.
 * Slot 0 is the root. Directories come before their children.
 */
export interface TreemapLayout {
  /** On a zoomed view, the complete sheet that owns the slots and their colours. */
  readonly source?: TreemapLayout;
  readonly scanId: number;
  readonly rootId: number;
  readonly width: number;
  readonly height: number;
  readonly truncated: boolean;
  readonly count: number;
  readonly id: Int32Array;
  /** Slot of the parent rect, -1 for the root. */
  readonly parent: Int32Array;
  /** Tree depth below the shown directory; a collapsed chain counts all its members. */
  readonly depth: Uint16Array;
  /** Nesting level on the map: 0 for the root, 1 for its child rects, and so on. */
  readonly level: Uint8Array;
  readonly kind: Uint8Array;
  readonly group: Int16Array;
  /** Age class of the rect, -1 when not known. */
  readonly age: Int8Array;
  /** Node id (rect or chain member) to the index in `placeRules` of its rule, for each place of the rules on the map. */
  readonly places: ReadonlyMap<number, number>;
  readonly placeRules: readonly PlaceRule[];
  /** The rules behind `places`; null when the map was not asked with places. */
  readonly placesStamp: RulesStamp | null;
  /** Node id (rect or chain member) to its named place; empty unless the map was asked for them. */
  readonly entities: ReadonlyMap<number, EntityRef>;
  readonly x: Float32Array;
  readonly y: Float32Array;
  readonly w: Float32Array;
  readonly h: Float32Array;
  /** First child slot and next sibling slot, -1 for none, in paint order. */
  readonly firstChild: Int32Array;
  readonly nextSibling: Int32Array;
  /** Node id to name: header labels, or with label thresholds every large rect and every chain member. */
  readonly labels: ReadonlyMap<number, string>;
  /** Further members of a collapsed chain, top to deepest, by the id of its rect. */
  readonly chains: ReadonlyMap<number, readonly number[]>;
  /** Size in the request metric of each labelled id. */
  readonly values: ReadonlyMap<number, number>;
  /** Node id to slot, chain members included. "Other" rects (id -1) are not in it. */
  readonly slotOf: ReadonlyMap<number, number>;
  /** A map of only the delete set: the set revision it shows and its places without a rect; null for a map of the tree. */
  readonly set: SetMapInfo | null;
}

export interface SetMapInfo {
  revision: number;
  /** Places of the set at or inside the root with no rect of their own, and the bytes the delete takes of them. */
  hidden: number;
  hiddenAllocated: number;
}

export interface LayoutInput {
  scanId: number;
  rootId: number;
  width: number;
  height: number;
  truncated: boolean;
  rects: readonly WireRect[];
  labels: Readonly<Record<string, string>>;
  chains?: Readonly<Record<string, readonly number[]>>;
  values?: Readonly<Record<string, number>>;
  places?: { stamp: RulesStamp; ids: Readonly<Record<string, number>>; rules: readonly PlaceRule[] } | null;
  entities?: Readonly<Record<string, EntityRef>> | null;
  set?: SetMapInfo | null;
}

export function buildLayout(input: LayoutInput): TreemapLayout {
  const n = input.rects.length;
  const id = new Int32Array(n);
  const parent = new Int32Array(n);
  const depth = new Uint16Array(n);
  const level = new Uint8Array(n);
  const kind = new Uint8Array(n);
  const group = new Int16Array(n);
  const age = new Int8Array(n);
  const x = new Float32Array(n);
  const y = new Float32Array(n);
  const w = new Float32Array(n);
  const h = new Float32Array(n);
  const firstChild = new Int32Array(n).fill(-1);
  const nextSibling = new Int32Array(n).fill(-1);
  const slotOf = new Map<number, number>();

  for (let i = 0; i < n; i++) {
    const r = input.rects[i]!;
    id[i] = r[0];
    depth[i] = r[2];
    kind[i] = r[3];
    group[i] = r[4];
    age[i] = r[9] ?? -1;
    x[i] = r[5];
    y[i] = r[6];
    w[i] = r[7];
    h[i] = r[8];
    if (i === 0) {
      parent[i] = -1;
    } else {
      const p = slotOf.get(r[1]);
      if (p === undefined) throw new Error(`rect ${i}: parent ${r[1]} comes after it or is missing`);
      parent[i] = p;
      level[i] = Math.min(255, level[p]! + 1);
    }
    if (r[0] >= 0 && r[3] !== Kind.Other) slotOf.set(r[0], i);
  }

  // Walk backwards so that each child list ends up in paint order.
  for (let i = n - 1; i > 0; i--) {
    const p = parent[i]!;
    nextSibling[i] = firstChild[p]!;
    firstChild[p] = i;
  }

  const labels = new Map<number, string>();
  for (const [key, name] of Object.entries(input.labels)) labels.set(Number(key), safeText(name));
  const values = new Map<number, number>();
  for (const [key, value] of Object.entries(input.values ?? {})) values.set(Number(key), value);
  const chains = new Map<number, readonly number[]>();
  for (const [key, members] of Object.entries(input.chains ?? {})) {
    const top = Number(key);
    chains.set(top, members);
    const slot = slotOf.get(top);
    if (slot !== undefined) for (const m of members) if (!slotOf.has(m)) slotOf.set(m, slot);
  }

  const places = new Map<number, number>();
  const placeRules = input.places?.rules ?? [];
  for (const [key, k] of Object.entries(input.places?.ids ?? {})) if (k >= 0 && k < placeRules.length) places.set(Number(key), k);

  const entities = new Map<number, EntityRef>();
  for (const [key, e] of Object.entries(input.entities ?? {})) entities.set(Number(key), { ...e, name: safeText(e.name) });

  return {
    scanId: input.scanId,
    rootId: input.rootId,
    width: input.width,
    height: input.height,
    truncated: input.truncated,
    count: n,
    id,
    parent,
    depth,
    level,
    kind,
    group,
    age,
    places,
    placeRules,
    placesStamp: input.places?.stamp ?? null,
    entities,
    x,
    y,
    w,
    h,
    firstChild,
    nextSibling,
    labels,
    chains,
    values,
    slotOf,
    set: input.set ?? null,
  };
}

/** Slot of the nearest directory that contains `slot` (the slot itself for a directory). */
export function nearestDirSlot(layout: TreemapLayout, slot: number): number {
  let s = slot;
  while (s > 0 && layout.kind[s] !== Kind.Dir) s = layout.parent[s]!;
  return s;
}

/** Slot of the ancestor at depth 1 (a child of the root), or -1 for the root itself. */
export function topLevelSlot(layout: TreemapLayout, slot: number): number {
  if (slot <= 0) return -1;
  let s = slot;
  while (layout.level[s]! > 1) s = layout.parent[s]!;
  return s;
}

/** The rule of a node that is a place on the map, else undefined. */
export function placeOf(layout: TreemapLayout, id: number): PlaceRule | undefined {
  const k = layout.places.get(id);
  return k === undefined ? undefined : layout.placeRules[k];
}

/** The name of a node on the map as a tab shows it: the entity text of a place by its label, else its name. */
export function tabNameOf(layout: TreemapLayout, id: number): TabName | undefined {
  const named = layout.entities.get(id);
  if (named) return { name: named.name, tail: "", entity: true };
  const name = layout.labels.get(id);
  return name === undefined ? undefined : tabName(name, placeOf(layout, id));
}

/**
 * Names of the directories a rect shows, as tabs show them: its own, then the further members of its chain.
 * A rect that stands for a named place shows only that name.
 */
export function chainNames(layout: TreemapLayout, slot: number): TabName[] {
  const id = layout.id[slot]!;
  if (layout.entities.size > 0) {
    for (const m of [id, ...(layout.chains.get(id) ?? [])]) {
      const e = layout.entities.get(m);
      if (e) return [{ name: e.name, tail: "", entity: true }];
    }
  }
  const names: TabName[] = [];
  for (const m of [id, ...(layout.chains.get(id) ?? [])]) {
    const name = tabNameOf(layout, m);
    if (name !== undefined) names.push(name);
  }
  return names;
}

/** The node a rect stands for when it is opened: the deepest member of its chain, or its own id. */
export function openTarget(layout: TreemapLayout, slot: number): number {
  const id = layout.id[slot]!;
  return layout.chains.get(id)?.at(-1) ?? id;
}
