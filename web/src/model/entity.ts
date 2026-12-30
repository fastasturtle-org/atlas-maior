import type { Place, PlaceRule } from "../api/rules.ts";
import { Kind, type NodeInfo } from "../api/types.ts";
import { formatSize } from "../format/format.ts";
import { displayName, isHashName, nodeName, safeText } from "../format/names.ts";
import type { TreemapLayout } from "./layout.ts";

/**
 * A place of the rules is an entity: its name is the title of its rule, its
 * size the size of the place. The page names a hash-named folder by its
 * entity, and an item inside a place by the place. A place of a rule without
 * a title of its own (one per folder of ~/Library/Caches) has no entity name:
 * the page names it by its folder name.
 */

/**
 * A name says little when, without one leading ".", it has at most 2
 * characters; or 8 or more, all hex digits or "-", with a digit; or 20 or
 * more letters and digits with at least 3 digits.
 */
export function saysLittle(name: string): boolean {
  const s = name.startsWith(".") ? name.slice(1) : name;
  const n = Array.from(s).length;
  if (n <= 2) return true;
  if (n >= 8 && /^[0-9a-fA-F-]+$/.test(s) && /[0-9]/.test(s)) return true;
  return n >= 20 && /^[A-Za-z0-9]+$/.test(s) && (s.match(/[0-9]/g)?.length ?? 0) >= 3;
}

/** A readable disk name wins over a rule. Dot folders are usually meaningful to the owner. */
export function needsCaption(name: string): boolean {
  return !name || isHashName(name) || (!name.startsWith(".") && saysLittle(name));
}

/** The name of an entity, as the page shows it: the name of a named place, else the rule title; empty for a place of an untitled rule. */
export function entityName(place: { title: string; untitled?: boolean; entity?: { name: string } }): string {
  return place.entity ? safeText(place.entity.name) : place.untitled ? "" : safeText(place.title);
}

/** A tab name: `name` may be cut, `tail` (" · <title>" of a label "both") stays whole. */
export interface TabName {
  name: string;
  tail: string;
  /** The name of a named place: set in its own face, never cut. */
  entity?: boolean;
}

export function tabText(t: TabName): string {
  return t.name + t.tail;
}

/** The tab name of a folder or file by the label of its place; its own name when it is no place. */
export function tabName(name: string, place: PlaceRule | undefined): TabName {
  const plain = { name, tail: "" };
  if (!place || place.untitled) return plain;
  switch (place.label) {
    case "name":
      return plain;
    case "title":
      return { name: entityName(place), tail: "" };
    case "both":
      return { name, tail: ` · ${entityName(place)}` };
    default:
      return saysLittle(name) ? { name: entityName(place), tail: "" } : plain;
  }
}

/** The rect stands for a place: its own node or a member of its chain. */
export function isPlaceSlot(layout: TreemapLayout, slot: number): boolean {
  const id = layout.id[slot]!;
  if (layout.places.has(id)) return true;
  return (layout.chains.get(id) ?? []).some((m) => layout.places.has(m));
}

/**
 * The slot of the nearest folder entity at or above a slot on the map, below
 * the shown folder; -1 when there is none. A file place is named in the
 * tooltip, but takes no veil, outline or tab of its own.
 */
export function entitySlot(layout: TreemapLayout, slot: number): number {
  if (layout.places.size === 0) return -1;
  for (let s = slot; s > 0 && s < layout.count; s = layout.parent[s]!) {
    if (layout.kind[s] === Kind.Dir && isPlaceSlot(layout, s)) return s;
  }
  return -1;
}

/** The folder name of a place at or above the node (the last part for the scan root); empty when not on the way. */
export function placeFolderName(info: NodeInfo, id: number): string {
  if (id === info.id) return nodeName(info);
  const at = info.ancestors.findIndex((a) => a.id === id);
  return at < 0 ? "" : displayName(info.ancestors[at]!.name, at === 0);
}

/**
 * The first line of the tooltip: "in: <entity> · <folder> · <size>" of the
 * nearest entity strictly above the item, with the name of that folder; the
 * entity name when the item is an entity inside none; else empty. `inside`:
 * the item lies inside the node of `info` (the small items of a folder), so
 * that node counts as above it.
 */
export function entityLine(info: NodeInfo, inside = false): string {
  const places = info.rules?.state === "ready" ? info.rules.places : [];
  const above = inside ? places : places.filter((p) => p.id !== info.id);
  const nearest = above.at(-1);
  if (nearest) {
    const folder = placeFolderName(info, nearest.id);
    return ["in: " + (entityName(nearest) || folder), nearest.untitled ? "" : folder, formatSize(nearest.allocated)].filter(Boolean).join(" · ");
  }
  const own = places.find((p) => p.id === info.id);
  return own ? entityName(own) : "";
}

/** The places of a node by id: for the tags of the locator and the names of the chain menu. */
export function placesById(info: NodeInfo | null | undefined): Map<number, Place> {
  const places = info?.rules?.state === "ready" ? info.rules.places : [];
  return new Map(places.map((p) => [p.id, p]));
}
