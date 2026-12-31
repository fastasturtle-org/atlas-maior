import type { SetView } from "../api/set.ts";
import { formatFigure, plural } from "../format/format.ts";

/** The state of a place in the delete set: a member, under a member, kept (a kept item or under one), or none. */
export type SetSign = "in" | "through" | "kept" | "none";

/** The member or the kept item nearest above a place (or the place itself): it decides the state. */
export interface SetDecider {
  kind: "member" | "kept";
  entry: number;
  path: string;
}

export interface PlaceState {
  sign: SetSign;
  decider: SetDecider | null;
  /** The decider is the place itself. */
  own: boolean;
  /** A folder outside the set that holds members: how many, and their size. */
  inside: { count: number; bytes: number } | null;
}

/** What the one toggle does to a place, by its state. */
export type SetMove =
  | { kind: "add" }
  | { kind: "remove"; entry: number }
  | { kind: "keep" }
  | { kind: "unkeep"; entry: number }
  /** Under a kept item: no change; the kept item above decides. */
  | { kind: "under-kept"; entry: number; keptPath: string };

/** The words of each state, the same in every view. */
export const SET_WORDS: Record<SetSign, string> = {
  in: "marked to delete",
  through: "marked to delete with its folder",
  kept: "excluded",
  none: "not marked to delete",
};

export function capital(text: string): string {
  return text.charAt(0).toUpperCase() + text.slice(1);
}

interface SetIndex {
  paused: boolean;
  deciders: Map<string, SetDecider>;
  inside: Map<string, { count: number; bytes: number }>;
}

const indexes = new WeakMap<SetView, SetIndex>();

export function hasPausedMarks(set: SetView | null): boolean {
  return set !== null && indexOf(set).paused;
}

function trimSlash(path: string): string {
  return path.length > 1 && path.endsWith("/") ? path.slice(0, -1) : path;
}

/** The folders above a path, nearest first: "/a/b/c" gives "/a/b", "/a", "/". */
function* above(path: string): Generator<string> {
  let p = trimSlash(path);
  while (p.length > 1) {
    const cut = p.lastIndexOf("/");
    if (cut < 0) return;
    p = cut === 0 ? "/" : p.slice(0, cut);
    yield p;
  }
}

/** One pass over the set body: members and kept items by path, and the members inside each folder above them. */
function indexOf(set: SetView): SetIndex {
  let index = indexes.get(set);
  if (index) return index;
  index = { paused: false, deciders: new Map(), inside: new Map() };
  for (const m of set.members) {
    if (m.pausedId !== undefined) {
      index.paused = true;
      continue;
    }
    index.deciders.set(trimSlash(m.path), { kind: "member", entry: m.entry, path: m.path });
    for (const k of m.kept) index.deciders.set(trimSlash(k.path), { kind: "kept", entry: k.entry, path: k.path });
    if (m.id === null) continue;
    for (const folder of above(m.path)) {
      const sum = index.inside.get(folder) ?? { count: 0, bytes: 0 };
      sum.count++;
      sum.bytes += m.allocated;
      index.inside.set(folder, sum);
    }
  }
  indexes.set(set, index);
  return index;
}

const NONE: PlaceState = { sign: "none", decider: null, own: false, inside: null };

/** The state of the place at an absolute path, from the set body alone. */
export function placeState(set: SetView | null, path: string): PlaceState {
  if (!set || set.members.length === 0) return NONE;
  const index = indexOf(set);
  const own = trimSlash(path);
  let decider = index.deciders.get(own) ?? null;
  const isOwn = decider !== null;
  if (!decider) {
    for (const folder of above(own)) {
      decider = index.deciders.get(folder) ?? null;
      if (decider) break;
    }
  }
  if (!decider) {
    const inside = index.inside.get(own) ?? null;
    return inside ? { ...NONE, inside: { ...inside } } : NONE;
  }
  const sign: SetSign = decider.kind === "kept" ? "kept" : isOwn ? "in" : "through";
  return { sign, decider, own: isOwn, inside: null };
}

export function setMove(state: PlaceState): SetMove {
  const d = state.decider;
  if (!d) return { kind: "add" };
  if (d.kind === "member") return state.own ? { kind: "remove", entry: d.entry } : { kind: "keep" };
  return state.own ? { kind: "unkeep", entry: d.entry } : { kind: "under-kept", entry: d.entry, keptPath: d.path };
}

/** The words of the toggle for a place, as the menus and the command list offer it; null under a kept item. */
export function moveWords(move: SetMove, name: string): string | null {
  switch (move.kind) {
    case "add":
      return `Mark ${name} to delete`;
    case "remove":
      return `Unmark ${name}`;
    case "keep":
      return `Exclude ${name}`;
    case "unkeep":
      return `Mark ${name} to delete`;
    case "under-kept":
      return null;
  }
}

/** The words of the toggle without the name of the place, for a sign that stands next to the name; null under a kept item. */
export function moveLabel(move: SetMove): string | null {
  switch (move.kind) {
    case "add":
    case "unkeep":
      return "Mark to delete";
    case "remove":
      return "Unmark";
    case "keep":
      return "Exclude";
    case "under-kept":
      return null;
  }
}

/** "2 items marked to delete inside, 3.3 GB". */
export function insideText(inside: { count: number; bytes: number }): string {
  return `${plural(inside.count, "item", "items")} marked to delete inside, ${formatFigure(inside.bytes)}`;
}

/** The words of a state: the hint of the inside mark for a folder that holds members. */
export function stateWords(state: PlaceState): string {
  return state.inside ? insideText(state.inside) : SET_WORDS[state.sign];
}

/** The absolute path of a child of a folder. */
export function childPath(folder: string, name: string): string {
  return folder.endsWith("/") ? `${folder}${name}` : `${folder}/${name}`;
}
