import type { SetView } from "../api/set.ts";
import { Kind, type Ancestor, type NodeInfo } from "../api/types.ts";
import { formatDate } from "../format/dates.ts";
import { formatFigure, formatSize, formatShare } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import type { AppState } from "../state/app-state.ts";
import { entityName, placesById } from "./entity.ts";
import { placeOf, type TreemapLayout } from "./layout.ts";
import { placeState, stateWords, type SetSign } from "./setstate.ts";

/** The entity of a place in the locator: a quiet tag after the name, and a hint with its size. */
export interface LocatorTag {
  text: string;
  hint: string;
}

/** One folder of the path in the locator line. */
export interface LocatorSegment {
  text: string;
  /** The node to go to; null for folders above the scan root, which are not in the tree. */
  id: number | null;
  /** A "/" goes before the segment (not after a root that is "/" itself). */
  sep: boolean;
  /** A click does something: `act` says what. */
  link: boolean;
  /** go: a folder above the shown one opens on one click; select: a node in the shown folder is selected (a double click enters it). */
  act: LocatorAct;
  /** The selected item, marked in the overprint red as on the map. */
  selected: boolean;
  /** The entity when the folder is a place. */
  tag: LocatorTag | null;
}

export type LocatorAct = "go" | "select" | null;

export interface LocatorName {
  text: string;
  id: number | null;
  sep: boolean;
  isDir: boolean;
  link: boolean;
  act: LocatorAct;
  selected: boolean;
  tag: LocatorTag | null;
}

/** The state of an item in the delete set with its words; a folder outside the set that holds members has the inside mark. */
export interface PathSetState {
  sign: SetSign;
  inside: boolean;
  words: string;
}

/**
 * The path line: the path of the thing in focus, its name, its size and its
 * facts. hover: the item under the pointer on the map; pinned: the
 * selection while the pointer is off the map; place: the shown folder.
 */
export interface LocatorModel {
  mode: "place" | "hover" | "pinned";
  segments: LocatorSegment[];
  name: LocatorName;
  size: string;
  /** The node that `size` is of; null with no size. */
  sizeId: number | null;
  /** The state in the delete set, or null when the set does not touch the item. */
  set: PathSetState | null;
  /** "changed 3 Dec 2026" of a file, "last change inside 3 Dec 2026" of a folder; empty when not known. */
  date: string;
  /** The full path, for the hint. */
  path: string;
}

/** "/Users/x" gives ["Users", "x"]; "/" gives []. */
export function pathParts(path: string): string[] {
  const normal = windowsPath(path) ? path.replaceAll("\\", "/") : path;
  const parts = normal.split("/").filter(Boolean);
  if (normal.startsWith("//") && parts.length) parts[0] = "//" + parts[0];
  return parts;
}

/** Drive roots and UNC hosts provide their own prefix. A POSIX name may contain a literal backslash. */
function windowsPath(path: string): boolean {
  return /^(?:[a-z]:[\\/]|[\\/]{2}[^\\/])/i.test(path);
}

/**
 * The folders from the top of the disk to a node, the node included. The
 * root of the scan is one node whose name is its whole path, so its parts
 * above it have no node.
 */
export function nodeTrail(node: NodeInfo): { text: string; id: number | null }[] {
  const items: Ancestor[] = [...node.ancestors, { id: node.id, name: node.name }];
  const root = items[0]!;
  const parts = pathParts(root.name);
  const out: { text: string; id: number | null }[] = parts.map((text) => ({ text: safeText(text), id: null }));
  if (out.length === 0) out.push({ text: "/", id: root.id });
  else out[out.length - 1]!.id = root.id;
  for (const a of items.slice(1)) out.push({ text: safeText(a.name), id: a.id });
  return out;
}

type TagOf = (id: number | null) => LocatorTag | null;

/**
 * What a click on each node of a trail does: the folders above the shown
 * one open; a node inside it (and the shown folder, while something else is
 * selected) is selected. On sheet II, or for a trail outside the shown
 * folder, every folder but the shown one opens.
 */
function actsOf(state: AppState, trail: readonly { id: number | null }[]): LocatorAct[] {
  const currentId = state.current!.id;
  const at = state.sheet === "set" ? -1 : trail.findIndex((t) => t.id === currentId);
  return trail.map((t, i) => {
    if (t.id === null) return null;
    if (at < 0) return t.id !== currentId ? "go" : null;
    if (i < at) return "go";
    if (i > at) return "select";
    return state.selection !== null ? "select" : null;
  });
}

function segmentsOf(
  trail: readonly { text: string; id: number | null }[],
  acts: readonly LocatorAct[],
  selection: number | null,
  tagOf: TagOf,
  leadingSlash: boolean,
): LocatorSegment[] {
  return trail.map((t, i) => ({
    text: t.text,
    id: t.id,
    sep: t.text !== "/" && (i === 0 ? leadingSlash : trail[i - 1]!.text !== "/"),
    link: acts[i] !== null,
    act: acts[i]!,
    selected: t.id !== null && t.id === selection,
    tag: tagOf(t.id),
  }));
}

/** The tags of the places on the path of a node; the members of a chain below it from the map. */
function tagsOf(info: NodeInfo, layout: TreemapLayout | null): TagOf {
  const places = placesById(info);
  return (id) => {
    if (id === null) return null;
    const own = places.get(id);
    // A place of an untitled rule is named by its folder name, which the line shows already.
    if (own?.untitled && !own.entity) return null;
    if (own) return { text: entityName(own), hint: `${entityName(own)} · ${formatSize(own.entity?.total ?? own.allocated)}` };
    const place = layout ? placeOf(layout, id) : undefined;
    if (!place) return null;
    const named = layout!.entities.get(id);
    if (named) return { text: named.name, hint: `${named.name} · ${formatSize(named.total)}` };
    if (place.untitled) return null;
    const value = layout!.values.get(id);
    return { text: entityName(place), hint: value === undefined ? entityName(place) : `${entityName(place)} · ${formatSize(value)}` };
  };
}

/** The line for a node: its path and its name; the names of a collapsed chain follow the node. */
function lineOf(
  state: AppState,
  info: NodeInfo,
  mode: LocatorModel["mode"],
  extra: readonly { text: string; id: number }[] = [],
  small = false,
): LocatorModel {
  const trail = [...nodeTrail(info), ...extra];
  const acts = actsOf(state, small ? [...trail, { id: null }] : trail);
  const last = small ? { text: "small items", id: null } : trail.pop()!;
  const lastAct = acts.pop() ?? null;
  const tagOf = tagsOf(info, extra.length > 0 ? state.layout : null);
  const leadingSlash = !windowsPath(info.path);
  const segments = segmentsOf(trail, acts, state.selection, tagOf, leadingSlash);
  const isDir = !small && info.kind === Kind.Dir;
  const before = trail.length > 0 ? trail[trail.length - 1]!.text : "";
  const base = info.path.endsWith("/") ? info.path.slice(0, -1) : info.path;
  // On the trail the size and the set state are of the selected folder, not of the item below it.
  const sel = state.selectionInfo;
  const sized = mode === "pinned" && sel && sel.id === state.selection && sel.id !== info.id ? sel : info;
  return {
    mode,
    segments,
    name: {
      text: !leadingSlash && !trail.length && /^[a-z]:$/i.test(last.text) ? last.text + "/" : last.text,
      id: last.id,
      sep: last.text !== "/" && (trail.length ? before !== "/" : leadingSlash),
      isDir,
      link: lastAct !== null,
      act: lastAct,
      selected: last.id !== null && last.id === state.selection,
      tag: tagOf(last.id),
    },
    size: small || sized.notEntered ? "" : formatFigure(sized.allocated),
    sizeId: small || sized.notEntered ? null : sized.id,
    set: small ? null : pathSetState(state.deleteSet, sized),
    date: small || info.notEntered || info.modified === null ? "" : `${isDir ? "last change inside" : "changed"} ${formatDate(info.modified)}`,
    path: safeText(extra.length > 0 ? [base, ...extra.map((t) => t.text)].join("/") : info.path),
  };
}

/** The line before the first scan has a tree: the root path, with no links and no size. */
function rootLine(root: string): LocatorModel | null {
  const parts = pathParts(root);
  if (parts.length === 0) return null;
  const last = parts.pop()!;
  const leadingSlash = !windowsPath(root);
  const name = !leadingSlash && !parts.length && /^[a-z]:$/i.test(last) ? last + "/" : last;
  return {
    mode: "place",
    segments: parts.map((text, i) => ({ text: safeText(text), id: null, sep: i > 0 || leadingSlash, link: false, act: null, selected: false, tag: null })),
    name: { text: safeText(name), id: null, sep: parts.length > 0 || leadingSlash, isDir: true, link: false, act: null, selected: false, tag: null },
    size: "",
    sizeId: null,
    set: null,
    date: "",
    path: safeText(root),
  };
}

/** What the delete set does to a node: removes it as a member or with its folder, keeps it, or holds places inside it. */
export function pathSetState(set: SetView | null, node: NodeInfo): PathSetState | null {
  const place = placeState(set, node.path);
  if (place.sign === "none" && !place.inside) return null;
  return { sign: place.sign, inside: place.inside !== null, words: stateWords(place) };
}

/** What the path line is about: a node, how it got there, and the names of a collapsed chain below it. */
export interface LocatorSubject {
  info: NodeInfo;
  mode: LocatorModel["mode"];
  extra: { text: string; id: number }[];
  /** The "small items" block of the folder `info`. */
  small: boolean;
}

/**
 * The subject of the path line, or "pending" while the details of the item
 * under the pointer are on the way (the view then keeps the line it shows).
 * The item under the pointer comes first, then the selection, then the shown folder.
 */
export function locatorSubject(state: AppState): LocatorSubject | "pending" | null {
  const { current, hover, hoverInfo, layout, selection, selectionInfo } = state;
  if (!current) return null;
  const subject = (info: NodeInfo, mode: LocatorModel["mode"], extra: LocatorSubject["extra"] = [], small = false): LocatorSubject => ({ info, mode, extra, small });
  if (hover?.source === "list" && hover.row) return hoverInfo?.id === hover.id ? subject(hoverInfo, "hover") : "pending";
  if (hover?.source === "map" && layout && hover.slot === 0 && layout.rootId === current.id) return subject(current, "hover");
  if (hover?.source === "map" && layout && hover.slot > 0 && hover.slot < layout.count) {
    const slot = hover.slot;
    if (!hoverInfo) return "pending";
    if (layout.kind[slot] === Kind.Other) {
      const parent = layout.id[layout.parent[slot]!]!;
      return hoverInfo.id === parent ? subject(hoverInfo, "hover", [], true) : "pending";
    }
    if (hoverInfo.id !== hover.id) return "pending";
    const extra: { text: string; id: number }[] = [];
    for (const m of layout.chains.get(hover.id) ?? []) {
      const name = layout.labels.get(m);
      if (name === undefined) break;
      extra.push({ text: name, id: m });
    }
    return subject(hoverInfo, "hover", extra);
  }
  if (state.aggregate?.layout === layout && state.aggregate) {
    return state.aggregate.parent ? subject(state.aggregate.parent, "pinned", [], true) : "pending";
  }
  if (selection !== null) {
    if (selectionInfo?.id !== selection) return "pending";
    // The line keeps the way back down to the item at the end of the trail; the selection is marked in it.
    const trail = state.trail;
    if (trail && trail.id !== selection && trail.scanId === selectionInfo.scanId && trail.ancestors.some((a) => a.id === selection)) {
      return subject(trail, "pinned");
    }
    return subject(selectionInfo, "pinned");
  }
  return subject(current, "place");
}

/** The line of a subject in a state: the marks and the clicks follow the state. */
export function subjectLine(state: AppState, s: LocatorSubject): LocatorModel {
  const line = lineOf(state, s.info, s.mode, s.extra, s.small);
  const slot = s.mode === "hover" ? state.hover?.slot : state.aggregate?.slot;
  const L = state.layout;
  if (s.small && L && slot !== undefined && slot > 0 && L.kind[slot] === Kind.Other) {
    line.size = `${formatShare(L.w[slot]! * L.h[slot]!, L.width * L.height)} of map`;
  }
  return line;
}

/** The path line for a state, or "pending" (see locatorSubject). */
export function locatorModel(state: AppState): LocatorModel | "pending" | null {
  if (!state.current) return state.phase === "waiting" ? rootLine(state.status?.rootPath ?? "") : null;
  const s = locatorSubject(state);
  return s === "pending" || s === null ? s : subjectLine(state, s);
}

/**
 * While the pointer is on the path (or on its way there from the map),
 * the line keeps the chain it shows when the new subject lies on that chain:
 * the pointer leaving the map, a click on a folder of the line (it selects
 * it), the selection going up, a hover of a folder of the line. Only a chain
 * to an item is kept, on the same shown folder; a new subject elsewhere, or
 * the pointer on the map again, shows as usual.
 */
export function keepsChain(state: AppState, shown: LocatorSubject, next: LocatorSubject | null): boolean {
  const current = state.current;
  if (!current || !next || shown.mode === "place" || next.mode === "hover") return false;
  if (shown.info.scanId !== current.scanId) return false;
  const chain = new Set([...shown.info.ancestors.map((a) => a.id), shown.info.id, ...shown.extra.map((e) => e.id)]);
  return chain.has(current.id) && chain.has(next.info.id);
}
