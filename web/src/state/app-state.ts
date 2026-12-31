import type { OpenHost, RemoteStatus } from "../api/hosts.ts";
import type { NodeRules, RulePlace, RulesView } from "../api/rules.ts";
import type { SetDeleteProgress, SetView } from "../api/set.ts";
import type { Breakdown, ChildItem, ColourMode, DeleteProgress, LiveSizes, NodeInfo, ScanStatus } from "../api/types.ts";
import { createPalette, type Palette } from "../colors/palette.ts";
import type { ChainRow } from "../model/chain.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { FIT, type Camera, type ZoomNames } from "../model/camera.ts";
import { NO_TIME_LEFT, type TimeLeft } from "../model/scanprogress.ts";
import { hasPausedMarks } from "../model/setstate.ts";
import { staleSetMap } from "../model/setsheet.ts";
import type { DrawStats } from "../render/renderer.ts";
import type { Scheme, ThemeChoice } from "../theme/inputs.ts";

/**
 * no-token: the page address has no access token.
 * connecting: no answer from the server yet.
 * waiting: the server has no tree yet (first scan runs, or it failed), or a host is not connected.
 * ready: a tree is shown; a rescan may run behind it.
 */
export type Phase = "no-token" | "connecting" | "waiting" | "ready";

/** Enough to describe one outcome without keeping a path, diagnostic or request identity. */
export type DeletionReport =
  | { kind: "declined" | "unknown"; logFailed: false }
  | { kind: "item" | "skipped"; logFailed: boolean }
  | { kind: "set"; logFailed: boolean; removed: number; total: number; bytes: number }
  | { kind: "failed"; logFailed: boolean; files: number; errors: number; bytes: number };

/**
 * The connection of a host tree as the page shows it: the `remote` of its status, or
 * `gone` when this computer has no such host open (404 `no_tree`).
 */
export interface RemoteView extends Omit<RemoteStatus, "state"> {
  state: RemoteStatus["state"] | "gone";
}

/** The dialog "Open SSH host": the names of the SSH config, a request on its way, a refusal in words. */
export interface HostDialog {
  names: readonly string[];
  busy: boolean;
  error: string | null;
}

/** The sheet the page shows: I the tree on the disk, II the delete set. */
export type Sheet = "disk" | "set";

/** The map of sheet II: the scan root with the set on it, or only the set. */
export type SetMapView = "disk" | "only";

/** Where the panel goes: a bottom sheet (narrow), a drawer over the map (medium or short), docked at the side (wide). */
export type ShellLayout = "sheet" | "drawer" | "dock";

export interface Pointer {
  x: number;
  y: number;
}

export interface Hover {
  /** Node id, -1 for an "other" block. */
  id: number;
  /** Slot in the current layout, -1 when the node has no block on the map. */
  slot: number;
  source: "map" | "list";
  /** Pointer position in page pixels for the map overlay. */
  pointer: Pointer | null;
  /** A folder list row supplies the subject of the path line while hovered. */
  row?: boolean;
}

export interface ChildList {
  dirId: number;
  total: number;
  items: ChildItem[];
  loading: boolean;
}

export interface Viewport {
  width: number;
  height: number;
  pixelRatio: number;
}

/**
 * One delete, from the click on Delete until the user moves on.
 * asking: the request is on its way; then the states of the server.
 * checking: waiting for matching progress after an interrupted request.
 * unknown: the service is idle and the result could not be identified.
 * refused: the server said no before the dialog (message says why).
 */
export interface Deletion {
  phase: "asking" | "checking" | "confirming" | "removing" | "done" | "cancelled" | "failed" | "refused" | "unknown";
  name: string;
  path: string;
  progress: DeleteProgress | null;
  message: string | null;
}

/** A delete (of one item or of the set) is on its way: asked, in the system dialog, or removing. */
export function deleteRuns(deletion: { phase: Deletion["phase"] } | null): boolean {
  return deletion !== null && (deletion.phase === "asking" || deletion.phase === "checking" ||
    deletion.phase === "confirming" || deletion.phase === "removing");
}

/** A single delete or the delete of the set runs: the set does not change meanwhile. */
export function anyDeleteRuns(state: Pick<AppState, "deletion" | "setDeletion">): boolean {
  return deleteRuns(state.deletion) || deleteRuns(state.setDeletion);
}

/** An edit starts with the node lookup and ends with a fresh view of its revision. */
export function marksPending(state: AppState): boolean {
  return state.pendingMarks > 0 || state.marksRefreshing || staleSetMap(state) ||
    (state.status?.set?.revision ?? 0) > (state.deleteSet?.revision ?? 0);
}

export function canDeleteSet(state: AppState): boolean {
  if (state.homeOpen || state.switchingRoot || (state.current && displayedScan(state) !== state.deleteSet?.scanId)) return false;
  return !!state.status?.deleteEnabled && (state.deleteSet?.present ?? 0) > 0 &&
    !isScanning(state) && !removalPending(state) && !marksPending(state) && !hasPausedMarks(state.deleteSet);
}

// A poll can see an existing operation before the local progress tracker resumes.
export function removalPending(state: AppState): boolean {
  return anyDeleteRuns(state) || [state.status?.deleteState, state.status?.setDeleteState]
    .some((phase) => phase === "confirming" || phase === "removing");
}

export interface DriveReview {
  id: number;
  path: string;
  scanId: number;
  revision: number;
  deleteEnabled: boolean;
}

/** The delete of the whole set, from the click on "Delete the set…" until the review closes. Phases as of one delete. */
export interface SetDeletion {
  phase: Deletion["phase"];
  progress: SetDeleteProgress | null;
  message: string | null;
  /** A finished delete: the revision of the marks after it; the result goes at the next change of them. Null until the page knows it. */
  revision?: number | null;
}

/**
 * A menu for one item of the index, the overflow menu of the top bar, or
 * the folders above an item of the map. `hot` is the row the map outlines;
 * a chain menu without a point (NaN) opens at the block of the item.
 */
export type ContextMenu =
  | { kind: "item"; id: number; isDir: boolean; x: number; y: number }
  | { kind: "group"; slot: number; folder: number; x: number; y: number }
  /** The overflow menu of the top bar on a narrow window: the less used buttons. */
  | { kind: "more"; x: number; y: number }
  | { kind: "chain"; key: number; itemId: number; info: NodeInfo | null; rows: ChainRow[]; hot: number; x: number; y: number };

export interface MatchSection {
  group: string;
  items: RulePlace[];
  total: number;
  loading: boolean;
}

export interface AppState {
  phase: Phase;
  /** The id of the host tree of this page; null on the local tree. Fixed for the life of the page. */
  tree: string | null;
  /** The connection of the host tree; null on the local tree. */
  remote: RemoteView | null;
  /** The open hosts of this computer, for "Go to <host>". */
  hosts: readonly OpenHost[];
  /** The local helper's root, including while viewing a host. */
  localRoot: string | null;
  hostDialog: HostDialog | null;
  status: ScanStatus | null;
  /** The time left of the running scan, from the polls of its status (see TimeLeftTracker). */
  timeLeft: TimeLeft;
  /** Problem with the connection or the last request, shown until it clears. */
  error: string | null;
  /** Short notice to the user, cleared after a few seconds. */
  notice: string | null;
  /** The label of the button of the notice ("Undo"), or null. */
  noticeAction: string | null;
  /** File type names keyed by the group ids on this server. */
  groups: ReadonlyMap<number, string>;
  palette: Palette;
  current: NodeInfo | null;
  layout: TreemapLayout | null;
  camera: Camera;
  zoomNames: ZoomNames | null;
  layoutLoading: boolean;
  /** The pale map of the last scan under the first scan: a picture only, never a tree (see views/shapemap.ts). */
  shape: TreemapLayout | null;
  /**
   * The live map of the running scan (see views/livemap.ts): the last answer of `scan/map` (sizes of
   * two levels), and the scan id of the map under it when it started (null in the first scan). A picture only.
   */
  live: { sizes: LiveSizes; base: number | null } | null;
  /** Time of the last full draw; shown only in debug mode. */
  draw: DrawStats | null;
  debug: boolean;
  children: ChildList | null;
  folderContents: boolean;
  aggregate: { layout: TreemapLayout; slot: number; parent: NodeInfo | null } | null;
  hover: Hover | null;
  /** Details of the hovered node (of the parent directory for an "other" block). */
  hoverInfo: NodeInfo | null;
  selection: number | null;
  /** Details of the selected node, for the details block. */
  selectionInfo: NodeInfo | null;
  /** The item at the end of the trail (see model/trail.ts): Up and Down move the selection along its folders. */
  trail: NodeInfo | null;
  viewport: Viewport;
  menu: ContextMenu | null;
  /** What the fills of the map show. */
  colour: ColourMode;
  /** The selected age class stays bright on the map while other ages are dimmed. */
  keyFocus: number | null;
  theme: ThemeChoice;
  shell: ShellLayout;
  /** Docked panel shown, drawer open, or bottom sheet raised, by the shell layout. */
  panelOpen: boolean;
  commandsOpen: boolean;
  /** Names on the map; off leaves the lines only, and names come by hover. */
  labels: boolean;
  /** The age scale describes the displayed folder even while a child is selected. */
  sheetBreakdown: Breakdown | null;
  deletion: Deletion | null;
  /** An outcome recovered after reload or missing from the log. Kept until dismissed. */
  deletionReport: DeletionReport | null;
  /** A readable review list. Null when disabled, unavailable or awaiting its first read. */
  deleteSet: SetView | null;
  /** The reason the server could not read the shared review file, until a fresh list arrives. */
  reviewError: string | null;
  /** The open sheet; the map and the right column belong to it. */
  sheet: Sheet;
  /** Home covers a live map. The sheet, camera and route still belong to that map. */
  homeOpen: boolean;
  /** A desktop picker or a replacement session has control of this window. */
  switchingRoot: boolean;
  /** Edits that must reach the current server before another root takes over. */
  pendingMarks: number;
  /** The review must get a fresh list before it can request a deletion. */
  marksRefreshing: boolean;
  driveReview: DriveReview | null;
  /** The map that sheet II shows (see setMapView). */
  setView: SetMapView;
  setDeletion: SetDeletion | null;
  /** The rules as the server last gave them; null on a server without rules. */
  rules: RulesView | null;
  /** The rule fields of the place in the panel, fetched again after the rules changed. */
  placeRules: { id: number; rules: NodeRules } | null;
  matchesOpen: boolean;
  matchSections: MatchSection[];
  /** The popover of "What is this" is open. */
  whatIsOpen: boolean;
}

export function initialState(scheme: Scheme, theme: ThemeChoice = "auto"): AppState {
  return {
    phase: "connecting",
    tree: null,
    remote: null,
    hosts: [],
    localRoot: null,
    hostDialog: null,
    status: null,
    timeLeft: NO_TIME_LEFT,
    error: null,
    notice: null,
    noticeAction: null,
    groups: new Map(),
    palette: createPalette(scheme),
    current: null,
    layout: null,
    camera: FIT,
    zoomNames: null,
    layoutLoading: false,
    shape: null,
    live: null,
    draw: null,
    debug: false,
    children: null,
    folderContents: false,
    aggregate: null,
    hover: null,
    hoverInfo: null,
    selection: null,
    selectionInfo: null,
    trail: null,
    viewport: { width: 0, height: 0, pixelRatio: 1 },
    menu: null,
    colour: "place",
    keyFocus: null,
    theme,
    shell: "dock",
    panelOpen: true,
    commandsOpen: false,
    labels: true,
    sheetBreakdown: null,
    deletion: null,
    deletionReport: null,
    deleteSet: null,
    reviewError: null,
    sheet: "disk",
    homeOpen: false,
    switchingRoot: false,
    pendingMarks: 0,
    marksRefreshing: false,
    driveReview: null,
    setView: "disk",
    setDeletion: null,
    rules: null,
    placeRules: null,
    matchesOpen: false,
    matchSections: [],
    whatIsOpen: false,
  };
}

/** Slot of the selected node in the current layout, or -1. */
export function selectedSlot(state: AppState): number {
  if (state.aggregate && state.aggregate.layout === state.layout) return state.aggregate.slot;
  if (state.selection === null || !state.layout) return -1;
  return state.layout.slotOf.get(state.selection) ?? -1;
}

export function isScanning(state: AppState): boolean {
  return state.status?.state === "scanning";
}

/** A tree is shown: the first scan is complete and its first folder is here. */
export function hasTree(state: AppState): boolean {
  return state.phase === "ready" && state.current !== null;
}

/** IDs are local to one scan. A previous frame can still be visible while the next tree loads. */
export function displayedScan(state: AppState): number | null {
  const scan = state.status?.scanId;
  if (scan == null || state.current?.scanId !== scan ||
      (state.layout && state.layout.scanId !== scan) ||
      (state.selectionInfo && state.selectionInfo.scanId !== scan) ||
      (state.hoverInfo && state.hoverInfo.scanId !== scan)) return null;
  return scan;
}

/** A visible ID can be used only by the client still pinned to the same tree. */
export function actionScan(state: AppState, pinned: number | null): number | null {
  return state.phase === "ready" && !state.switchingRoot && displayedScan(state) === pinned ? pinned : null;
}

/** The list can be current before the rectangles of Only the marked are ready. */
export function mapActionScan(state: AppState, pinned: number | null): number | null {
  return staleSetMap(state) ? null : actionScan(state, pinned);
}

/** "Open SSH host…" is offered: this computer's server can open hosts (a host tree is one of them). */
export function canOpenHosts(state: Pick<AppState, "tree" | "status" | "remote">): boolean {
  if (state.tree !== null) return !!state.remote && state.remote.state !== "gone";
  return state.status?.sshSources === true && !state.status.sshBundleMissing;
}

/** The host of a host tree, for the texts that name it; null on the local tree. */
export function hostName(state: Pick<AppState, "remote">): string | null {
  return state.remote && state.remote.host !== "" ? state.remote.host : null;
}

export function otherColour(mode: ColourMode): ColourMode {
  return mode === "place" ? "age" : "place";
}
