import type { Place } from "../api/rules.ts";
import type { NodeInfo } from "../api/types.ts";
import { displayName, isHashName, nodeName, safeText } from "../format/names.ts";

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

/** The folder name of a place at or above the node (the last part for the scan root); empty when not on the way. */
export function placeFolderName(info: NodeInfo, id: number): string {
  if (id === info.id) return nodeName(info);
  const at = info.ancestors.findIndex((a) => a.id === id);
  return at < 0 ? "" : displayName(info.ancestors[at]!.name, at === 0);
}

/** The places of a node by id: for the tags of the locator and the names of the chain menu. */
export function placesById(info: NodeInfo | null | undefined): Map<number, Place> {
  const places = info?.rules?.state === "ready" ? info.rules.places : [];
  return new Map(places.map((p) => [p.id, p]));
}
