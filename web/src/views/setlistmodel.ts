import type { MemberProgress, SetMember } from "../api/set.ts";
import { canReview } from "../api/types.ts";
import { formatCount, formatFigure, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { visibleMap } from "../model/camera.ts";
import { nativePath } from "../model/platform.ts";
import { belowRoot } from "../model/rules.ts";
import { ROOT_ID, staleSetMap } from "../model/setsheet.ts";
import { hasPausedMarks } from "../model/setstate.ts";
import { canDeleteSet, hostName, isScanning, removalPending, type AppState } from "../state/app-state.ts";
import { deleteOutcome, reviewPhase, reviewUnavailable, type DeleteOutcome, type ReviewPhase } from "./setmodel.ts";
import { mapReference, NO_REFERENCE, sheetGrid } from "./sheetframe.ts";

const REVIEW_ONLY_TEXT = "Review only. File deletion is off for this session.";
const PAUSED_MARKS_TEXT = "Review or unmark paused items before deleting.";
const EMPTY_SET_TEXT = "Nothing is marked to delete. Press M on a file or folder, or Shift-click it on the map.";

/** A place this large, or with this many files, gets a warning in the review. */
const LARGE_BYTES = 10e9;
const MANY_FILES = 100_000;

export type SetSort = "place" | "reason" | "size";

export interface SetListRow {
  entry: number;
  id: number | null;
  /** A paused mark can open its replacement but has no marked block. */
  pausedId?: number;
  /** The absolute path, for the sign. */
  path: string;
  /** Segments below the scan root, for a block represented by its containing folder. */
  segments: string[];
  /** The folders inside the group (quiet) and the name (strong). */
  folder: string;
  name: string;
  reason: string;
  size: string;
  bytes: number;
  /** The grid cell of the block on the map, or of the block that holds a small place; a dash for a gone place. */
  ref: string;
  gone: boolean;
  /** The state of the item while a delete of the marks runs: waiting, deleting, deleted… */
  work: string | null;
  /** After a delete: why the item is still in the list ("left from the last delete: …"). */
  left: string | null;
  warnings: string[];
  kept: { entry: number; id: number | null; path: string; folder: string; name: string; size: string; gone: boolean; warning: string | null; paused?: boolean }[];
}

export interface SetListGroup {
  /** Null for the one list sorted by size. */
  head: string | null;
  count: string;
  size: string;
  bytes: number;
  rows: SetListRow[];
}

export interface SetListModel {
  note: string | null;
  off: boolean;
  empty: boolean;
  groups: SetListGroup[];
  warnings: string[];
  canEdit: boolean;
  canDelete: boolean;
  /** "Delete 28 items · 7.12 GB…" */
  deleteText: string;
  /** The dialog, the progress, a cancel or a refusal, at the foot; null with a result. */
  phase: ReviewPhase | null;
  /** The result of the last delete, at the top, until the marks change. */
  outcome: DeleteOutcome | null;
}

function parts(path: string): string[] {
  return path.split("/").filter((s) => s.length > 0);
}

/** The folders that all paths share at their start. */
function common(lists: readonly string[][]): string[] {
  if (lists.length === 0) return [];
  const out: string[] = [];
  for (let i = 0; ; i++) {
    const s = lists[0]![i];
    if (s === undefined || lists.some((l) => l[i] !== s)) return out;
    out.push(s);
  }
}

const WORK_WORDS: Record<MemberProgress["state"], string> = {
  waiting: "waiting",
  removing: "deleting",
  removed: "deleted",
  skipped: "skipped",
  failed: "failed",
  not_reached: "not reached",
};

/** The server already supplies the affected name, reason and next action. */
function changeWarning(reason: string): string {
  const text = safeText(reason).trimEnd();
  return /[.!?]$/.test(text) ? text : text + ".";
}

function rowWarnings(m: SetMember): string[] {
  if (m.pausedId !== undefined) return [safeText(m.changed ?? PAUSED_MARKS_TEXT)];
  const gone = m.id === null;
  const out: string[] = [];
  if (gone) return out;
  if (m.ownerReviewed) out.push("Owned by another user or group.");
  if (m.kept.some((k) => k.unsure)) out.push("An excluded item here cannot be checked safely, so this folder is skipped.");
  else if (m.kept.some((k) => k.changed)) out.push("An excluded item changed on disk, so this folder is skipped.");
  else if (m.changed) out.push(changeWarning(m.changed));
  if (m.kept.some((k) => k.id === null)) out.push("An excluded item is not in the last scan: all the rest of this folder will be deleted.");
  if (m.allocated >= LARGE_BYTES) out.push("Over 10 GB.");
  if (m.files >= MANY_FILES) out.push(`Over 100,000 files: ${formatCount(m.files)}.`);
  return out;
}

/** Capture one projected map and frame grid for a whole list or a camera update. */
export function setListReferences(state: AppState) {
  const layout = state.layout?.rootId === ROOT_ID && !staleSetMap(state) ? visibleMap(state) : null;
  const { viewport } = state;
  const grid = sheetGrid(viewport.width, viewport.height);
  return (id: number | null, segments: string[]) =>
    id === null ? NO_REFERENCE : mapReference(layout, id, viewport, segments, grid);
}

/**
 * The list of the set on sheet II. By place: groups by the folder right under
 * the scan root, with the inner folders all their rows share, largest group
 * first, rows largest first. By kind: groups by the rule title or file kind. By size: one
 * list. Gone places come last in their group.
 */
export function setListModel(state: AppState, sort: SetSort): SetListModel {
  const set = state.deleteSet;
  const root = state.status?.rootPath ?? "";
  const separator = nativePath("/", state.status);
  const folder = (names: string[]) => names.length ? safeText(names.join(separator)) + separator : "";
  const off = !!state.reviewError || (state.status !== null && !canReview(state.status));
  const runs = removalPending(state);
  const reference = setListReferences(state);
  const work = new Map(runs ? (state.setDeletion?.progress?.members ?? []).map((p) => [p.path, WORK_WORDS[p.state]]) : []);
  const outcome = deleteOutcome(state.setDeletion, root, isScanning(state), state.status);
  const rows = (set?.members ?? []).map((m): SetListRow => {
    const rel = parts(belowRoot(m.path, root));
    const paused = m.pausedId !== undefined;
    const gone = m.id === null && !paused;
    return {
      entry: m.entry,
      id: m.id,
      ...(paused ? { pausedId: m.pausedId } : {}),
      path: m.path,
      segments: rel,
      folder: "",
      name: safeText(rel.at(-1) ?? m.path) + (m.isDir ? separator : ""),
      reason: paused ? "Paused" : m.rule && !m.rule.untitled ? safeText(m.rule.title) : m.isDir ? "Folder" : "File",
      size: paused ? "–" : gone ? "gone" : formatFigure(m.allocated),
      bytes: gone ? 0 : m.allocated,
      ref: reference(m.id, rel),
      gone,
      work: work.get(m.path) ?? null,
      left: outcome?.left.get(m.path) ?? null,
      warnings: rowWarnings(m),
      kept: m.kept.map((k) => {
        const kr = parts(belowRoot(k.path, m.path));
        const warning = k.unsure || k.changed;
        return {
          entry: k.entry,
          ...(paused ? { paused: true } : {}),
          id: k.id,
          path: k.path,
          folder: folder(kr.slice(0, -1)),
          name: safeText(kr.at(-1) ?? k.path),
          size: k.id === null ? "gone" : formatFigure(k.allocated),
          gone: k.id === null,
          warning: warning ? changeWarning(warning) : null,
        };
      }),
    };
  });
  const bySize = (a: { bytes: number; gone: boolean }, b: { bytes: number; gone: boolean }) => Number(a.gone) - Number(b.gone) || b.bytes - a.bytes;
  const groupOf = (head: string | null, list: typeof rows): SetListGroup => {
    const bytes = list.reduce((sum, r) => sum + r.bytes, 0);
    return { head, count: plural(list.length, "item", "items"), size: formatFigure(bytes), bytes, rows: list.sort(bySize) };
  };
  let groups: SetListGroup[];
  if (sort === "size") {
    for (const r of rows) r.folder = folder(r.segments.slice(0, -1));
    groups = rows.length ? [groupOf(null, rows)] : [];
  } else {
    const by = new Map<string, typeof rows>();
    for (const r of rows) {
      const key = sort === "reason" ? r.reason : r.segments.length > 1 ? r.segments[0]! : "";
      const list = by.get(key);
      if (list) list.push(r);
      else by.set(key, [r]);
    }
    groups = [...by].map(([key, list]) => {
      if (sort === "reason") {
        for (const r of list) r.folder = folder(r.segments.slice(0, -1));
        return groupOf(key, list);
      }
      const shared = common(list.map((r) => r.segments.slice(0, -1)));
      for (const r of list) {
        const inner = r.segments.slice(shared.length, -1);
        r.folder = folder(inner);
      }
      return groupOf(folder(shared.length ? shared : [parts(root).at(-1) ?? ""]), list);
    });
  }
  if (sort !== "size") groups.sort((a, b) => b.bytes - a.bytes || (a.head ?? "").localeCompare(b.head ?? ""));
  const present = set?.present ?? 0;
  const paused = hasPausedMarks(set);
  return {
    note: setSheetNote(state),
    off,
    empty: !off && (set?.places ?? 0) === 0,
    groups,
    warnings: [...(paused ? [PAUSED_MARKS_TEXT] : []), ...(set?.warnings ?? []).map(safeText)],
    canEdit: !off && !runs,
    canDelete: canDeleteSet(state),
    deleteText: paused ? "Deletion paused" : `Delete ${plural(present, "item", "items")} · ${formatFigure(set?.allocated ?? 0)}…`,
    phase: state.setDeletion && !outcome ? reviewPhase(state.setDeletion, root, hostName(state)) : null,
    outcome,
  };
}

/** Why sheet II has no place to show: delete off, or an empty set; its one home is the column of the list. */
function setSheetNote(state: AppState): string | null {
  if (state.sheet !== "set" || state.phase !== "ready" || !state.status) return null;
  if (!canReview(state.status)) return reviewUnavailable(state.status);
  if (state.reviewError) return state.reviewError;
  const places = state.deleteSet ? state.deleteSet.places : state.status.set?.places;
  if (!state.status.deleteEnabled) return places === 0 ? `${REVIEW_ONLY_TEXT} Press M to mark an item.` : REVIEW_ONLY_TEXT;
  return places === 0 ? EMPTY_SET_TEXT : null;
}
