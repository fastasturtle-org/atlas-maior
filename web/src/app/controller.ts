import type { ApiClient } from "../api/client.ts";
import { ApiError, errorText, isAbort, isForbidden, isNotFound, MapReplacedError, NotReadyError, StaleScanError } from "../api/errors.ts";
import { NodeCache } from "../api/nodes.ts";
import { itemPath, type SearchItem, type SearchPage } from "../api/search.ts";
import { canReview, Kind, type Breakdown, type ChildrenPage, type ColourMode, type LiveFolderMap, type NodeInfo, type RulesStamp, type ScanStatus } from "../api/types.ts";
import type { BuildWatch } from "./build.ts";
import { ItemDelete } from "./delete.ts";
import { SetActions, type NoticeAction } from "./deleteset.ts";
import { RulesActions } from "./rules.ts";
import { HostActions } from "./hosts.ts";
import { hostBusy, type HostWait, type RemoteStatus } from "../api/hosts.ts";
import { NO_RULES } from "../api/rules.ts";
import { SEARCH_LIMIT } from "./search.ts";
import { createPalette } from "../colors/palette.ts";
import { chainItem, chainRows, deeperTarget, descentTo, holderTarget, upTarget, type ChainRow, type Descent } from "../model/chain.ts";
import { holderInSet, setIds, slotPath } from "../model/setmarks.ts";
import { isSetMapFor, knownSetRevision, ROOT_ID, setMapView, staleSetMap } from "../model/setsheet.ts";
import { keyTarget } from "../model/keytarget.ts";
import { chainReviewFolder } from "../model/drivereview.ts";
import { canReveal, nativePath } from "../model/platform.ts";
import { LIVE_STEP_MS } from "../model/livelook.ts";
import { findOff } from "../views/livemap.ts";
import { deletionReport } from "../views/deletelog.ts";
import { WAIT_DELETE_TEXT } from "../views/setmodel.ts";
import { narrowTarget, stepIndex, trailSteps, widenTarget } from "../model/trail.ts";
import { nearestDirSlot, openTarget, type TreemapLayout } from "../model/layout.ts";
import { LABEL_MIN_H, LABEL_MIN_W } from "../render/labels.ts";
import type { DrawStats } from "../render/renderer.ts";
import {
  actionScan,
  otherColour,
  deleteRuns,
  displayedScan,
  initialState,
  mapActionScan,
  removalPending,
  selectedSlot,
  type AppState,
  type Pointer,
  type SetMapView,
  type Sheet,
  type ShellLayout,
  type Viewport,
} from "../state/app-state.ts";
import { DEFAULT_INPUTS, type Scheme, type ThemeChoice, type ThemeInputs } from "../theme/inputs.ts";
import { hashFor, parentPath, pathFromHash, readDeletionReport, rememberDeletionReport, sheetFromHash, takeDeletionReport, withSheet, type TabStorage } from "../state/location.ts";
import { forgetHost, readPosition, savePosition, sourceSession } from "../state/source-memory.ts";
import { changed, type Store } from "../state/store.ts";
import { safeText } from "../format/names.ts";
import { isInside } from "../format/paths.ts";

export const CHILDREN_PAGE = 200;
/** A page takes up to this many rows more, so that "Show more" never hides only one or two. */
export const CHILDREN_SLACK = 2;

/** How many of the received children to keep: all when they reach the end, else one page. */
export function keptChildren(received: number, offset: number, total: number, page: number): number {
  return offset + received >= total ? received : Math.min(received, page);
}
/** After the map and the index of a new folder are here, the key waits this long for its breakdown. */
export const BREAKDOWN_WAIT_MS = 120;
export const MAX_RECTS = 50000;
export const MIN_PX = 3;
/** A resize this soon after a switch of sheets comes from the switch. */
const SHEET_RESIZE_MS = 600;
const MAX_SIDE = 16384;

export interface Timing {
  pollScanningMs: number;
  pollIdleMs: number;
  pollWaitingMs: number;
  retryMs: number;
  resizeDebounceMs: number;
  noticeMs: number;
  pollDeleteMs: number;
}

export const DEFAULT_TIMING: Timing = {
  pollScanningMs: 250,
  pollIdleMs: 5000,
  pollWaitingMs: 400,
  retryMs: 2000,
  resizeDebounceMs: 150,
  noticeMs: 5000,
  pollDeleteMs: 50,
};

/** Access to the address bar; a fake in tests. */
export interface HashHistory {
  /** Only a switch made from a source control may restore the last folder. */
  readonly restoreFolder?: boolean;
  canReload?(): boolean;
  hash(): string;
  push(hash: string): void;
  replace(hash: string): void;
}

type HistoryMode = "push" | "replace" | "none";

/**
 * Turns user intents into API calls and state updates. Views read the store
 * and call these methods; they never call the API themselves.
 */
export class Controller {
  /** The delete of the selected item. */
  readonly itemDelete: ItemDelete;
  /** The delete set: add, keep, review, delete. */
  readonly set: SetActions;
  /** Rules explain and identify items on the map. */
  readonly rules: RulesActions;
  /** SSH hosts: open one, go to one and back, close, connect again. */
  readonly hosts: HostActions;
  private readonly session?: TabStorage;
  private readonly nodes: NodeCache<NodeInfo>;
  private readonly breakdowns: NodeCache<Breakdown>;
  // A local operation can replace the tree while a status request is in flight.
  // Only the owner of the current pin can publish that response.
  private pinVersion = 0;
  private pollTimer: ReturnType<typeof setTimeout> | undefined;
  private polling = false;
  private pollAgain = false;
  /** The next poll of a host tree that is not ready, sooner while it connects. */
  private waitDelay: number | null = null;
  private stopped = false;
  private resizeTimer: ReturnType<typeof setTimeout> | undefined;
  private shapeAsking = false;
  private shapeKey = "";
  private liveAsking = false;
  private liveAskedAt = Number.NEGATIVE_INFINITY;
  private liveTimer: ReturnType<typeof setTimeout> | undefined;
  private noticeTimer: ReturnType<typeof setTimeout> | undefined;
  private startingMount = false;
  private noticeRun: (() => void) | null = null;
  private treemapAbort: AbortController | null = null;
  private childrenAbort: AbortController | null = null;
  /** The newest folder change, and the newest one that has landed or failed. */
  private navigation = 0;
  private landed = 0;
  private target = -1;
  private targetNode: NodeInfo | null = null;
  /** The newest navigation intent, and where it goes while its folder is still being found (Up counts from there). */
  private intent = 0;
  private heading: Promise<NodeInfo | null> | null = null;
  private chainKey = 0;
  private pendingMenuKey: number | null = null;
  private clickedLayout: TreemapLayout | null = null;
  private inputs: ThemeInputs = DEFAULT_INPUTS;
  /** The map of sheet I while sheet II shows its own. */
  private diskLayout: TreemapLayout | null = null;
  /** The maps of sheet II by view, as last asked; the one that still fits shows at once. */
  private readonly setMaps = new Map<SetMapView, TreemapLayout>();
  private setMapAbort: AbortController | null = null;
  private setMapKey = "";
  /** The request of a map of sheet II was asked ahead, from sheet I: it does not show as loading. */
  private setMapAhead = false;
  private sheetShownAt = Number.NEGATIVE_INFINITY;
  private readonly now = () => (typeof performance !== "undefined" ? performance.now() : Date.now());

  constructor(
    private readonly api: ApiClient,
    private readonly store: Store<AppState>,
    private readonly history: HashHistory,
    private readonly timing: Timing = DEFAULT_TIMING,
    private readonly clipboard: (text: string) => Promise<void> = writeClipboard,
    private readonly build?: BuildWatch,
    /** Loads the page again on another tree (a host id, null: this computer), or on the same tree. */
    private readonly go: (tree: string | null, sheet?: Sheet) => void = () => undefined,
    tab?: TabStorage,
  ) {
    this.session = sourceSession(tab, store.get().tree);
    this.nodes = new NodeCache((id, signal) => this.api.node(id, signal));
    this.breakdowns = new NodeCache((id, signal) => {
      const read = this.api.breakdown(id, signal);
      // One stale response needs one status refresh, even if several visits share the read.
      read.catch((error: unknown) => {
        if (signal.aborted) return;
        if (isForbidden(error) || error instanceof StaleScanError || error instanceof NotReadyError) this.handleError(error);
      });
      return read;
    });
    api.session.addEventListener("abort", () => this.denyAccess(), { once: true });
    this.itemDelete = new ItemDelete(api, store, {
      handleError: (e) => this.handleError(e),
      poll: () => this.poll(),
      openTree: (source, result) => this.openTree(source, result),
      select: (id) => this.select(id),
      closeMenu: () => this.closeMenu(),
      node: (id) => this.nodes.get(id),
      dropNotice: () => this.dropNotice(),
      notify: (text) => this.notify(text),
      pollMs: timing.pollDeleteMs,
      retryMs: timing.retryMs,
    }, this.session);
    this.set = new SetActions(api, store, {
      notify: (text, action) => this.notify(text, action),
      dropNotice: () => this.dropNotice(),
      node: (id) => this.nodes.get(id),
      handleError: (e) => this.handleError(e),
      poll: () => this.poll(),
      openTree: (source, result) => this.openTree(source, result),
      showSheet: (sheet) => this.showSheet(sheet),
      showReviewFolder: (id, path, scanId, revision) => this.goToPlace(id, path, { scanId, revision }),
      clearSelection: () => this.select(null),
      pollMs: timing.pollDeleteMs,
      retryMs: timing.retryMs,
    }, this.session);
    this.rules = new RulesActions(api, store, {
      notify: (text) => this.notify(text),
      handleError: (e) => this.handleError(e),
      poll: () => this.poll(),
      rulesChanged: () => this.rulesChanged(),
      goToPlace: (id, path) => this.goToPlace(id, path),
    });
    this.hosts = new HostActions(api, store, {
      notify: (text) => this.notify(text),
      poll: () => this.poll(),
      go: (tree, sheet) => { if (!this.stopped) go(tree, sheet); },
      showSheet: (sheet) => this.showSheet(sheet),
      canReload: () => !this.stopped && (history.canReload?.() ?? true),
      forget: (tree) => forgetHost(tab, tree),
    });
    store.subscribe((state, prev) => {
      if (!this.stopped && state.phase !== "no-token") {
        if (state.current && changed(state, prev, "current", "sheet") && state.current.scanId === api.scanId) {
          savePosition(this.session, state.sheet, api.mapInstance, state.current.scanId, state.current.id);
        }
        if (prev.deletionReport && !state.deletionReport) takeDeletionReport(this.session);
      }
      // Hover and selection can still need the same node request.
      if (this.menuPending && (
        state.status?.scanId !== prev.status?.scanId ||
        state.aggregate?.slot !== prev.aggregate?.slot ||
        changed(state, prev, "phase", "tree", "current", "sheet", "selection", "layout", "camera",
          "menu", "commandsOpen", "hostDialog", "matchesOpen", "whatIsOpen")
      )) this.pendingMenuKey = null;
      // An aggregate has no id beyond its own layout.
      if (state.aggregate && state.aggregate.layout !== state.layout) store.update({ aggregate: null });
      if (state.menu?.kind === "group" && state.layout !== prev.layout) this.closeMenu();
    });
    // The map of only the set follows the set: a new revision asks for it again.
    store.subscribe((state, prev) => {
      if (state.sheet !== "set") return;
      if (staleSetMap(state) && !staleSetMap(prev)) {
        this.pendingMenuKey = null;
        this.store.update({ hover: null, hoverInfo: null, aggregate: null, ...(state.menu?.kind === "more" ? {} : { menu: null }) });
      }
      if (state.deleteSet !== prev.deleteSet || canReview(state.status) !== canReview(prev.status) ||
          !!state.reviewError !== !!prev.reviewError) this.syncSetMap();
    });
  }

  /** New rules: cached nodes carry old rule fields. The place in the panel gets its fields again. */
  private rulesChanged(): void {
    this.nodes.clear();
    const { selection, current, status } = this.store.get();
    // A new tree comes with them: the page asks its nodes when it shows it.
    if (this.actionScan() === null) return;
    const id = selection ?? current?.id ?? null;
    if (id === null) return;
    this.nodes.get(id).then(
      (info) => {
        const now = this.store.get();
        if (info.scanId === this.api.scanId && now.status?.rules?.revision === status?.rules?.revision &&
            (now.selection ?? now.current?.id ?? null) === id) this.rules.placeRules(id, info.rules ?? NO_RULES);
      },
      (e) => this.handleError(e),
    );
  }

  /** Show the exact item on Disk. An exclusion notice also belongs to one review revision. */
  async goToPlace(id: number, expectedPath?: string, exclusion?: { scanId: number; revision: number }): Promise<void> {
    const scan = this.actionScan();
    if (scan === null) return;
    const intent = this.intent;
    const current = () => {
      const state = this.store.get();
      return this.actionScan() === scan && (!exclusion ||
        (scan === exclusion.scanId && state.phase === "ready" && state.status?.state === "ready" &&
         state.status.scanId === scan && state.deleteSet?.scanId === scan &&
         state.deleteSet.revision === exclusion.revision && canReview(state.status) && !removalPending(state)));
    };
    if (!current()) return;
    try {
      const node = await this.nodes.get(id);
      if (node.id !== id || node.scanId !== scan || (expectedPath !== undefined && node.path !== expectedPath)) return;
      const parent = node.ancestors.at(-1);
      if (exclusion && (!parent || node.kind !== Kind.Dir)) return;
      const folder = parent ? await this.nodes.get(parent.id) : node;
      if (folder.scanId !== scan || (parent && folder.id !== parent.id) || !current() || intent !== this.intent) return;
      if (folder.id !== this.store.get().current?.id) {
        await this.travel(async () => folder, { keep: parent ? id : null });
      } else {
        this.showSheet("disk");
        if (parent) this.select(id);
      }
      if (exclusion && current() && this.store.get().selection === id) this.setPanelOpen(true);
    } catch (e) {
      if (isNotFound(e)) this.notify("That item is not in the last scan any more.");
      else this.handleError(e);
    }
  }

  start(): Promise<void> {
    const report = readDeletionReport(this.session);
    if (report) this.store.update({ deletionReport: report });
    return this.poll();
  }

  private rememberRemoval(): void {
    const { deletion, setDeletion, deletionReport: previous } = this.store.get();
    const active = [deletion, setDeletion].find(deleteRuns);
    let report = previous;
    if (active) {
      // The map stays locked while drawing the new tree, even after the terminal reply.
      const known = active.progress && deletionReport(active.progress, true);
      const reason = this.api.session.reason;
      const kind = reason instanceof MapReplacedError && reason.removalRefused ? "declined" : "unknown";
      report = known ?? { kind, logFailed: false };
    } else if (!report && (deletion?.phase === "unknown" || setDeletion?.phase === "unknown")) {
      report = { kind: "unknown", logFailed: false };
    }
    if (report) rememberDeletionReport(this.session, report);
  }

  stop(): void {
    this.stopped = true;
    this.pendingMenuKey = null;
    clearTimeout(this.pollTimer);
    clearTimeout(this.resizeTimer);
    clearTimeout(this.noticeTimer);
    clearTimeout(this.liveTimer);
    this.hosts.stop();
    this.itemDelete.stop();
    this.set.stop();
    this.treemapAbort?.abort();
    this.childrenAbort?.abort();
    this.setMapAbort?.abort();
  }

  // Scan status

  /** Asks for the status now, unless a request is under way (then once more after it). */
  async poll(): Promise<void> {
    if (this.stopped) return;
    if (this.polling) {
      this.pollAgain = true;
      return;
    }
    clearTimeout(this.pollTimer);
    this.polling = true;
    let delay = this.timing.retryMs;
    try {
      this.waitDelay = null;
      const status = await this.fetchStatus();
      if (!this.stopped) void this.hosts.loadSources(false);
      if (this.waitDelay !== null) delay = this.waitDelay;
      if (status) {
        delay = this.nextPollDelay(status);
        await this.applyStatus(status);
        if (status.scanId !== null && (this.store.get().current?.scanId !== status.scanId || staleSetMap(this.store.get()))) {
          delay = this.timing.retryMs;
        }
      }
    } catch (e) {
      this.handleError(e);
    } finally {
      this.polling = false;
    }
    if (this.stopped) return;
    if (this.pollAgain) {
      this.pollAgain = false;
      return this.poll();
    }
    this.pollTimer = setTimeout(() => void this.poll(), delay);
  }

  private async fetchStatus(): Promise<ScanStatus | null> {
    const version = this.pinVersion;
    const current = () => {
      if (this.stopped) return false;
      if (version === this.pinVersion) return true;
      this.pollAgain = true;
      return false;
    };
    let answer: ScanStatus | HostWait;
    try {
      await this.ensureGroups();
      answer = this.store.get().tree === null ? await this.api.status() : await this.api.treeStatus();
    } catch (e) {
      if (!current()) return null;
      if (isForbidden(e)) this.api.expire();
      else if (e instanceof ApiError && e.code === "no_tree") this.hostWaits(null);
      else if (e instanceof ApiError && isRemoteDown(e) && this.store.get().remote) this.hostWaits(droppedRemote(this.store.get().remote!, e));
      else this.store.update({ error: NO_CONNECTION });
      return null;
    }
    if (!current()) return null;
    this.build?.see(answer.build);
    if ("wait" in answer) {
      this.hostWaits(answer.remote);
      return null;
    }
    const previous = this.store.get().status;
    this.pinScan(answer.scanId);
    this.store.update({ status: answer, error: null, remote: answer.remote ?? null });
    if (previous?.ready && answer.ready && previous.scanId !== answer.scanId) {
      const added = answer.ready.crossedMounts?.find((m) => !previous.ready?.crossedMounts?.some((p) => p.path === m.path));
      if (added) this.notify(`Added ${safeText(added.path.split("/").at(-1)!)} to this map.`);
    }
    this.itemDelete.resume(answer);
    this.set.see(answer);
    this.rules.see(answer);
    void this.syncShape();
    void this.syncLive();
    if (answer.rules) this.refreshMapNames();
    return answer;
  }

  /**
   * A host tree without a map: its connection sheet (null: this computer has no such host open). A page
   * that showed the tree of the host loads again, so that nothing of the tree before stays in it.
   */
  private hostWaits(remote: RemoteStatus | null): void {
    const state = this.store.get();
    if (state.tree === null) return;
    this.waitDelay = remote && hostBusy(remote.state) ? this.timing.pollWaitingMs : this.timing.pollIdleMs;
    if (state.status !== null) {
      this.rememberRemoval();
      this.stop();
      this.go(state.tree);
      return;
    }
    const view = remote ?? { host: state.remote?.host ?? "", path: state.remote?.path ?? "", state: "gone" as const, problem: null, message: "", localVersion: null };
    this.store.update({ phase: "waiting", remote: view, error: null });
  }

  private nextPollDelay(status: ScanStatus): number {
    if (status.scanId === null) return this.timing.pollWaitingMs;
    return status.state === "scanning" ? this.timing.pollScanningMs : this.timing.pollIdleMs;
  }

  private async ensureGroups(): Promise<void> {
    if (this.store.get().groups.size > 0) return;
    const groups = await this.api.groups();
    this.store.update({ groups: new Map(groups.map(({ id, name }) => [id, name])) });
  }

  private async applyStatus(status: ScanStatus): Promise<void> {
    if (this.stopped || status.scanId !== this.api.scanId) return;
    if (status.scanId === null) {
      this.store.update({ phase: "waiting", current: null, layout: null, children: null, hover: null,
        selection: null, selectionInfo: null, trail: null });
      return;
    }
    const state = this.store.get();
    // Pinning starts a load. Only showing the new folder and its rows finishes it.
    if (state.current?.scanId === status.scanId) {
      if (state.layout && state.layout.scanId !== status.scanId) await this.loadTreemap();
      else if (staleSetMap(state)) await this.syncSetMap();
      return;
    }
    await this.openScan(status);
  }

  /** While the old frame is visible, no action may resolve its IDs against the new tree. */
  private actionScan(): number | null {
    return this.stopped ? null : actionScan(this.store.get(), this.api.scanId);
  }

  /** A current review list can still have an outdated map beside it. */
  private mapActionScan(): number | null {
    return this.stopped ? null : mapActionScan(this.store.get(), this.api.scanId);
  }

  private pinScan(scanId: number | null): void {
    if (this.api.scanId === scanId) return;
    ++this.pinVersion;
    this.api.pinScan(scanId);
    this.nodes.setScan(scanId);
    this.breakdowns.setScan(scanId);
    if (!this.store.get().current) return;
    // A previous navigation can still be waiting for its layout or breakdown.
    ++this.intent;
    this.landed = ++this.navigation;
    this.heading = null;
    this.pendingMenuKey = null;
    this.treemapAbort?.abort();
    this.childrenAbort?.abort();
    this.treemapAbort = this.childrenAbort = null;
    this.dropSetMapRequest();
    this.setMaps.clear();
    this.diskLayout = null;
    this.clickedLayout = null;
    this.store.update({ menu: null, commandsOpen: false, driveReview: null, whatIsOpen: false,
      hover: null, hoverInfo: null, placeRules: null, layoutLoading: false });
  }

  /** Shows a new ready tree at the directory shown before, or the nearest ancestor that still exists. */
  private async openScan(status: ScanStatus): Promise<void> {
    const current = this.store.get().current;
    const hash = this.history.hash();
    const path = current?.path ?? pathFromHash(hash);
    const saved = !path && this.history.restoreFolder ? readPosition(this.session).folder : null;
    let folder: NodeInfo | undefined;
    if (saved && saved.instance === this.api.mapInstance && saved.scanId === status.scanId) {
      try {
        const node = await this.nodes.get(saved.id);
        if (node.id === saved.id && node.scanId === saved.scanId && node.kind === Kind.Dir && isInside(node.path, status.rootPath)) folder = node;
      } catch (e) {
        if (!isNotFound(e)) throw e;
      }
    }
    const before = path ?? folder?.path ?? status.rootPath;
    const node = folder ?? await this.resolveNearest(before, status.rootPath, !current);
    if (!current && hash !== this.history.hash()) return void this.poll();
    if (this.stopped || node.scanId !== this.api.scanId) return;
    this.store.update({ phase: "ready" });
    await this.travel(async () => node, { mode: "replace", address: current ? undefined : before });
    // Drop the previous preview before another rescan can start, even if
    // the next idle status poll is still several seconds away.
    void this.syncLive();
  }

  /** Only the exact file in a link can be a selection. Fallbacks and rescans always land on folders. */
  private async resolveNearest(path: string, rootPath: string, fileLink = false): Promise<NodeInfo> {
    let candidate: string | null = isInside(path, rootPath) ? path : null;
    while (candidate !== null && candidate !== rootPath) {
      try {
        const node = await this.api.resolve(candidate);
        if (node.kind === Kind.Dir || (fileLink && candidate === path && node.kind === Kind.File)) return node;
      } catch (e) {
        if (!isNotFound(e)) throw e;
      }
      candidate = parentPath(candidate);
    }
    return this.nodes.get(0);
  }

  // Navigation

  navigateTo(id: number): Promise<void> {
    if (this.heading === null && id === (this.navigating() ? this.target : this.store.get().current?.id)) return Promise.resolve();
    return this.travel(() => this.nodes.get(id));
  }

  /** Up to the nearest folder whose map differs: a parent that holds only the shown folder is passed by. */
  goUp(): Promise<void> {
    return this.travel(
      async (from) => {
        const to = from ? await upTarget(from, (id) => this.nodes.get(id)) : null;
        return to === null ? from : this.nodes.get(to);
      },
      { relative: true },
    );
  }

  /** Up to the parent folder itself, also when it shows the same map (the `../` row of the index). */
  goToParent(): Promise<void> {
    return this.travel(
      async (from) => {
        const parent = from?.ancestors.at(-1);
        return parent ? this.nodes.get(parent.id) : from;
      },
      { relative: true },
    );
  }

  /**
   * One navigation intent; the newest one wins. It stops a folder change on
   * its way at once, and no older intent or late answer undoes it. `step`
   * finds the folder; a relative step (Up) starts where the intent before it
   * goes, so two Ups after an enter end one level above the start.
   */
  private async travel(
    step: (from: NodeInfo | null) => Promise<NodeInfo | null>,
    { mode = "push", keep = null, relative = false, address }: {
      mode?: HistoryMode; keep?: number | null; relative?: boolean; address?: string | undefined;
    } = {},
  ): Promise<void> {
    if (this.stopped || (mode === "push" && this.actionScan() === null)) return;
    this.itemDelete.cancelPreparation();
    const my = ++this.intent;
    this.pendingMenuKey = null;
    const from = this.heading ?? Promise.resolve(this.destination());
    this.cancelNavigation();
    const requested = relative ? from.then(step) : step(null);
    const to = address === undefined ? requested : requested.then(async (target) => {
      if (target?.kind !== Kind.File || target.scanId !== this.api.scanId || my !== this.intent) return target;
      this.nodes.put(target);
      keep = target.id;
      return this.nodes.get(target.ancestors.at(-1)?.id ?? 0);
    });
    const heading = to.catch(() => this.destination());
    this.heading = heading;
    let node: NodeInfo | null;
    try {
      node = await to;
    } catch (e) {
      return this.handleError(e);
    } finally {
      if (this.heading === heading) this.heading = null;
    }
    if (my !== this.intent || !node || node.scanId !== this.api.scanId) return;
    const current = this.store.get().current;
    if (current && node.id === current.id && node.scanId === current.scanId) {
      if (address === undefined) return;
      this.select(keep);
      if (keep === null) this.writeAddress(current.path, mode, this.store.get().sheet);
    } else {
      await this.show(node, mode, keep);
    }
    if (my === this.intent && address !== undefined && keep === null && node.path !== address &&
        this.store.get().current?.path === node.path) {
      this.notify(`Path not in this scan. Showing ${safeText(nativePath(node.path, this.store.get().status))} instead.`);
    }
  }

  /** The folder the page goes to: the folder change on its way, else the shown folder. */
  private destination(): NodeInfo | null {
    return this.navigating() ? this.targetNode : this.store.get().current;
  }

  /** Drops the folder change on its way; the shown folder stays. */
  private cancelNavigation(): void {
    if (!this.navigating()) return;
    this.landed = ++this.navigation;
    this.treemapAbort?.abort();
    this.childrenAbort?.abort();
    this.store.update({ layoutLoading: false });
    const layout = this.store.get().layout;
    if (layout && !fits(layout, this.store.get().viewport)) void this.loadTreemap();
  }

  /** Double click on a block: enter its nearest directory, unless that is the one shown. */
  enterSlot(slot: number): Promise<void> {
    const layout = this.store.get().layout;
    if (!layout || slot < 0 || slot >= layout.count) return Promise.resolve();
    const dir = nearestDirSlot(layout, slot);
    return dir > 0 ? this.navigateTo(openTarget(layout, dir)) : Promise.resolve();
  }

  /** Double click on the map: a folder name enters its folder; a block, the child folder that holds it. */
  descend(block: number, name: number): Promise<void> {
    const { layout, selection, sheet } = this.store.get();
    if (!layout || this.mapActionScan() === null) return Promise.resolve();
    if (sheet === "set") return this.showOnDisk(block, name);
    if (name > 0) return this.enterSlot(name);
    const to = block > 0 && block < layout.count ? descentTo(layout, block, selection) : null;
    return to ? this.enterKeeping(to) : Promise.resolve();
  }

  /** One level deeper towards the selection, or towards the block under the pointer. */
  deeper(): Promise<void> {
    const to = deeperTarget(this.store.get());
    return to ? this.enterKeeping(to) : Promise.resolve();
  }

  /**
   * A double click on the map of sheet II shows the place on sheet I: a
   * folder name opens its folder; a block in the set stands for its place of
   * the set, which opens in its folder, selected; another block likewise.
   */
  private async showOnDisk(block: number, name: number): Promise<void> {
    const { layout, deleteSet } = this.store.get();
    if (!layout) return;
    if (name > 0 && name < layout.count) {
      await this.navigateTo(openTarget(layout, nearestDirSlot(layout, name)));
    } else if (block > 0 && block < layout.count) {
      const ids = deleteSet?.scanId === layout.scanId ? setIds(deleteSet) : null;
      const holder = ids ? holderInSet(ids, slotPath(layout, block)) : null;
      return this.showPlaceOnDisk(holder ?? chainItem(layout, block));
    } else return;
    this.showSheet("disk");
  }

  /** A place of the set list: sheet I shows it in its folder, selected. */
  async showPlaceOnDisk(id: number): Promise<void> {
    await this.goToPlace(id);
    this.showSheet("disk");
  }

  private enterKeeping(to: Descent): Promise<void> {
    if (this.heading === null && !this.navigating() && to.id === this.store.get().current?.id) return Promise.resolve();
    return this.travel(() => this.nodes.get(to.id), { keep: to.keep });
  }

  /** Back or forward in the browser, or a hand-edited hash. */
  async historyChanged(): Promise<void> {
    if (this.store.get().switchingRoot) return;
    const sheet = sheetFromHash(this.history.hash());
    this.showSheet(sheet, false);
    const { status, current } = this.store.get();
    if (!status || !current) return;
    const path = pathFromHash(this.history.hash()) ?? status.rootPath;
    await this.travel(() => this.resolveNearest(path, status.rootPath, true), { mode: "replace", address: path });
  }

  private writeAddress(path: string, mode: HistoryMode, sheet: Sheet): void {
    const hash = hashFor(path, this.store.get().status?.rootPath ?? path, sheet);
    if (mode === "none" || hash === normalizeHash(this.history.hash())) return;
    if (mode === "push") this.history.push(hash);
    else this.history.replace(hash);
  }

  /**
   * Shows another folder, with `keep` selected. The old map, place, index and
   * key stay until the map and the first page of the index of the new folder
   * are here; then all of them change in one store update.
   */
  private async show(node: NodeInfo, mode: HistoryMode, keep: number | null = null): Promise<void> {
    this.nodes.put(node);
    const seq = ++this.navigation;
    this.target = node.id;
    this.targetNode = node;
    this.treemapAbort?.abort();
    this.childrenAbort?.abort();
    const mapAbort = new AbortController();
    const listAbort = new AbortController();
    this.treemapAbort = mapAbort;
    this.childrenAbort = listAbort;
    // Missing shares do not prevent the map from opening.
    const breakdown = this.breakdowns.get(node.id).catch(() => null);
    const viewport = this.store.get().viewport;
    const withMap = viewport.width >= 1 && viewport.height >= 1;
    if (withMap) this.store.update({ layoutLoading: true });
    let layout: TreemapLayout | null = null;
    let page: ChildrenPage;
    let kept: NodeInfo | null = null;
    try {
      [layout, page, kept] = await Promise.all([
        withMap ? this.requestTreemap(node.id, viewport, mapAbort.signal) : null,
        this.api.children(node.id, 0, CHILDREN_PAGE + CHILDREN_SLACK, listAbort.signal),
        keep !== null ? this.nodes.get(keep).catch(() => null) : null,
      ]);
    } catch (e) {
      if (seq === this.navigation) {
        this.landed = seq;
        this.store.update({ layoutLoading: false });
      }
      this.handleError(e);
      return;
    }
    const known = await settledWithin(breakdown, BREAKDOWN_WAIT_MS);
    if (seq !== this.navigation || node.scanId !== this.api.scanId) return;
    this.landed = seq;
    if (page.scanId !== node.scanId || page.id !== node.id || (layout && layout.scanId !== node.scanId)) {
      this.store.update({ layoutLoading: false });
      return;
    }
    // A folder change by the user is a change of sheet I, so the page shows sheet I.
    const shownSheet: Sheet = mode === "push" ? "disk" : this.store.get().sheet;
    this.writeAddress(mode === "replace" && kept?.kind === Kind.File ? kept.path : node.path, mode, shownSheet);
    const items = page.items.slice(0, keptChildren(page.items.length, 0, page.total, CHILDREN_PAGE));
    const { sheetBreakdown: sheet, current, setDeletion } = this.store.get();
    // On sheet II the map of the folder waits for sheet I.
    const onSet = shownSheet === "set";
    if (onSet) this.diskLayout = layout ?? this.diskLayout;
    this.store.update({
      current: node,
      aggregate: null, folderContents: false,
      ...(shownSheet !== this.store.get().sheet ? this.sheetChange(shownSheet) : {}),
      // Only a replacement scan resolves the warning. Browsing the same tree is not a check.
      ...(setDeletion?.phase === "unknown" && current && current.scanId !== node.scanId ? { setDeletion: null } : {}),
      ...(layout && !onSet ? { layout, layoutLoading: false } : {}),
      ...(onSet ? { layoutLoading: false } : {}),
      selection: kept ? kept.id : null,
      selectionInfo: kept,
      trail: kept && stepIndex(trailSteps(node, this.store.get().trail), kept.id) >= 0 ? this.store.get().trail : kept,
      hover: null,
      hoverInfo: null,
      menu: null,
      children: { dirId: page.id, total: page.total, items, loading: false },
      sheetBreakdown: known.done ? known.value : sheet?.id === node.id && sheet.scanId === node.scanId ? sheet : null,
    });
    if (keep !== null && !kept) this.select(keep);
    this.refreshMapNames();
    this.rules.folderShown();
    if (!known.done) {
      void breakdown.then((b) => {
        if (this.api.scanId === node.scanId && this.store.get().current?.id === node.id) this.store.update({ sheetBreakdown: b });
      });
    }
    if (onSet) this.syncSetMap();
    else if (!layout || !fits(layout, this.store.get().viewport)) await this.loadTreemap();
  }

  private navigating(): boolean {
    return this.landed !== this.navigation;
  }

  // Data loads

  async loadZoomNames(signal: AbortSignal): Promise<void> {
    const { layout, camera, zoomNames } = this.store.get();
    if (!layout || camera.zoom <= 1 || (zoomNames?.source === layout && zoomNames.scale >= camera.zoom)) return;
    const scale = 2 ** Math.ceil(Math.log2(camera.zoom));
    try {
      const result = await this.api.treemap({
        id: layout.rootId, w: layout.width, h: layout.height, minPx: MIN_PX, maxRects: MAX_RECTS, collapse: true,
        labelW: Math.max(1, Math.floor(LABEL_MIN_W / scale)),
        labelH: Math.max(1, Math.floor(LABEL_MIN_H / scale)),
        ...(layout.set ? { set: true } : {}),
      }, signal);
      if (signal.aborted || this.store.get().layout !== layout || this.store.get().camera.zoom <= 1 ||
          result.scanId !== layout.scanId || result.rootId !== layout.rootId || result.set?.revision !== layout.set?.revision) return;
      this.store.update({ zoomNames: { source: layout, scale, labels: result.labels, values: result.values } });
    } catch {
      // The map stays usable with its original names if extra lettering is unavailable.
    }
  }

  private requestTreemap(id: number, viewport: Viewport, signal: AbortSignal, set = false): Promise<TreemapLayout> {
    return this.api.treemap(
      {
        id,
        w: clampSide(viewport.width),
        h: clampSide(viewport.height),
        minPx: MIN_PX,
        maxRects: MAX_RECTS,
        collapse: true,
        labelW: LABEL_MIN_W,
        labelH: LABEL_MIN_H,
        places: !!this.store.get().status?.rules,
        entities: !!this.store.get().status?.rules,
        ...(set ? { set } : {}),
      },
      signal,
    );
  }

  /**
   * Asks again for the map when its places are missing or of an older
   * revision while the status says the rules are ready.
   */
  private refreshMapNames(): void {
    const state = this.store.get();
    const summary = state.status?.rules;
    if (!summary) return;
    const stale = (stamp: RulesStamp | null | undefined) =>
      !stamp || (summary.state === "ready" && (stamp.state !== "ready" || stamp.revision !== summary.revision));
    const layout = state.layout;
    if (layout && !state.layoutLoading && !this.navigating() && stale(layout.placesStamp)) void this.loadTreemap();
  }

  /** A new map of the shown folder (after a resize). A folder change that is on its way asks again when it lands. */
  async loadTreemap(): Promise<void> {
    if (this.store.get().sheet === "set") return this.syncSetMap(true);
    const { current, viewport } = this.store.get();
    if (!current || current.scanId !== this.api.scanId || viewport.width < 1 || viewport.height < 1 || this.navigating()) return;
    this.treemapAbort?.abort();
    const abort = new AbortController();
    this.treemapAbort = abort;
    this.store.update({ layoutLoading: true });
    try {
      const layout = await this.requestTreemap(current.id, viewport, abort.signal);
      if (this.treemapAbort !== abort) return;
      // Sheet II opened meanwhile: the map waits for sheet I.
      if (this.store.get().sheet === "set") {
        this.diskLayout = layout;
        return;
      }
      this.store.update({ layout, layoutLoading: false, ...this.hoverOn(layout) });
    } catch (e) {
      if (this.treemapAbort === abort) this.store.update({ layoutLoading: false });
      this.handleError(e);
    }
  }

  /**
   * Sheet II: shows the map of its view, at once when the page has one that
   * fits (the map of sheet I at the scan root serves too), else when it comes;
   * the map before stays until then. `again`: ask also for a map that fits
   * (a new size or updated folder names).
   */
  async syncSetMap(again = false): Promise<void> {
    const state = this.store.get();
    const scanId = this.api.scanId;
    if (state.sheet !== "set" || state.phase !== "ready" || scanId === null || state.current?.scanId !== scanId) return;
    const view = setMapView(state);
    const revision = knownSetRevision(state);
    const wanted = (l: TreemapLayout | null): l is TreemapLayout => isSetMapFor(l, view, scanId, revision);
    const known = [state.layout, this.setMaps.get(view) ?? null, this.diskLayout].filter(wanted);
    const have = known.find((l) => fits(l, state.viewport)) ?? known[0] ?? null;
    if (have && have !== state.layout) this.store.update({ layout: have, ...this.hoverOn(have) });
    const { viewport } = state;
    if (viewport.width < 1 || viewport.height < 1 || (have && !again && fits(have, viewport))) {
      if (have) this.dropSetMapRequest();
      return;
    }
    await this.requestSetMap(view, scanId, revision, viewport, false);
  }

  /**
   * Sheet I: asks ahead for the map of sheet II at the size it will have
   * there, so that the first switch shows the right map at once: never the
   * map of sheet I stretched to the new size first.
   */
  async prefetchSetMap(size: { width: number; height: number }): Promise<void> {
    const state = this.store.get();
    const scanId = this.api.scanId;
    if (state.sheet !== "disk" || state.phase !== "ready" || scanId === null || size.width < 1 || size.height < 1) return;
    const view = setMapView(state);
    const revision = knownSetRevision(state);
    const viewport = { ...state.viewport, width: size.width, height: size.height };
    const ready = (l: TreemapLayout | null) => !!l && isSetMapFor(l, view, scanId, revision) && fits(l, viewport);
    if (ready(state.layout) || ready(this.setMaps.get(view) ?? null)) return;
    await this.requestSetMap(view, scanId, revision, viewport, true);
  }

  /** One request at a time for a map of sheet II; the map shows when it is still the one sheet II wants. */
  private async requestSetMap(view: SetMapView, scanId: number, revision: number | null, viewport: Viewport, ahead: boolean): Promise<void> {
    const key = `${view}|${scanId}|${view === "only" ? revision : ""}|${clampSide(viewport.width)}x${clampSide(viewport.height)}`;
    if (this.setMapAbort && this.setMapKey === key) {
      if (!ahead) this.setMapAhead = false;
      return;
    }
    this.setMapAbort?.abort();
    const abort = new AbortController();
    this.setMapAbort = abort;
    this.setMapKey = key;
    this.setMapAhead = ahead;
    if (!ahead) this.store.update({ layoutLoading: true });
    try {
      const layout = await this.requestTreemap(ROOT_ID, viewport, abort.signal, view === "only");
      if (this.setMapAbort !== abort) return;
      this.setMapAbort = null;
      this.setMaps.set(view, layout);
      const now = this.store.get();
      const shown = now.sheet === "set" && setMapView(now) === view;
      if (shown) this.store.update({ layout, layoutLoading: false, ...this.hoverOn(layout) });
      else if (!this.setMapAhead) this.store.update({ layoutLoading: false });
    } catch (e) {
      if (this.setMapAbort !== abort) return;
      this.setMapAbort = null;
      // A map asked ahead fails quietly: sheet II asks again when it opens.
      if (this.setMapAhead) return;
      this.store.update({ layoutLoading: false });
      if (view === "only") this.set.readFailed(e);
      else this.handleError(e);
    }
  }

  private dropSetMapRequest(): void {
    if (!this.setMapAbort) return;
    this.setMapAbort.abort();
    this.setMapAbort = null;
    if (!this.setMapAhead) this.store.update({ layoutLoading: false });
  }

  /** The hover on a new map: a row of a list keeps its hover on the block of its item; the pointer hovers again by itself. */
  private hoverOn(layout: TreemapLayout): Pick<AppState, "hover" | "hoverInfo"> {
    const state = this.store.get();
    const hover = state.hover?.source === "list" ? { ...state.hover, slot: layout.slotOf.get(state.hover.id) ?? -1 } : null;
    return { hover, hoverInfo: hover ? state.hoverInfo : null };
  }

  /** "On the disk" or "Only the set" on sheet II. */
  setSetView(view: SetMapView): void {
    if (this.store.get().setView === view) return;
    this.store.update({ setView: view });
    void this.syncSetMap();
  }

  /** The next page of the index; the first page comes with the folder (see show). */
  async loadMoreChildren(): Promise<void> {
    const { children: list, current } = this.store.get();
    if (!list || !current || list.loading || list.items.length >= list.total || this.actionScan() === null) return;
    const offset = list.items.length;
    const abort = new AbortController();
    this.childrenAbort = abort;
    this.store.update((s) => ({ children: s.children && { ...s.children, loading: true } }));
    try {
      const page = await this.api.children(current.id, offset, CHILDREN_PAGE + CHILDREN_SLACK, abort.signal);
      const now = this.store.get().children;
      if (this.childrenAbort !== abort || !now || now.dirId !== page.id || page.scanId !== this.actionScan()) return;
      const got = page.items.slice(0, keptChildren(page.items.length, offset, page.total, CHILDREN_PAGE));
      const items = [...now.items, ...got];
      this.store.update({ children: { dirId: page.id, total: page.total, items, loading: false } });
    } catch (e) {
      if (this.childrenAbort === abort) {
        this.store.update((s) => ({ children: s.children && { ...s.children, loading: false } }));
      }
      this.handleError(e);
    }
  }

  // Pointer and selection

  hoverMap(slot: number, pointer: Pointer): void {
    const { layout, hover } = this.store.get();
    if (!layout || slot < 0 || this.mapActionScan() === null) return this.clearHover();
    const id = layout.id[slot]!;
    const same = hover?.source === "map" && hover.slot === slot;
    this.store.update({
      hover: { id, slot, source: "map", pointer },
      ...(same ? {} : { hoverInfo: null }),
    });
    if (same) return;
    const parentSlot = layout.parent[slot]!;
    const parentId = parentSlot >= 0 ? layout.id[parentSlot]! : -1;
    const infoId = id >= 0 ? id : parentId;
    const stillHovered = () => {
      const now = this.store.get().hover;
      return now?.source === "map" && now.slot === slot && this.store.get().layout === layout;
    };
    this.nodes.get(infoId).then(
      (info) => {
        if (stillHovered() && info.scanId === this.actionScan()) this.store.update({ hoverInfo: info });
      },
      (e) => this.handleError(e),
    );
  }

  /** Fetch the details of a hovered folder list row for the path line and keyboard actions. */
  hoverList(id: number, row = false): void {
    if (this.actionScan() === null) return;
    const layout = this.store.get().layout;
    const slot = layout?.slotOf.get(id) ?? -1;
    this.store.update({ hover: { id, slot, source: "list", pointer: null, ...(row ? { row } : {}) }, hoverInfo: null });
    if (!row) return;
    const stillHovered = () => {
      const now = this.store.get().hover;
      return now?.source === "list" && now.id === id;
    };
    this.nodes.get(id).then(
      (info) => {
        if (stillHovered() && info.scanId === this.actionScan()) this.store.update({ hoverInfo: info });
      },
      (e) => this.handleError(e),
    );
  }

  clearHover(): void {
    this.store.update({ hover: null, hoverInfo: null });
  }

  select(id: number | null, origin: "direct" | "trail" = "direct"): void {
    const selection = id !== null && id >= 0 ? id : null;
    const state = this.store.get();
    const scan = state.current?.scanId;
    if (selection !== null && (scan !== this.api.scanId || (state.layout && state.layout.scanId !== scan))) return;
    if (selection === state.selection && !state.aggregate) {
      if (origin === "direct" && state.trail?.id !== selection && state.selectionInfo?.id === selection) {
        this.store.update({ trail: state.selectionInfo });
      }
      return;
    }
    // The line of a delete that has ended goes away when the user moves on.
    const ended = !deleteRuns(state.deletion);
    // A new choice in the index or on the map anchors Up at that choice.
    // Only explicit steps along the path keep the original file as an anchor.
    const onTrail = origin === "trail" && stepIndex(trailSteps(state.current, state.trail), selection) >= 0;
    this.store.update({ selection, aggregate: null, selectionInfo: null, trail: onTrail ? state.trail : null, ...(ended ? { deletion: null } : {}) });
    if (selection === null) return;
    this.nodes.get(selection).then(
      (info) => {
        if (info.scanId !== scan || this.api.scanId !== scan || this.store.get().selection !== selection) return;
        this.store.update({ selectionInfo: info, trail: this.store.get().trail ?? info });
      },
      (e) => this.handleError(e),
    );
  }

  /**
   * A click on the map selects the block and starts a new trail; a click on
   * the selected block clears the selection. Only a click on this map counts:
   * after a change of folder the first click on the selection keeps it, so a
   * double click after a double click does not clear it. `clearing` runs the
   * clear, so the view can hold the place block first.
   */
  clickSlot(slot: number, clearing: (clear: () => void) => void = (clear) => clear()): void {
    if (this.mapActionScan() === null) return;
    const { layout, selection } = this.store.get();
    const repeat = this.clickedLayout === layout;
    this.clickedLayout = layout;
    if (layout && slot > 0 && layout.kind[slot] === Kind.Other) {
      const current = this.store.get();
      if (current.aggregate?.slot === slot && current.aggregate.layout === layout) return this.select(null);
      const parentId = layout.id[layout.parent[slot]!]!;
      const parent = current.hoverInfo?.id === parentId ? current.hoverInfo : current.current?.id === parentId ? current.current : null;
      const aggregate = { layout, slot, parent };
      this.store.update({ selection: null, selectionInfo: null, trail: null, aggregate, whatIsOpen: false });
      if (!parent) this.nodes.get(parentId).then(
        (info) => { if (this.store.get().aggregate === aggregate) this.store.update({ aggregate: { ...aggregate, parent: info } }); },
        (e) => this.handleError(e),
      );
      return;
    }
    const target = layout && slot > 0 ? chainItem(layout, slot) : -1;
    if (target < 0) {
      this.select(null);
      return;
    }
    if (target === selection) {
      if (repeat) clearing(() => this.select(null));
      return;
    }
    this.select(target);
  }

  /**
   * A click with Shift works on the item under the pointer, as a first click
   * selects it (never a folder up the chain): the set toggle of that item.
   */
  shiftClickSlot(slot: number): void {
    if (this.mapActionScan() === null) return;
    const { layout, current } = this.store.get();
    this.clickedLayout = layout;
    if (layout?.kind[slot] === Kind.Other) return;
    const target = layout && slot > 0 ? chainItem(layout, slot) : null;
    this.select(target);
    if (target === null || target === current?.id) return;
    void this.set.toggle(target);
  }

  /** Up: the selection widens to the folder above it on the trail; with no selection, to the folder of the block under the pointer. */
  widen(): void {
    const to = widenTarget(this.store.get());
    if (!to) return;
    if (to.trail) this.store.update({ trail: to.trail });
    this.select(to.id, "trail");
  }

  /** Down: the selection narrows back along the trail toward the item clicked first. */
  narrow(): void {
    const to = narrowTarget(this.store.get());
    if (to !== null) this.select(to, "trail");
  }

  /** M acts on the current key target. Adding the selection releases it on success. */
  markKeyTarget(): void {
    const state = this.store.get();
    const target = keyTarget(state);
    // The set says why it cannot change now (delete off, a delete runs).
    if (target) void this.set.toggle(target.id);
  }

  /**
   * Mod+Backspace: Delete now of the key target, fixed at the key press, by
   * the one way of a single delete (the system dialog confirms it). An item
   * under the pointer that may not be deleted says why; while a delete runs it
   * says to wait, as every way to start a delete does.
   */
  async deleteKeyTarget(): Promise<void> {
    const scan = this.mapActionScan();
    if (scan === null) return;
    const state = this.store.get();
    const target = keyTarget(state);
    if (!target || state.status?.deleteEnabled !== true) return;
    if (removalPending(state)) return this.notify(WAIT_DELETE_TEXT);
    await this.itemDelete.start(target.id, target.from === "pointer");
  }

  /** The details of a node (cached for the scan). */
  nodeInfo(id: number): Promise<NodeInfo> {
    return this.nodes.get(id);
  }

  toggleLabels(): void {
    this.store.update((s) => ({ labels: !s.labels }));
  }

  openMenu(id: number, isDir: boolean, x: number, y: number): void {
    if (id < 0 || this.actionScan() === null) return;
    this.select(id);
    this.store.update({ menu: { kind: "item", id, isDir, x, y } });
  }

  openMoreMenu(x: number, y: number): void {
    this.store.update({ menu: { kind: "more", x, y } });
  }

  openGroupMenu(slot: number, x: number, y: number): void {
    const { layout } = this.store.get();
    if (!layout || layout.kind[slot] !== Kind.Other || this.mapActionScan() === null) return;
    const parent = layout.parent[slot]!;
    if (parent < 0) return;
    const folder = openTarget(layout, parent);
    this.store.update({ menu: { kind: "group", slot, folder, x, y } });
  }

  showGroupFolder(id: number): void {
    const { current, sheet } = this.store.get();
    this.closeMenu();
    if (sheet !== "disk" || current?.id !== id) {
      void this.navigateTo(id);
      return;
    }
    this.store.update({ folderContents: true });
    this.setPanelOpen(true);
  }

  get menuPending(): boolean {
    return this.pendingMenuKey !== null;
  }

  closeMenu(): void {
    this.pendingMenuKey = null;
    this.store.update({ menu: null });
  }

  /**
   * The menu of the folders from the shown one down to a node, at a point
   * (NaN: at the block of the node). Sizes that the layout does not carry
   * come after, one request per folder.
   */
  async openChainMenu(id: number, x: number, y: number): Promise<void> {
    const scan = this.mapActionScan();
    const { current, phase, commandsOpen, hostDialog, matchesOpen } = this.store.get();
    if (scan === null || !current || id < 0 || phase !== "ready" || commandsOpen || hostDialog || matchesOpen) return;
    const key = ++this.chainKey;
    this.pendingMenuKey = key;
    let info: NodeInfo;
    let shown = current;
    try {
      info = await this.nodes.get(id);
      if (this.pendingMenuKey !== key) return;
      // On sheet II the map shows the scan root: the rows start there.
      const layout = this.store.get().layout;
      if (layout && layout.rootId !== current.id) shown = await this.nodes.get(layout.rootId);
    } catch (e) {
      const active = this.pendingMenuKey === key;
      if (active) this.pendingMenuKey = null;
      if (active || isForbidden(e)) this.handleError(e);
      return;
    }
    if (this.pendingMenuKey !== key) return;
    this.pendingMenuKey = null;
    if (this.mapActionScan() !== scan || info.scanId !== scan || shown.scanId !== scan) return;
    const state = this.store.get();
    const rows = chainRows(state.layout, shown, info);
    if (!rows) return;
    const hot = rows.findIndex((r) => r.item);
    if (hot < 0) return;
    this.store.update({
      menu: { kind: "chain", key, itemId: info.id, info, rows, hot, x, y },
    });
    const missing = rows.filter((r) => r.size === null || r.deletable === null);
    if (missing.length === 0) return;
    const infos = await Promise.all(missing.map((r) => this.nodes.get(r.id).catch(() => null)));
    const menu = this.store.get().menu;
    if (menu?.kind !== "chain" || menu.key !== key) return;
    const known = new Map(missing.map((r, i) => [r.id, infos[i] ?? null]));
    const filled = (r: ChainRow): ChainRow => {
      if (!known.has(r.id)) return r;
      const n = known.get(r.id) ?? null;
      return { ...r, size: r.size ?? n?.allocated ?? null, deletable: r.deletable ?? n?.deletable ?? false, protected: r.protected ?? n?.protected ?? null };
    };
    this.store.update({ menu: { ...menu, rows: menu.rows.map(filled) } });
  }

  /** The row of the chain menu that the map outlines. */
  setChainHot(row: number): void {
    const menu = this.store.get().menu;
    if (menu?.kind === "chain" && menu.hot !== row) this.store.update({ menu: { ...menu, hot: row } });
  }

  private chainRow(row: number): ChainRow | null {
    const menu = this.store.get().menu;
    return menu?.kind === "chain" ? (menu.rows[row] ?? null) : null;
  }

  /** A click on a row of the chain menu selects its folder or item (the row of the shown folder: no selection); the menu stays. */
  selectChainRow(row: number): void {
    const r = this.chainRow(row);
    if (!r) return;
    this.select(r.current ? null : r.id);
    this.setChainHot(row);
  }

  reviewChainFolder(key: number): void {
    const state = this.store.get();
    const node = chainReviewFolder(state);
    if (this.stopped || state.menu?.kind !== "chain" || state.menu.key !== key || !node) return;
    this.closeMenu();
    this.select(node.id);
    // The menu already retrieved these details for the pinned scan.
    // Do not wait for the chart to load or follow a later selection.
    if (this.store.get().selection !== node.id || this.api.scanId !== node.scanId) return;
    this.store.update({ selectionInfo: node, panelOpen: true });
    this.set.reviewDriveFolder(node.id);
  }

  /** "Delete…" of a row: the row is selected and the same delete starts as from the place block. */
  async deleteChainRow(row: number): Promise<void> {
    const r = this.chainRow(row);
    if (!r) return;
    if (removalPending(this.store.get())) return this.notify(WAIT_DELETE_TEXT);
    this.closeMenu();
    this.select(r.current ? null : r.id);
    return this.itemDelete.start(r.id);
  }

  /**
   * Delete now of a row of the index: the row is selected and the same delete
   * starts as from the place block. The index does not know every row's
   * details: a row the server may not delete says so.
   */
  async deleteListRow(id: number): Promise<void> {
    if (this.store.get().homeOpen || this.actionScan() === null) return;
    if (removalPending(this.store.get())) return this.notify(WAIT_DELETE_TEXT);
    this.select(id);
    return this.itemDelete.start(id, true);
  }

  /** The set toggle of a row; the menu stays and its signs follow. */
  toggleChainRowSet(row: number): Promise<void> {
    const r = this.chainRow(row);
    return r ? this.set.toggle(r.id) : Promise.resolve();
  }

  /** A double click or Enter on a row of the chain menu: a folder opens (the item stays selected inside it); the item file is selected. */
  chooseChainRow(row: number): Promise<void> {
    const menu = this.store.get().menu;
    const r = menu?.kind === "chain" ? menu.rows[row] : undefined;
    if (!menu || menu.kind !== "chain" || !r || r.current) return Promise.resolve();
    this.closeMenu();
    if (!r.isDir) {
      this.select(r.id);
      return Promise.resolve();
    }
    // Navigation keeps the deepest member in view even when a collapsed chain was clicked at its head.
    const deepest = menu.rows.at(-1)!.id;
    return this.enterKeeping({ id: r.id, keep: r.id === deepest ? null : deepest });
  }

  // Commands

  /** File manager actions belong only to a supported local session. */
  get canReveal(): boolean {
    return canReveal(this.store.get().status);
  }

  async reveal(id: number | null = this.store.get().selection): Promise<void> {
    this.closeMenu();
    if (id === null || id < 0 || !this.canReveal || this.actionScan() === null) return;
    try {
      await this.api.reveal(id);
    } catch (e) {
      if (isNotFound(e)) this.notify("That item is not in the last scan any more.");
      else this.handleError(e);
    }
  }

  /** Pins a new tree and shows it at the folder shown before, or the nearest one left; false when that failed. */
  private async openTree(source: number | null, scanId: number): Promise<boolean> {
    const { status, current } = this.store.get();
    if (this.stopped || !status || source === null) return false;
    // The result may already be visible or another rescan may have overtaken it.
    // Scan IDs only support equality; an old outcome must not replace another tree.
    if (this.api.scanId === scanId) return current?.scanId === scanId;
    if (this.api.scanId !== source) return false;
    try {
      this.pinScan(scanId);
      const before = this.store.get().current?.path ?? status.rootPath;
      const node = await this.resolveNearest(before, status.rootPath);
      if (this.stopped || node.scanId !== scanId || this.api.scanId !== scanId) return false;
      await this.travel(async () => node, { mode: "replace" });
      return this.store.get().current?.scanId === scanId;
    } catch (e) {
      this.handleError(e);
      return false;
    }
  }

  /**
   * The pale map follows the shape of the status until the first tree is drawn: then the real map
   * has taken its place and the pale one goes. A new size or the names of the guided pass ask it again.
   */
  private async syncShape(): Promise<void> {
    const { status, shape, layout, viewport } = this.store.get();
    if (layout || !status?.shape) {
      // A tree that is ready but not drawn yet keeps the pale map until its own map comes.
      if (shape && (layout || status?.scanId === null)) this.store.update({ shape: null });
      return;
    }
    if (status.scanId !== null) return;
    if (viewport.width < 1 || viewport.height < 1 || this.shapeAsking) return;
    const key = `${viewport.width}x${viewport.height}:${status.shape.finishedUnixMs}:${status.shape.named}`;
    if (shape && key === this.shapeKey) return;
    this.shapeAsking = true;
    try {
      const next = await this.api.shape(viewport.width, viewport.height, LABEL_MIN_W, LABEL_MIN_H);
      if (!this.store.get().layout) this.store.update({ shape: next });
      this.shapeKey = key;
    } catch {
      // The pale map is only a picture: without it the page shows the first scan as before.
    } finally {
      this.shapeAsking = false;
    }
  }

  /**
   * The live map follows `scanning.map` of the status: a new revision asks `scan/map` again, at most
   * once per step of the live map (1 s), at once when the sizes are final. The last sizes stay until
   * the map of this scan is drawn; a stopped or failed scan drops them.
   */
  private async syncLive(): Promise<void> {
    const { status, live, layout } = this.store.get();
    const map = status?.scanning?.map ?? null;
    if (map === null || status?.state !== "scanning") {
      const drawn = live !== null && layout !== null && layout.scanId !== live.base;
      // Stop and a failed rescan both keep the old tree. There is no new layout to wait for.
      const restored = status?.state === "ready" && status.scanId === live?.base;
      const ended = status !== null && (status.state === "cancelled" || status.state === "failed" || (status.state === "scanning" && map === null));
      if (live && (drawn || restored || ended)) {
        this.liveAskedAt = Number.NEGATIVE_INFINITY;
        this.store.update({ live: null });
      }
      return;
    }
    if (this.liveAsking) return;
    const last = map.final === true && live?.sizes.final !== true;
    if (!last && live && live.sizes.revision === map.revision) return;
    const wait = last ? 0 : this.liveAskedAt + LIVE_STEP_MS - this.now();
    if (wait > 0) {
      if (this.liveTimer === undefined) {
        this.liveTimer = setTimeout(() => {
          this.liveTimer = undefined;
          void this.syncLive();
        }, wait);
      }
      return;
    }
    this.liveAsking = true;
    this.liveAskedAt = this.now();
    try {
      const sizes = await this.api.scanMap();
      const now = this.store.get();
      if (sizes && now.status?.state === "scanning") this.store.update({ live: { sizes, base: now.live?.base ?? now.layout?.scanId ?? null } });
    } catch {
      // The live map is only a picture: without it the page shows the scan as before.
    } finally {
      this.liveAsking = false;
    }
    // A status that came during the request may already have a newer revision.
    void this.syncLive();
  }

  /** The inner map of a folder that the running scan has read all of (the fog of the live map). */
  scanFolder(id: number, w: number, h: number): Promise<LiveFolderMap | null | "busy"> {
    return this.api.scanFolder(id, w, h);
  }

  async forgetLastScan(): Promise<void> {
    try {
      await this.api.forgetLastScan();
      this.notify("Forgot the last scan.");
    } catch (e) {
      this.handleError(e);
    }
    await this.poll();
  }

  async scanMount(id: number, scanId: number): Promise<void> {
    const state = this.store.get();
    if (this.startingMount || this.actionScan() !== scanId || state.status?.state === "scanning") return;
    if (removalPending(state) || state.pendingMarks) {
      this.notify(state.pendingMarks ? "Saving marks…" : WAIT_DELETE_TEXT);
      return;
    }
    this.startingMount = true;
    try {
      await this.api.scanMount(id);
    } catch (e) {
      if (e instanceof ApiError && e.code === "scan_running") this.notify("A scan is already running.");
      else if (e instanceof ApiError && e.code === "protected_mount") this.notify("This system folder cannot be added to the map.");
      else if (e instanceof ApiError && e.code === "not_mount") this.notify("The folder is no longer a skipped volume. Rescan to refresh the map.");
      else if (e instanceof ApiError && e.code === "not_found") this.notify("The folder or scan action is unavailable on this host.");
      else this.handleError(e);
    } finally {
      this.startingMount = false;
    }
    await this.poll();
  }

  async rescan(): Promise<void> {
    try {
      const result = await this.api.rescan();
      if (result === "already_running") this.notify("A scan is already running.");
    } catch (e) {
      this.handleError(e);
    }
    await this.poll();
  }

  async cancelScan(): Promise<void> {
    try {
      await this.api.cancelScan();
    } catch (e) {
      this.handleError(e);
    }
    await this.poll();
  }

  resize(width: number, height: number, pixelRatio: number): void {
    const viewport = this.store.get().viewport;
    if (viewport.width === width && viewport.height === height && viewport.pixelRatio === pixelRatio) return;
    const first = viewport.width < 1 || viewport.height < 1;
    this.store.update({ viewport: { width, height, pixelRatio } });
    if (viewport.width === width && viewport.height === height) return;
    void this.syncShape();
    void this.syncLive();
    clearTimeout(this.resizeTimer);
    if (first) void this.loadTreemap();
    else if (this.now() - this.sheetShownAt < SHEET_RESIZE_MS) this.mapForSize();
    else this.resizeTimer = setTimeout(() => void this.loadTreemap(), this.timing.resizeDebounceMs);
  }

  /**
   * Opening the panel on a sheet switch may change the map dimensions.
   * Use a matching cached layout or request one without the resize debounce.
   */
  private mapForSize(): void {
    const state = this.store.get();
    if (state.sheet === "set") return void this.syncSetMap();
    if (state.layout && fits(state.layout, state.viewport)) return;
    void this.loadTreemap();
  }

  async copyPath(id: number | null = this.store.get().aggregate ? null : this.store.get().selection ?? this.store.get().current?.id ?? null): Promise<void> {
    const scan = this.actionScan();
    this.closeMenu();
    if (scan === null || id === null || id < 0) return;
    let node: NodeInfo;
    try {
      node = await this.nodes.get(id);
    } catch (e) {
      return this.handleError(e);
    }
    if (node.id === id && node.scanId === scan && this.actionScan() === scan) {
      await this.copyText(nativePath(node.path, this.store.get().status), "Path copied.");
    }
  }

  /** Copies a text, such as a path or a host installation command; the page never runs it. */
  async copyText(text: string, message: string): Promise<void> {
    if (this.stopped) return;
    try {
      await this.clipboard(text);
      this.notify(message);
    } catch (e) {
      if (e instanceof ClipboardError) this.notify("The browser did not allow access to the clipboard.");
      else this.handleError(e);
    }
  }

  /** Items of the whole scan by name. Errors other than an abort take the usual way, then reject. */
  async searchNames(query: string, signal: AbortSignal): Promise<SearchPage> {
    try {
      return await this.api.search(query, SEARCH_LIMIT, signal);
    } catch (e) {
      // A refused query (400) shows nothing: the box has no row and no toast for it.
      if (!(e instanceof ApiError && e.status === 400)) this.handleError(e);
      throw e;
    }
  }

  /**
   * A search result: a folder opens as the map, a file opens its folder with
   * the file selected. A result of an older tree is found again by its path.
   */
  async goToFound(item: SearchItem, scanId: number | null): Promise<void> {
    const scan = this.actionScan();
    if (scan === null) return;
    const intent = this.intent;
    const before = this.store.get();
    const active = () => {
      const state = this.store.get();
      return this.actionScan() === scan && this.intent === intent && state.current === before.current &&
        state.selection === before.selection && !state.commandsOpen && !state.homeOpen;
    };
    try {
      const node = scanId === this.api.scanId ? await this.nodes.get(item.id) : await this.api.resolve(itemPath(item));
      if (node.scanId !== scan || !active()) return;
      const folder = node.kind === Kind.Dir ? node : await this.nodes.get(node.ancestors.at(-1)?.id ?? 0);
      if (folder.scanId !== scan || !active()) return;
      if (folder.id !== before.current?.id) {
        await this.travel(async () => folder, { keep: folder === node ? null : node.id });
      } else if (folder !== node) this.select(node.id);
    } catch (e) {
      if (!active()) return;
      if (isNotFound(e)) this.notify("That item is not in the last scan any more.");
      else this.handleError(e);
    }
  }

  /** Opens the selected directory, or the directory that holds the selected file. */
  openSelection(): Promise<void> {
    const { selection, selectionInfo } = this.store.get();
    if (selection === null) return Promise.resolve();
    if (selectionInfo && selectionInfo.id === selection && selectionInfo.kind !== Kind.Dir) {
      const parent = selectionInfo.ancestors.at(-1);
      return parent ? this.navigateTo(parent.id) : Promise.resolve();
    }
    const layout = this.store.get().layout;
    const slot = layout?.slotOf.get(selection);
    return this.navigateTo(layout && slot !== undefined && layout.id[slot] === selection ? openTarget(layout, slot) : selection);
  }

  /** Colours of the map from the theme inputs of the page and the light or dark scheme. */
  setTheme(scheme: Scheme, inputs: ThemeInputs = this.inputs): void {
    this.inputs = inputs;
    this.store.update({ palette: createPalette(scheme, inputs) });
  }

  setThemeChoice(theme: ThemeChoice): void {
    this.store.update({ theme });
  }

  /** Keep the active map mounted, including a live scan and the view of sheet II. */
  showHome(): void {
    const state = this.store.get();
    if (this.stopped || state.phase === "no-token" || state.homeOpen || state.driveReview || state.hostDialog || state.matchesOpen) return;
    this.pendingMenuKey = null;
    this.store.update({
      homeOpen: true, commandsOpen: false, whatIsOpen: false, menu: null,
      hover: null, hoverInfo: null, keyFocus: null,
    });
  }

  /**
   * Shows a sheet. The selection, the folder of sheet I, the colour mode and
   * the theme stay; the pointer state clears until the next pointer move.
   */
  showSheet(sheet: Sheet, address = true): void {
    if (this.stopped) return;
    const state = this.store.get();
    if (state.switchingRoot || state.driveReview) return;
    if (state.sheet === sheet) {
      if (state.homeOpen) this.store.update({ homeOpen: false });
      return;
    }
    this.sheetShownAt = this.now();
    // The list of the set is in the right column (the drawer, the bottom sheet): a closed column opens.
    const open = sheet === "set" && !state.panelOpen;
    // Each sheet has its own map: sheet I keeps its map while sheet II shows the scan root.
    let layout: Partial<AppState> = {};
    if (sheet === "set") this.diskLayout = state.layout;
    else {
      this.dropSetMapRequest();
      if (this.diskLayout && this.diskLayout !== state.layout) layout = { layout: this.diskLayout };
      this.diskLayout = null;
    }
    this.store.update({ ...this.sheetChange(sheet), ...layout, homeOpen: false, menu: null, ...(open ? { panelOpen: true } : {}) });
    if (address) {
      const hash = withSheet(this.history.hash(), sheet);
      if (hash !== normalizeHash(this.history.hash())) this.history.replace(hash);
    }
    if (sheet === "set") {
      if (canReview(state.status)) void this.set.refresh(true);
      void this.syncSetMap();
    } else {
      const shown = this.store.get().layout;
      if (shown && !this.navigating() && !fits(shown, this.store.get().viewport)) void this.loadTreemap();
      this.refreshMapNames();
    }
  }

  /** Keep progress and outcomes across sheets, even if an interrupted request ended out of sight. */
  private sheetChange(sheet: Sheet): Partial<AppState> {
    const phase = this.store.get().setDeletion?.phase;
    const drop = phase === "cancelled" || phase === "refused";
    return { sheet, aggregate: null, hover: null, hoverInfo: null, ...(drop ? { setDeletion: null } : {}) };
  }

  setShell(shell: ShellLayout, panelOpen: boolean): void {
    this.store.update({ shell, panelOpen });
  }

  setPanelOpen(open: boolean): void {
    this.store.update({ panelOpen: open });
  }

  togglePanel(): void {
    this.store.update((s) => ({ panelOpen: !s.panelOpen }));
  }

  setWhatIsOpen(open: boolean): void {
    this.store.update({ whatIsOpen: open });
  }

  setCommandsOpen(open: boolean): void {
    if (open && (this.store.get().driveReview || (this.store.get().current && this.actionScan() === null))) return;
    // Find rests while a scan runs with the look of the first scan (add-live-scan-map).
    if (open && findOff(this.store.get())) return;
    this.store.update({ commandsOpen: open, ...(open ? { menu: null } : {}) });
  }

  /** A class of the key in the current colour mode; the same class again clears it. */
  setKeyFocus(cls: number | null): void {
    this.store.update((s) => ({ keyFocus: s.keyFocus === cls ? null : cls }));
  }

  /** Change the colour mode without requesting a new layout. */
  setColour(colour: ColourMode): void {
    const s = this.store.get();
    if (s.colour === colour) return;
    this.store.update({ colour, keyFocus: null });
  }

  toggleColour(): void {
    this.setColour(otherColour(this.store.get().colour));
  }

  setDrawStats(draw: DrawStats): void {
    this.store.update({ draw });
  }

  /** A notice in the status line; one with an action (Undo) stays twice as long. */
  notify(text: string, action?: NoticeAction): void {
    if (this.stopped) return;
    clearTimeout(this.noticeTimer);
    this.noticeRun = action?.run ?? null;
    this.store.update({ notice: text, noticeAction: action?.label ?? null });
    this.noticeTimer = setTimeout(() => {
      this.noticeRun = null;
      this.store.update({ notice: null, noticeAction: null });
    }, action ? this.timing.noticeMs * 2 : this.timing.noticeMs);
  }

  /** The shown notice goes, with its action. */
  dropNotice(): void {
    if (this.store.get().notice === null && this.noticeRun === null) return;
    clearTimeout(this.noticeTimer);
    this.noticeRun = null;
    this.store.update({ notice: null, noticeAction: null });
  }

  /** The action of the shown notice; the notice goes. */
  runNotice(): void {
    const run = this.noticeRun;
    clearTimeout(this.noticeTimer);
    this.noticeRun = null;
    this.store.update({ notice: null, noticeAction: null });
    run?.();
  }

  /** The server does not take the token: stop and ask for the address with a valid one. */
  private denyAccess(): void {
    if (this.api.replaced) this.rememberRemoval();
    this.stop();
    ++this.intent;
    this.landed = ++this.navigation;
    this.targetNode = null;
    this.heading = null;
    this.noticeRun = null;
    this.clickedLayout = null;
    this.diskLayout = null;
    this.setMaps.clear();
    this.breakdowns.setScan(null);
    this.nodes.setScan(null);
    const { palette, theme } = this.store.get();
    this.store.finish({ ...initialState(palette.scheme, theme), phase: "no-token", panelOpen: false });
  }

  private handleError(e: unknown): void {
    if (this.stopped || isAbort(e)) return;
    if (isForbidden(e)) {
      this.api.expire();
      return;
    }
    if (e instanceof StaleScanError || e instanceof NotReadyError) {
      void this.poll();
      return;
    }
    // The host of the page is gone or not connected: the status says how, and brings its sheet.
    if (e instanceof ApiError && (isRemoteDown(e) || e.code === "no_tree")) {
      void this.poll();
      return;
    }
    this.notify(errorText(e));
  }
}

class ClipboardError extends Error {}

async function writeClipboard(text: string): Promise<void> {
  try {
    await navigator.clipboard.writeText(text);
  } catch {
    throw new ClipboardError("clipboard");
  }
}

const NO_CONNECTION = "No connection to the server. Trying again…";

/** 502 of a host tree: the connection is closed, or the host did not answer in time. */
function isRemoteDown(e: ApiError): boolean {
  return e.status === 502 && (e.code === "remote_down" || e.code === "remote_timeout");
}

/** The sheet of a host whose requests fail with 502 before its status says so. */
function droppedRemote(remote: RemoteStatus | { host: string; path: string }, e: ApiError): RemoteStatus {
  return { host: remote.host, path: remote.path, state: "failed", problem: e.code === "remote_timeout" ? "timeout" : "dropped", message: "", localVersion: null };
}

/** The value of a promise if it settles within `ms`. */
async function settledWithin<T>(promise: Promise<T>, ms: number): Promise<{ done: true; value: T } | { done: false }> {
  let timer: ReturnType<typeof setTimeout> | undefined;
  const late = new Promise<{ done: false }>((resolve) => (timer = setTimeout(() => resolve({ done: false }), ms)));
  try {
    return await Promise.race([promise.then((value) => ({ done: true as const, value })), late]);
  } finally {
    clearTimeout(timer);
  }
}

function fits(layout: TreemapLayout, viewport: Viewport): boolean {
  return layout.width === clampSide(viewport.width) && layout.height === clampSide(viewport.height);
}

function clampSide(px: number): number {
  return Math.min(MAX_SIDE, Math.max(1, Math.round(px)));
}

function normalizeHash(hash: string): string {
  return hash === "#" ? "" : hash;
}
