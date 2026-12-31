/** The figures of the place block of the right column: name, size, facts, dates, the disk and the delete line. */
import { Kind, type NodeInfo, type ScanStatus, type Volume } from "../api/types.ts";
import { formatDate, formatDateAge } from "../format/dates.ts";
import { formatCount, formatFigure, formatShare, plural } from "../format/format.ts";
import { nodeName, safeText } from "../format/names.ts";
import { folderReadProblem, linuxServer, NOT_SCANNED, systemMount } from "../model/cross.ts";
import { entityName, needsCaption, placesById } from "../model/entity.ts";
import { nativePath } from "../model/platform.ts";
import { hostName, removalPending, type AppState, type Deletion } from "../state/app-state.ts";
import { confirmText } from "../model/hosts.ts";

/** A date under the facts: "Created" and "3 Dec 2026"; a time that is not known gives no row. */
export interface DateRow {
  key: string;
  value: string;
}

/** Created, and modified (for a folder: the last change of any file inside it). */
export function dateRows(info: NodeInfo, now: number = Date.now()): DateRow[] {
  const rows: DateRow[] = [];
  if (info.created !== null) rows.push({ key: "Created", value: formatDate(info.created) });
  if (info.modified !== null) {
    rows.push({ key: info.kind === Kind.Dir ? "Last change inside" : "Modified", value: formatDateAge(info.modified, now) });
  }
  return rows;
}

/** Map, other used and free partition a volume. The set overlaps the first two. */
export interface DiskSplit {
  place: number;
  other: number;
  set: number;
  free: number;
}

/**
 * Free space keeps its true width. Both the set and map take at most the
 * used space: hard links and clones can make a scan larger than the space it uses.
 * A place inside the set (or the other way round) is not counted twice in the width.
 */
export function diskSplit(volume: Volume, placeBytes: number, setBytes = 0): DiskSplit {
  const free = Math.max(0, Math.min(volume.free, volume.total));
  const used = volume.total - free;
  const set = Math.max(0, Math.min(setBytes, used));
  const place = Math.max(0, Math.min(placeBytes, used));
  return { place: place / volume.total, other: (used - place) / volume.total, set: set / volume.total, free: free / volume.total };
}

/** The disk of the scan, split for the folder open on the map. */
export interface DiskModel extends DiskSplit {
  /** "33.5 GB" and "995 GB" */
  freeText: string;
  totalText: string;
  /** The part that the delete set will free, "12.4 GB". */
  setText: string;
  /** The hint of the bar. */
  title: string;
}

export function diskModel(status: ScanStatus | null, placeBytes: number, setBytes = 0): DiskModel | null {
  const volume = status?.volume;
  if (!volume || !(volume.total > 0)) return null;
  const split = diskSplit(volume, placeBytes, setBytes);
  const bytes = (f: number) => formatFigure(f * volume.total);
  const set = split.set > 0 ? ` · marked to delete ${bytes(split.set)}` : "";
  return {
    ...split,
    freeText: bytes(split.free),
    totalText: formatFigure(volume.total),
    setText: bytes(split.set),
    title: `On map ${bytes(split.place)} · other used ${bytes(split.other)}${set} · free ${bytes(split.free)} of ${formatFigure(volume.total)}`,
  };
}

/** The selected place (or the shown folder when nothing is selected): the head of the right column. */
export interface PlaceModel {
  id: number;
  isDir: boolean;
  /** "cache/": the name on disk, a folder with a slash. */
  name: string;
  /** "3.29 GB"; empty for a folder that the scan did not enter. */
  size: string;
  /** Share of the shown folder, files and folders (a file: its type and logical size). */
  facts: string[];
  dates: DateRow[];
  /** Only a skipped mount may be added, and only on the scan that supplied its node. */
  mountScanId?: number;
  /** A known system mount point: what it is, in place of the scan advice. */
  about: string | null;
}

/** Splits "1.94 GB" into figure and unit. */
export function figureParts(bytes: number): { value: string; unit: string } {
  const [value, unit] = formatFigure(bytes).split(" ");
  return { value: value ?? "", unit: unit ?? "" };
}

const OTHER_TYPES = "Other types";

/** Labels in the file details, keyed by the exact names returned by /groups. */
export const GROUP_LABELS: ReadonlyMap<string, string> = new Map([
  ["other", OTHER_TYPES],
  ["images", "Images"],
  ["audio and video", "Audio, video"],
  ["archives", "Archives"],
  ["documents", "Documents"],
  ["source code", "Source code"],
  ["build output", "Build output"],
  ["applications and binaries", "Apps, binaries"],
  ["disk images and VM", "Disk images, VMs"],
  ["data and databases", "Data, databases"],
  ["caches and indexes", "Caches, indexes"],
  ["packages and dependencies", "Packages"],
]);

function groupNameOf(state: AppState, info: NodeInfo): string {
  const slot = state.layout?.slotOf.get(info.id);
  let group = slot !== undefined ? state.layout!.group[slot]! : -1;
  if (group < 0) group = state.children?.items.find((c) => c.id === info.id)?.group ?? -1;
  if (group < 0) return "Other type";
  const name = state.groups.get(group);
  return GROUP_LABELS.get(name ?? "") ?? OTHER_TYPES;
}

/** The place the panel shows: the selection once its details are here, or the shown folder. */
export function shownPlace(state: AppState): NodeInfo | null {
  if (state.aggregate) return null;
  if (state.selection !== null) return state.selectionInfo?.id === state.selection ? state.selectionInfo : null;
  return state.current;
}

/** The name as the head of the place block and the index: a folder ends in a slash. */
export function placeName(info: NodeInfo): string {
  const name = nodeName(info);
  return info.kind === Kind.Dir && !name.endsWith("/") ? `${name}/` : name;
}

export function placeModel(state: AppState, now: number = Date.now()): PlaceModel | null {
  const info = shownPlace(state);
  if (!info) return null;
  const isDir = info.kind === Kind.Dir;
  let name = placeName(info);
  if (isDir && needsCaption(nodeName(info))) {
    const place = placesById(info).get(info.id);
    const entity = state.layout?.scanId === info.scanId ? state.layout.entities.get(info.id) : null;
    const label = entity ? safeText(entity.name) : place ? entityName(place) : "";
    if (label) name = label;
  }
  if (info.notEntered) {
    const system = systemMount(info.path, linuxServer(state.status));
    if (state.status?.system === "Windows") return { id: info.id, isDir, name, size: "", facts: ["Folder", NOT_SCANNED], dates: [], about: null };
    if (system) return { id: info.id, isDir, name, size: "", facts: ["Folder", "not scanned"], dates: dateRows(info, now), about: system.line };
    return { id: info.id, isDir, name, size: "", facts: ["Folder", NOT_SCANNED], dates: dateRows(info, now), mountScanId: info.scanId, about: null };
  }
  const problem = isDir ? folderReadProblem(state.status, info.path) : null;
  if (problem && !info.files && !info.dirs) {
    return { id: info.id, isDir, name, size: "", facts: ["Folder", problem], dates: [], about: null };
  }
  const current = state.current;
  const facts: string[] = [];
  if (current && current.id !== info.id && info.ancestors.some((a) => a.id === current.id)) {
    facts.push(`${formatShare(info.allocated, current.allocated).replace("%", "\u2009%")} of ${nativePath(nodeName(current), state.status)}`);
  }
  if (isDir) facts.push(plural(info.files, "file", "files"), plural(info.dirs, "folder", "folders"));
  else facts.push(groupNameOf(state, info), `${formatFigure(info.logical)} file size`);
  if (problem) facts.push("Partial listing");
  return { id: info.id, isDir, name, size: formatFigure(info.allocated), facts, dates: dateRows(info, now), about: null };
}

/** One line of plain text, with the name on disk (serif) where it has one. */
export interface DeleteLine {
  before: string;
  name: string | null;
  after: string;
  tone: "quiet" | "error";
  /** The first error messages of a delete that failed in part. */
  details: string[];
}

export interface DeleteModel {
  /** "Delete now…": delete is on, the place of the block may be deleted, no delete runs. */
  canDelete: boolean;
  waiting: boolean;
  line: DeleteLine | null;
}

/**
 * What "Delete now…" deletes: the place of the block (the selection, else the
 * shown folder), as the set toggle; never the scan root. Keep it visible during another removal.
 */
export function deleteCandidate(state: AppState): NodeInfo | null {
  const info = shownPlace(state);
  if (state.status?.deleteEnabled !== true || !info || !info.deletable || info.ancestors.length === 0) return null;
  return info;
}

export function deleteTarget(state: AppState): NodeInfo | null {
  return removalPending(state) ? null : deleteCandidate(state);
}

export function deleteModel(state: AppState): DeleteModel {
  const visible = deleteCandidate(state) !== null;
  const waiting = visible && removalPending(state);
  return { canDelete: visible && !waiting, waiting, line: state.deletion ? deleteLine(state.deletion, hostName(state)) : null };
}

export function deleteLine(d: Deletion, host: string | null = null): DeleteLine {
  const quiet = (before: string, name: string | null = null, after = ""): DeleteLine => ({ before, name, after, tone: "quiet", details: [] });
  const p = d.progress;
  switch (d.phase) {
    case "asking":
    case "confirming":
      return quiet(confirmText(host));
    case "checking":
      return quiet("Checking deletion status…");
    case "unknown":
      return { ...quiet("Deletion status unknown. Rescan before trying again."), tone: "error" };
    case "removing": {
      const files = p ? `${formatCount(p.removed.files)} of ${plural(p.total.files, "file", "files")}` : "";
      const bytes = p ? `, ${formatFigure(p.removed.bytes)} of ${formatFigure(p.total.bytes)}` : "";
      return quiet("Deleting ", safeText(d.name), `: ${files}${bytes}`);
    }
    case "done":
      return quiet("Deleted ", safeText(d.name), p ? `: ${formatFigure(p.removed.bytes)}, ${plural(p.removed.files, "file", "files")}.` : ".");
    case "cancelled":
      return quiet("Cancelled. Nothing was deleted.");
    case "refused":
      return { ...quiet(`Not deleted: ${safeText(d.message ?? "the server refused.")}`), tone: "error" };
    case "failed": {
      if (d.message) return { ...quiet(`Deletion interrupted. ${safeText(d.message)}`), tone: "error" };
      const errors = p?.errors ?? 0;
      const rest = p?.rescan ? " A full scan runs to show what is left." : "";
      return {
        before: `${plural(errors, "item", "items")} could not be deleted from `,
        name: safeText(d.name),
        after: `.${rest}`,
        tone: "error",
        details: (p?.messages ?? []).slice(0, 3).map(safeText),
      };
    }
  }
}

/** The details of the selection are on the way. */
export function selectionPending(state: AppState): boolean {
  return state.selection !== null && state.selectionInfo?.id !== state.selection;
}

/** The size of an item from what the page has already: its row in the index, or its block on the map. */
export function knownSize(state: AppState, id: number): number | null {
  const row = state.children?.items.find((c) => c.id === id);
  if (row) return row.allocated;
  return state.layout?.values.get(id) ?? null;
}

/** How long the place block shows the old item while the details of a new selection load. */
export const STALE_MS = 150;
