import type { RemoteStatus } from "./hosts.ts";
import type { NodeRules, RulesSummary } from "./rules.ts";
import type { SetSummary } from "./set.ts";

export const Kind = { File: 0, Dir: 1, Other: 2 } as const;
export type Kind = (typeof Kind)[keyof typeof Kind];

export type Metric = "allocated" | "logical";

/** What the fills of the map show: the containing region or age of the last change. */
export type ColourMode = "place" | "age";

/** Rule revision associated with a map. */
export interface RulesStamp {
  state: "ready" | "matching";
  revision: number;
}

export interface ScanProgress {
  files: number;
  dirs: number;
  allocated: number;
  elapsedMs: number;
  /** While adding one skipped volume the previous map stays readable. */
  mount?: { id: number; path: string };
  /** The likely count of files and folders of this scan; null or absent when the server has no estimate. */
  expected?: ExpectedItems | null;
  /** The live map of this scan (see views/livemap.ts): its revision grows when a block changed. */
  map?: { revision: number; final?: boolean } | null;
}

/** last_scan: the last finished scan of the same root; volume: the used file nodes of the volume. */
export interface ExpectedItems {
  items: number;
  source: "last_scan" | "volume";
}

export interface ReadyScan {
  files: number;
  dirs: number;
  allocated: number;
  logical: number;
  errors: number;
  denied?: number;
  sharedClones?: boolean;
  elapsedMs: number;
  finishedUnixMs: number;
  reader?: "walk" | "mft";
  fallback?: string | null;
  /** Folders on another file system that the scan did not enter: the count of all, the first 100. */
  notEntered?: NotEntered;
  /** Each size includes any nested mounts. Volume counters still describe the original disk. */
  crossedMounts?: { path: string; allocated: number }[];
  /** Complete paths only. The sample can be shorter than the total error count. */
  readErrors?: ReadError[];
}

export interface ReadError {
  path: string;
  kind: "read_dir" | "entry";
  denied: boolean;
}

export type ScanSystem = "macOS" | "Windows" | "Linux";

/** Enforce the sample limits on a remote status as well as on the scanning server. */
export function readErrorSample(value: unknown, total: number): ReadError[] | undefined {
  if (!Array.isArray(value) || !Number.isSafeInteger(total) || total < 1) return undefined;
  const rows: ReadError[] = [];
  const encoder = new TextEncoder();
  let room = 4096;
  for (const item of value.slice(0, Math.min(20, total))) {
    if (!item || typeof item.path !== "string" || !item.path || item.path.length > room ||
        (item.kind !== "read_dir" && item.kind !== "entry") || typeof item.denied !== "boolean") break;
    room -= encoder.encode(item.path).length;
    if (room < 0) break;
    rows.push({ path: item.path, kind: item.kind, denied: item.denied });
  }
  return rows.length ? rows : undefined;
}

export interface NotEntered {
  count: number;
  items: { id: number; path: string }[];
}

export interface ScanStatus {
  /** cancelled: the first scan was stopped, so there is no tree. */
  state: "scanning" | "ready" | "failed" | "cancelled";
  rootPath: string;
  system?: ScanSystem;
  scanId: number | null;
  scanning: ScanProgress | null;
  ready: ReadyScan | null;
  error: string | null;
  /** The last scan was stopped; a tree shown is from the scan before. */
  cancelled?: boolean;
  /** The disk of the scan root: total bytes and bytes free for the user; null before a tree is ready. */
  volume: Volume | null;
  /** false: the server cannot show a path in a file manager (Linux); missing means it can. */
  revealEnabled?: boolean;
  /** The server was started with --allow-delete. */
  deleteEnabled: boolean;
  /** A local session can review marks even without permission to remove files. */
  reviewEnabled?: boolean;
  deleteState: DeleteState;
  /** The delete set: its revision (new on each change) and its number of places; null when review is off. */
  set: SetSummary | null;
  setDeleteState: DeleteState;
  /** Id of the page files the server carries; null from a server that does not tell. */
  build: string | null;
  /** The rules: a revision that changes with each new result or setting; null on a server without rules. */
  rules?: RulesSummary | null;
  /** The shape of the last scan that the server keeps for the pale map of its first scan; named once the guided pass ended. */
  shape?: { finishedUnixMs: number; named: boolean } | null;
  /** A shape file of this server exists: "Forget the last scan" has something to remove. */
  lastScanSaved?: boolean;
  /** This computer's server can open SSH hosts (only in the status of the local tree). */
  sshSources?: boolean;
  /** A local build without an embedded Linux helper. Other modes omit this. */
  sshBundleMissing?: boolean;
  /** The connection of a host tree; null or absent on the local tree. */
  remote?: RemoteStatus | null;
}

/** Older servers offered the review list only with delete enabled. */
export function canReview(status: Pick<ScanStatus, "deleteEnabled" | "reviewEnabled"> | null | undefined): boolean {
  return status?.reviewEnabled ?? status?.deleteEnabled ?? false;
}

/** idle: no delete since the start; confirming: the system dialog is open. */
export type DeleteState = "idle" | "confirming" | "removing" | "done" | "cancelled" | "failed";

/** The errors of a delete by cause, from the server; they add up to the errors. */
export interface ErrorCounts {
  denied: number;
  locked: number;
  other: number;
}

export interface WireCauses {
  permission_denied: number;
  locked: number;
  other: number;
}

/** Null from a server that does not give the causes. */
export function toCauses(w: WireCauses | null | undefined): ErrorCounts | null {
  return w ? { denied: w.permission_denied, locked: w.locked, other: w.other } : null;
}

export interface RemovalCounts {
  files: number;
  bytes: number;
}

/** Both removal jobs report the same attempt, scan, counters and final log status. */
export interface RemovalProgress {
  state: DeleteState;
  attempt?: number;
  busy?: boolean;
  scanId: number | null;
  removed: RemovalCounts;
  /** Entries (files and folders) that could not be removed. */
  errors: number;
  causes?: ErrorCounts | null;
  /** A separate failure to record the result. The diagnostic can contain private paths. */
  logError?: string | null;
  /** The errors started a full rescan. */
  rescan: boolean;
  elapsedMs: number;
}

export interface WireRemovalProgress {
  state: DeleteState;
  attempt?: number;
  busy?: boolean;
  scan_id: number | null;
  removed: RemovalCounts;
  errors: number;
  causes?: WireCauses | null;
  log_error?: string | null;
  rescan: boolean;
  elapsed_ms: number;
}

export function removalProgress(p: WireRemovalProgress): RemovalProgress {
  return {
    state: p.state,
    attempt: p.attempt,
    busy: p.busy,
    scanId: p.scan_id,
    removed: { files: p.removed.files, bytes: p.removed.bytes },
    errors: p.errors,
    causes: toCauses(p.causes),
    logError: p.log_error ?? null,
    rescan: p.rescan,
    elapsedMs: p.elapsed_ms,
  };
}

export interface DeleteProgress extends RemovalProgress {
  id: number | null;
  path: string | null;
  total: RemovalCounts;
  /** Name of the top-level item that is being removed now. */
  current: string | null;
  /** The first error messages, at most 20. */
  messages: string[];
  /** Why nothing was removed, when the item changed during the dialog. */
  problem: string | null;
  /** After a delete without errors, the new tree and the folder that held the item in it. */
  result: { scanId: number; parentId: number } | null;
}

export interface Volume {
  total: number;
  free: number;
}

export interface Ancestor {
  id: number;
  name: string;
}

/** The same file or folder facts appear in a detail response and a folder listing. */
export interface ItemInfo {
  id: number;
  name: string;
  kind: Kind;
  allocated: number;
  logical: number;
  files: number;
  /** Birth time, whole seconds since the Unix epoch (0: 1970 or before); null when the scan could not get it. */
  created: number | null;
  /** A file's change time; for a folder, the newest change of any file inside it. Null when not known. */
  modified: number | null;
  /** A folder on another file system that the scan did not enter (no --cross for it). */
  notEntered?: boolean;
}

export interface NodeInfo extends ItemInfo {
  scanId: number;
  path: string;
  dirs: number;
  /** Delete is on and the item is not protected. */
  deletable: boolean;
  /** Why the item cannot be deleted ("the scan root", ...), or null. */
  protected: string | null;
  /** The server verified that only the owner prevents an ordinary mark. */
  canReviewOwner?: boolean;
  ancestors: Ancestor[];
  /** What the rules say of the node; absent from a server without rules. */
  rules?: NodeRules;
}

export interface ChildItem extends ItemInfo {
  group: number;
  /** As in the node: the server may delete it; absent from a server that does not say it. */
  deletable?: boolean;
  /** Why the item may never be deleted; null when it may. */
  protected?: string | null;
}

export interface ChildrenPage {
  scanId: number;
  id: number;
  total: number;
  offset: number;
  items: ChildItem[];
}

export interface Group {
  id: number;
  name: string;
}

export interface TreemapRequest {
  id: number;
  w: number;
  h: number;
  minPx?: number;
  maxRects?: number;
  metric?: Metric;
  /** Draw a chain of single-child directories as one rect. */
  collapse?: boolean;
  /** Label every rect at least this large (and every chain member), with its value. */
  labelW?: number;
  labelH?: number;
  /** Ask which rects and chain members are places of the rules. */
  places?: boolean;
  /** With places: also the named places among them. */
  entities?: boolean;
  /** Only the places of the delete set and the folders on the way to them (delete on only). */
  set?: boolean;
}

export interface GroupShare {
  group: number;
  allocated: number;
  logical: number;
  files: number;
}

export interface AgeShare {
  age: number;
  allocated: number;
  logical: number;
  files: number;
}

/** The subtree of a node by file group and by age class (age classes sum to the node). */
export interface Breakdown {
  scanId: number;
  id: number;
  groups: GroupShare[];
  ages: AgeShare[];
}

export type RescanResult = "started" | "already_running";

/**
 * One cell of the live map: a folder, a file or the rest of a folder of the running scan, at any
 * depth; not a node. Cells come a parent before its children; the top cells have parent 0.
 */
export interface LiveCell {
  /** Stays the same for the whole scan; no other route takes it. The rest of a folder: -2 - folder. */
  id: number;
  parent: number;
  /** 0 a file, 1 a folder, 2 the rest of a folder. */
  kind: 0 | 1 | 2;
  size: number;
  /** The file group of a file, -1 for a folder and a rest: the fill of the block. */
  group: number;
  /** Bytes the walk has counted below it so far (all of it once read). */
  counted: number;
  /** 0: the walk has not reached it; 1: the walk is inside (its listing is read); 2: all of it is read (a file: found). */
  state: 0 | 1 | 2;
  /** Entries for the guess of a first run: of the quick pass (two levels), else of its own listing. */
  count: number;
  /** The name, only for top cells (the root listing). */
  name?: string;
}

type RectWithoutAge = readonly [
  id: number, parentId: number, depth: number, kind: number, group: number,
  x: number, y: number, width: number, height: number,
];

/** `treemap`, `shape` and `scan/folder` share this tuple. Older maps omit the age class. */
export type WireRect = RectWithoutAge | readonly [...RectWithoutAge, age: number];

/** The inner map of a folder that the walk has read all of: rects as `treemap`, in a w x h box. */
export interface LiveFolderMap {
  id: number;
  w: number;
  h: number;
  rects: readonly WireRect[];
}

/** One answer of `scan/map`: the cells of the scan, at any depth; the page lays them out. */
export interface LiveSizes {
  revision: number;
  /** The walk has ended: the sizes of the tree that follows. */
  final: boolean;
  /** The cells come from a tree before (a shape, or the ready tree of a rescan); false in a first run. */
  before: boolean;
  /** The total of the scan when it is known before the end: the rest of the sheet is paper. */
  total: number | null;
  cells: readonly LiveCell[];
}
