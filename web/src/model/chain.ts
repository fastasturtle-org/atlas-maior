import { Kind, type NodeInfo } from "../api/types.ts";
import { nodeName, safeText } from "../format/names.ts";
import { entityName, placesById } from "./entity.ts";
import { openTarget, placeOf, topLevelSlot, type TreemapLayout } from "./layout.ts";

/** The clicked item can have further rows below it in a collapsed chain. */
export interface ChainRow {
  id: number;
  name: string;
  isDir: boolean;
  /** Slot of the block that shows the node on the map, -1 when it has none. */
  slot: number;
  /** Bytes, null until known. */
  size: number | null;
  /** The shown folder: listed, not a link. */
  current: boolean;
  item: boolean;
  /** The entity name when the node is a place. */
  entity: string | null;
  /** The server may delete the node; null until its details are here. */
  deletable: boolean | null;
  /** Why the server may never delete the node, when it says so. */
  protected?: string | null;
}

/**
 * The folders from the shown folder down to an item. `info`
 * is the item; the members of a collapsed chain below it on the map follow
 * it one by one, so that each real folder can be entered. Sizes come from
 * the layout values; the rest stay null. Null when the item is not inside
 * the shown folder.
 */
export function chainRows(layout: TreemapLayout | null, current: NodeInfo, info: NodeInfo): ChainRow[] | null {
  const at = info.id === current.id ? -1 : info.ancestors.findIndex((a) => a.id === current.id);
  if (info.id !== current.id && at < 0) return null;
  const slotOf = (id: number) => (id === current.id ? 0 : (layout?.slotOf.get(id) ?? -1));
  const sizeOf = (id: number) => layout?.values.get(id) ?? null;
  const places = placesById(info);
  const entityOf = (id: number) => {
    const named = layout?.entities.get(id);
    if (named) return safeText(named.name);
    const place = places.get(id) ?? (layout ? placeOf(layout, id) : undefined);
    return place && !place.untitled ? entityName(place) : null;
  };
  const rows: ChainRow[] = [
    {
      id: current.id,
      name: nodeName(current),
      isDir: true,
      slot: 0,
      size: current.allocated,
      current: true,
      item: current.id === info.id,
      entity: entityOf(current.id),
      deletable: current.deletable,
      protected: current.protected,
    },
  ];
  if (info.id === current.id) return rows;
  for (const a of info.ancestors.slice(at + 1)) {
    rows.push({ id: a.id, name: safeText(a.name), isDir: true, slot: slotOf(a.id), size: sizeOf(a.id), current: false, item: false, entity: entityOf(a.id), deletable: null });
  }
  rows.push({
    id: info.id,
    name: safeText(info.name),
    isDir: info.kind === Kind.Dir,
    slot: slotOf(info.id),
    size: info.allocated,
    current: false,
    item: true,
    entity: entityOf(info.id),
    deletable: info.deletable,
    protected: info.protected,
  });
  for (const m of layout?.chains.get(info.id) ?? []) {
    const name = layout!.labels.get(m);
    if (name === undefined) break;
    rows.push({ id: m, name, isDir: true, slot: slotOf(m), size: sizeOf(m), current: false, item: false, entity: entityOf(m), deletable: null });
  }
  return rows;
}

/** The node id whose details start the chain of a block: its own, or its folder's for "small items". */
export function chainItem(layout: TreemapLayout, slot: number): number {
  if (slot <= 0 || slot >= layout.count) return -1;
  const id = layout.id[slot]!;
  return id >= 0 ? id : layout.id[layout.parent[slot]!]!;
}

/** Where to go one level deeper towards a node, and the node to keep selected there. */
export interface Descent {
  id: number;
  keep: number | null;
}

/**
 * One level deeper towards a block: the child folder of the shown folder that
 * holds it (a collapsed chain opens at its deepest member). Null for a block
 * that lies directly in the shown folder and is not a folder. `keep` is the
 * selection when it lies inside the folder that opens.
 */
export function descentTo(layout: TreemapLayout, slot: number, selection: number | null): Descent | null {
  const top = topLevelSlot(layout, slot);
  if (top <= 0 || layout.kind[top] !== Kind.Dir) return null;
  const sel = selection === null ? -1 : (layout.slotOf.get(selection) ?? -1);
  const inside = sel > 0 && sel !== top && topLevelSlot(layout, sel) === top;
  return { id: openTarget(layout, top), keep: inside ? selection : null };
}

/**
 * The target of the "deeper" key: towards the selection, or the block under
 * the pointer when nothing is selected. A selection without a block on the
 * map goes by its ancestors; the members of the chain of the shown folder
 * are skipped (they show the same map), so a selection in that chain has no
 * target.
 */
export function deeperTarget(
  state: {
    layout: TreemapLayout | null;
    current: NodeInfo | null;
    selection: number | null;
    selectionInfo: NodeInfo | null;
    hover: { slot: number; source: "map" | "list" } | null;
  },
): Descent | null {
  const { layout, current, selection, selectionInfo, hover } = state;
  if (!current) return null;
  if (selection !== null) {
    const slot = layout?.slotOf.get(selection) ?? -1;
    if (layout && slot > 0) return descentTo(layout, slot, selection);
    if (selectionInfo?.id !== selection) return null;
    const at = selectionInfo.ancestors.findIndex((a) => a.id === current.id);
    if (at < 0) return null;
    const same = new Set(layout?.chains.get(current.id) ?? []);
    const next = selectionInfo.ancestors.slice(at + 1).find((a) => !same.has(a.id));
    if (next) return { id: next.id, keep: selection };
    return selectionInfo.kind === Kind.Dir && !same.has(selection) ? { id: selection, keep: null } : null;
  }
  if (layout && hover?.source === "map" && hover.slot > 0 && hover.slot < layout.count) return descentTo(layout, hover.slot, null);
  return null;
}

/**
 * The target of "select the holder": the folder that holds the selection,
 * inside the shown folder. Null when nothing is selected or the holder is the
 * shown folder itself.
 */
export function holderTarget(state: {
  layout: TreemapLayout | null;
  current: NodeInfo | null;
  selection: number | null;
  selectionInfo: NodeInfo | null;
}): number | null {
  const { layout, current, selection, selectionInfo } = state;
  if (selection === null || !current) return null;
  const slot = layout?.slotOf.get(selection) ?? -1;
  if (layout && slot > 0) {
    const parent = layout.parent[slot]!;
    return parent > 0 ? layout.id[parent]! : null;
  }
  if (selectionInfo?.id !== selection) return null;
  const parent = selectionInfo.ancestors.at(-1);
  return parent && parent.id !== current.id && selectionInfo.ancestors.some((a) => a.id === current.id) ? parent.id : null;
}

/**
 * A folder shows the same map as its child folder when that child is all it
 * holds (the map draws such a chain as one block): no file and no other
 * folder beside it. The counts of the whole subtree tell it exactly.
 */
export function sameMap(parent: NodeInfo, child: NodeInfo): boolean {
  return child.kind === Kind.Dir && parent.files === child.files && parent.dirs === child.dirs + 1;
}

/**
 * The target of "up": the nearest folder above the shown one whose map
 * differs from it. A parent that holds only the shown folder (a chain) is
 * passed by; the scan root is the last stop. Null at the scan root.
 */
export async function upTarget(current: NodeInfo, get: (id: number) => Promise<NodeInfo>): Promise<number | null> {
  let child = current;
  for (let i = current.ancestors.length - 1; i >= 0; i--) {
    const id = current.ancestors[i]!.id;
    if (i === 0) return id;
    const parent = await get(id);
    if (!sameMap(parent, child)) return id;
    child = parent;
  }
  return null;
}

/**
 * Where a floating menu goes: right of and below the point; flipped to the
 * left or above when it does not fit there; always inside the window.
 */
export function placeMenu(
  at: { x: number; y: number },
  box: { width: number; height: number },
  view: { width: number; height: number },
  margin = 4,
): { left: number; top: number } {
  const fit = (p: number, size: number, limit: number) => {
    if (p + size <= limit - margin) return p;
    if (p - size >= margin) return p - size;
    return Math.max(margin, limit - margin - size);
  };
  return { left: fit(at.x, box.width, view.width), top: fit(at.y, box.height, view.height) };
}
