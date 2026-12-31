import type { SetView } from "../api/set.ts";
import type { NodeInfo } from "../api/types.ts";
import type { TreemapLayout } from "./layout.ts";

/** What the delete set does to a block: nothing, removes it, or leaves it (a kept item or a part of one). */
export const SetMark = { None: 0, In: 1, Kept: 2 } as const;
export type SetMark = (typeof SetMark)[keyof typeof SetMark];

/** The mark of each node id the set names: places In, kept items Kept. */
export function setIds(set: SetView | null): Map<number, SetMark> {
  const ids = new Map<number, SetMark>();
  for (const member of set?.members ?? []) {
    if (member.pausedId !== undefined) continue;
    if (member.id !== null) ids.set(member.id, SetMark.In);
    for (const kept of member.kept) if (kept.id !== null) ids.set(kept.id, SetMark.Kept);
  }
  return ids;
}

/** The mark of a node from its ancestors, top first, then the node: the nearest named one wins. */
export function markOfPath(ids: ReadonlyMap<number, SetMark>, path: readonly number[]): SetMark {
  let mark: SetMark = SetMark.None;
  for (const id of path) mark = ids.get(id) ?? mark;
  return mark;
}

/** The place of the set that removes a node: the nearest named one on its path, top first; null when the node is kept or not in the set. */
export function holderInSet(ids: ReadonlyMap<number, SetMark>, path: readonly number[]): number | null {
  let holder: number | null = null;
  for (const id of path) {
    const mark = ids.get(id);
    if (mark === SetMark.In) holder = id;
    else if (mark === SetMark.Kept) holder = null;
  }
  return holder;
}

/** The node ids of the blocks from the top level down to a slot, with the members of each collapsed chain. */
export function slotPath(layout: TreemapLayout, slot: number): number[] {
  const path: number[] = [];
  for (let s = slot; s > 0; s = layout.parent[s]!) {
    const id = layout.id[s]!;
    if (id >= 0) path.unshift(id, ...(layout.chains.get(id) ?? []));
  }
  return path;
}

/** What the set does to a node: removes it ("in"), leaves it ("kept"), or nothing (null). */
export function setStateOf(set: SetView | null, node: NodeInfo | null): "in" | "kept" | null {
  if (!set || !node || set.scanId !== node.scanId) return null;
  const mark = markOfPath(setIds(set), [...node.ancestors.map((a) => a.id), node.id]);
  return mark === SetMark.In ? "in" : mark === SetMark.Kept ? "kept" : null;
}

/**
 * The mark of every slot of a layout, in one pass in paint order: a slot takes
 * the mark of its parent, then of its own id and of the further members of its
 * chain. Slot 0 starts from the shown folder and its ancestors. An "other"
 * block takes the mark of its folder: a place among its small items is not shown.
 * Null when no slot is marked.
 */
export function setMarks(layout: TreemapLayout, ids: ReadonlyMap<number, SetMark>, shownPath: readonly number[]): Uint8Array | null {
  if (ids.size === 0 || layout.count === 0) return null;
  const marks = new Uint8Array(layout.count);
  let any = false;
  for (let i = 0; i < layout.count; i++) {
    // The shown folder can head a chain (its one child fills the map): the members of the chain mark it too.
    let mark: SetMark = i === 0 ? markOfPath(ids, [...shownPath, ...(layout.chains.get(layout.id[0]!) ?? [])]) : (marks[layout.parent[i]!]! as SetMark);
    const id = layout.id[i]!;
    if (i > 0 && id >= 0) {
      mark = ids.get(id) ?? mark;
      for (const member of layout.chains.get(id) ?? []) mark = ids.get(member) ?? mark;
    }
    marks[i] = mark;
    if (mark !== SetMark.None) any = true;
  }
  return any ? marks : null;
}

/**
 * The node ids from the scan root down to the root of a layout: the shown
 * folder and its ancestors, or the scan root alone for a map of the root
 * (sheet II); null when the layout is of neither.
 */
export function shownPath(layout: TreemapLayout, shown: { id: number; ancestors: readonly { id: number }[] } | null): number[] | null {
  if (shown && shown.id === layout.rootId) return [...shown.ancestors.map((a) => a.id), shown.id];
  return layout.rootId === 0 ? [0] : null;
}

/** The marks of the shown layout, or null when the set view belongs to another tree or marks nothing here. */
export function layoutSetMarks(
  layout: TreemapLayout | null,
  set: SetView | null,
  shown: { id: number; ancestors: readonly { id: number }[] } | null,
): Uint8Array | null {
  if (!layout || !set || set.scanId !== layout.scanId) return null;
  const path = shownPath(layout, shown);
  return path ? setMarks(layout, setIds(set), path) : null;
}
