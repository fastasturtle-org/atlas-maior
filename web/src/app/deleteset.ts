import type { ApiClient } from "../api/client.ts";
import { ApiError, errorText, isForbidden, NotReadyError, StaleScanError } from "../api/errors.ts";
import type { SetDeleteProgress, SetEdit, SetView } from "../api/set.ts";
import { canReview, type NodeInfo, type ScanStatus } from "../api/types.ts";
import { formatFigure, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { currentDriveReview, driveReviewTarget, reviewableDriveFolder } from "../model/drivereview.ts";
import { nativePath } from "../model/platform.ts";
import { placeState, setMove } from "../model/setstate.ts";
import { deletionReport } from "../views/deletelog.ts";
import { markRefusal, outcomeKey, reviewPhase, reviewUnavailable, WAIT_TEXT } from "../views/setmodel.ts";
import { actionScan, canDeleteSet, deleteRuns, displayedScan, mapActionScan, removalPending, type AppState, type DriveReview, type SetDeletion } from "../state/app-state.ts";
import type { TabStorage } from "../state/location.ts";
import type { Store } from "../state/store.ts";
import { deletionRefused, DeleteWatch, newDeleteAttempt } from "./delete-watch.ts";

/** A button of a notice, such as Undo or Show folder. */
export interface NoticeAction {
  label: string;
  run: () => void;
}

const RUNS_TEXT = WAIT_TEXT;
/** The local storage key of the result of a delete that was put away (see outcomeKey). */
export const SEEN_RESULT_KEY = "maior.deleteResultSeen";
/** How many texts of changes the page keeps to name what an undo put back. */
const UNDO_TEXTS = 20;

function lastName(path: string): string {
  const trimmed = path.length > 1 && path.endsWith("/") ? path.slice(0, -1) : path;
  return safeText(trimmed.slice(trimmed.lastIndexOf("/") + 1) || trimmed);
}

function sized(bytes: number): string {
  return bytes > 0 ? ` (${formatFigure(bytes)})` : "";
}

/** What the set actions need from the rest of the controller. */
export interface SetHost {
  notify(text: string, action?: NoticeAction): void;
  /** The shown notice goes (an Undo does not stay next to a delete). */
  dropNotice(): void;
  /** The details of a node of the shown tree. */
  node(id: number): Promise<NodeInfo>;
  handleError(e: unknown): void;
  /** Asks for the status now. */
  poll(): Promise<void>;
  /** Shows a new tree at the folder shown before (or the nearest one left). */
  openTree(source: number | null, scanId: number): Promise<boolean>;
  showSheet(sheet: "disk" | "set"): void;
  showReviewFolder(id: number, path: string, scanId: number, revision: number): Promise<void>;
  clearSelection(): void;
  readonly pollMs: number;
  readonly retryMs: number;
}

/**
 * The delete set: a list of places on the server, chosen by hand, deleted
 * together after one system dialog. The page holds the last view of the set
 * and asks again when the status gives a new revision or a new tree.
 */
export class SetActions {
  private readonly watch = new DeleteWatch();
  private stopped = false;
  private asking: { scan: number | null; check: boolean; done: Promise<void> } | null = null;
  /** The newest revision that a change of this page answered. */
  private revision: number | null = null;
  /** What each change did, by the revision it gave: the notice of its undo names it. */
  private readonly done = new Map<number, string>();
  private offTold = false;
  /** The page asked the server once for a delete that runs or ended before the page loaded. */
  private resumed = false;

  constructor(
    private readonly api: ApiClient,
    private readonly store: Store<AppState>,
    private readonly host: SetHost,
    private readonly session?: TabStorage,
  ) {}

  stop(): void {
    this.stopped = true;
    this.watch.stop();
  }

  /** A new status: fetch the set when it changed on the server or the tree changed. */
  see(status: ScanStatus): void {
    // The old tree stays visible during a mount scan. Keep its hatching while edits are paused.
    const { deleteSet: shown, marksRefreshing } = this.store.get();
    if (status.scanning?.mount && shown && shown.scanId === status.scanId && shown.revision === status.set?.revision) return;
    if (!canReview(status) || !status.set) {
      this.asking = null;
      this.store.update({ deleteSet: null, reviewError: null, marksRefreshing: false });
      return;
    }
    if (status.deleteEnabled && !this.resumed) {
      this.resumed = true;
      if (!this.store.get().deletion) void this.resume();
    }
    if (!marksRefreshing && shown && shown.revision === status.set.revision && shown.scanId === status.scanId) return;
    void this.refresh();
  }

  /** Fetches the set; with check (sheet II) the server also looks at each place on disk. */
  refresh(check = this.store.get().sheet === "set"): Promise<void> {
    const scan = this.api.scanId;
    // Review needs an on-disk check. A read started on Disk may only supply
    // cached values, even when both reads name the same scan and revision.
    const pending = this.asking;
    if (pending && pending.scan === scan && (!check || pending.check)) return pending.done;
    // Keep deletion unavailable after a failed read. The next status poll retries it.
    this.store.update({ marksRefreshing: true });
    const done: Promise<void> = this.api
      .deleteSet(check)
      .then(
        (view) => {
          if (this.stopped || this.asking?.done !== done) return;
          if (scan !== this.api.scanId || view.scanId !== scan) return;
          // A mark can finish while a read of the previous revision is still in flight.
          if (this.revision !== null && view.revision < this.revision) return;
          this.seen(view.revision);
          this.store.update({ deleteSet: view, reviewError: null, marksRefreshing: false, ...this.resultAfter(view.revision) });
        },
        (e: unknown) => {
          if (this.asking?.done === done && scan === this.api.scanId) this.readFailed(e);
        },
      )
      .finally(() => {
        if (this.asking?.done === done) this.asking = null;
      });
    this.asking = { scan, check, done };
    return done;
  }

  /** Both the list and the map of marked items read the shared review file. */
  readFailed(error: unknown): void {
    if (this.stopped) return;
    if (!(error instanceof ApiError) || error.code !== "set_unavailable") return this.host.handleError(error);
    // Status can still report the last good revision. Drop older reads and retry on the next poll.
    this.asking = null;
    this.store.update({
      deleteSet: null, driveReview: null, marksRefreshing: true,
      reviewError: `Review list unavailable. ${safeText(error.message)}`,
    });
  }

  /**
   * The one toggle of a place, by its state: outside the set it adds, a
   * member it removes, inside a set folder it keeps or stops keeping. It never
   * touches a folder above the place; under a kept item it changes nothing and
   * says which kept folder decides.
   */
  toggle(id: number | null, scan = displayedScan(this.store.get())): Promise<void> {
    const state = this.store.get();
    if (id === null || id < 0 || scan === null || scan !== mapActionScan(state, this.api.scanId) || state.driveReview || !this.open()) return Promise.resolve();
    return this.pending(() => this.togglePlace(id));
  }

  reviewDriveFolder(id: number): void {
    const state = this.store.get();
    const review = driveReviewTarget(state);
    if (this.stopped || state.driveReview || !review || review.id !== id ||
        mapActionScan(state, this.api.scanId) !== review.scanId) return;
    this.store.update({ driveReview: review });
  }

  dismissDriveReview(): void {
    this.store.update({ driveReview: null });
  }

  async markDriveFolder(review: DriveReview): Promise<void> {
    const state = this.store.get();
    if (state.driveReview !== review) return;
    this.dismissDriveReview();
    if (this.stopped || !state.selectionInfo || mapActionScan(state, this.api.scanId) !== review.scanId ||
        !currentDriveReview(this.store.get(), review)) return;
    const node = state.selectionInfo;
    await this.pending(() => this.add(node, state,
      () => this.api.markDriveFolder(review.id, review.scanId, review.revision)));
  }

  // Count from the initial node lookup through the server acknowledgement.
  // Two gestures may overlap, including a toggle that removes an existing entry.
  private async pending(work: () => Promise<void>): Promise<void> {
    this.store.update((s) => ({ pendingMarks: s.pendingMarks + 1 }));
    try {
      await work();
    } finally {
      this.store.update((s) => ({ pendingMarks: s.pendingMarks - 1 }));
    }
  }

  private async togglePlace(id: number): Promise<void> {
    const before = this.store.get();
    const set = before.deleteSet;
    if (!set) return this.refresh();
    let node: NodeInfo;
    try {
      node = await this.host.node(id);
    } catch (e) {
      return this.refused(e);
    }
    if (!this.open() || mapActionScan(this.store.get(), this.api.scanId) === null) return;
    if (node.id !== id || node.scanId !== set.scanId || set.scanId !== this.api.scanId) return this.refresh();
    const name = safeText(node.name);
    const move = setMove(placeState(set, node.path));
    switch (move.kind) {
      case "add": {
        const show = reviewableDriveFolder(before, node) && (before.selection !== id || !before.panelOpen || before.sheet !== "disk")
          ? () => void this.host.showReviewFolder(id, node.path, node.scanId, set.revision) : undefined;
        return this.add(node, before, () => this.api.addToSet(id, set.revision), show);
      }
      case "remove":
        return this.removeEntries([move.entry], set.revision);
      case "keep":
        return this.edit(() => this.api.keepInSet(id, set.revision), (edit) =>
          edit.result === "kept" ? `Excluded ${name} (${formatFigure(node.allocated)})` : `${name} is excluded already.`,
        );
      case "unkeep":
        return this.unkeepEntry(move.entry, set.revision);
      case "under-kept": {
        const { scanId, revision } = set;
        const now = this.store.get();
        const exclusion = set.members.flatMap((m) => m.kept).find((k) => k.entry === move.entry && k.path === move.keptPath);
        const folder = exclusion?.id;
        const depth = node.path.slice(move.keptPath.length + 1).split("/").length;
        const text = `Whole folder excluded · ${lastName(move.keptPath)}`;
        if (scanId === null || node.scanId !== scanId || now.status?.scanId !== scanId || now.status.state !== "ready" ||
            now.deleteSet?.scanId !== scanId || now.deleteSet.revision !== revision ||
            folder == null || folder <= 0 || node.ancestors.at(-depth)?.id !== folder) {
          this.host.notify(text);
          return;
        }
        // A gesture on a descendant never edits the exclusion that controls its siblings.
        if (before.menu && before.menu === now.menu) this.store.update({ menu: null });
        if (before.commandsOpen && now.commandsOpen) this.store.update({ commandsOpen: false });
        this.host.notify(text, {
          label: "Show folder",
          run: () => void this.host.showReviewFolder(folder, move.keptPath, scanId, revision),
        });
      }
    }
  }

  private add(node: NodeInfo, before: AppState, send: () => Promise<SetEdit>, showFolder?: () => void): Promise<void> {
    const name = safeText(node.name);
    return this.edit(send, (edit) => {
      if (edit.result === "inside") return `A marked folder holds ${name} already.`;
      if (edit.result === "present") return `${name} is marked to delete already.`;
      // A late reply must not clear a selection made while this mark was in flight.
      const now = this.store.get();
      if (edit.result === "added" && before.sheet === "disk" && now.sheet === "disk" &&
          before.selection === node.id && now.selection === node.id && before.current === now.current &&
          (!before.selectionInfo || before.selectionInfo === now.selectionInfo)) this.host.clearSelection();
      const instead = edit.absorbed > 0 ? `. It includes ${plural(edit.absorbed, "item", "items")} marked before` : "";
      return `Marked ${name} (${formatFigure(node.allocated)}) to delete${instead}`;
    }, nativePath(node.path, before.status), showFolder);
  }

  /** Takes places out of the set as one change. */
  removeEntries(entries: readonly number[], revision = this.store.get().deleteSet?.revision): Promise<void> {
    if (revision === undefined) return this.refresh();
    const view = this.store.get().deleteSet;
    const selected = new Set(entries);
    const members = (view?.members ?? []).filter((m) => selected.has(m.entry));
    const bytes = members.reduce((sum, m) => sum + (m.id === null ? 0 : m.allocated), 0);
    const what = members.length === 1 ? lastName(members[0]!.path) : plural(entries.length, "item", "items");
    return this.change(() => this.api.removeFromSet(entries, revision, view), `Unmarked ${what}${sized(bytes)}`);
  }

  removeEntry(entry: number): Promise<void> {
    return this.removeEntries([entry]);
  }

  /** A kept item goes with the set again. */
  unkeepEntry(entry: number, revision = this.store.get().deleteSet?.revision): Promise<void> {
    if (revision === undefined) return this.refresh();
    const kept = this.store.get().deleteSet?.members.flatMap((m) => m.kept).find((k) => k.entry === entry);
    const what = kept ? `${lastName(kept.path)}${sized(kept.id === null ? 0 : kept.allocated)}` : "The item";
    return this.change(() => this.api.unkeepInSet(entry, revision), `${what} is marked to delete again`);
  }

  /** Empties the set without a question: Undo puts it back. */
  clear(): Promise<void> {
    const set = this.store.get().deleteSet;
    if (!set) return this.refresh();
    const what = `${plural(set.places, "item", "items")}, ${formatFigure(set.allocated)}`;
    return this.change(() => this.api.clearSet(set.revision), `Unmarked all: ${what}`);
  }

  /** An explicit edit has one undo step. */
  private announce(text: string, revision: number): void {
    this.seen(revision);
    this.done.set(revision, text);
    while (this.done.size > UNDO_TEXTS) this.done.delete(this.done.keys().next().value!);
    this.host.notify(text, { label: "Undo", run: () => void this.undo(revision) });
  }

  /**
   * Puts back the set as before its newest change. The revision says which
   * set the owner saw: when the set changed since, the server undoes nothing.
   * An undo never undoes a delete.
   */
  async undo(revision: number | null = this.latest()): Promise<void> {
    if (!this.open(false)) return;
    if (revision === null) return this.host.notify("Nothing to undo.");
    return this.pending(() => this.undoEdit(revision));
  }

  private async undoEdit(revision: number): Promise<void> {
    try {
      const next = await this.api.undoSet(revision);
      const text = this.done.get(revision);
      this.host.notify(text ? `Undone: ${text.charAt(0).toLowerCase()}${text.slice(1)}` : "The marks are back as before the last change.");
      await this.refreshAfter(next);
    } catch (e) {
      await this.refused(e, { undo: true });
    }
  }

  /** The newest revision of the set that the page knows. */
  private latest(): number | null {
    const shown = this.store.get().deleteSet?.revision ?? null;
    if (this.revision === null) return shown;
    return shown === null ? this.revision : Math.max(shown, this.revision);
  }

  private seen(revision: number): void {
    this.revision = this.revision === null ? revision : Math.max(this.revision, revision);
  }

  /**
   * The set can change now. Delete off: the first try of a page load says how
   * to turn it on, later tries are quiet. A running delete: a notice.
   */
  private open(tell = true): boolean {
    const state = this.store.get();
    if (this.stopped || state.phase !== "ready" || !state.status || state.reviewError) return false;
    const scan = actionScan(state, this.api.scanId);
    if (scan === null || (state.deleteSet && state.deleteSet.scanId !== scan)) return false;
    if (!canReview(state.status)) {
      if (tell && !this.offTold) {
        this.offTold = true;
        this.host.notify(reviewUnavailable(state.status));
      }
      return false;
    }
    if (removalPending(state)) {
      this.host.notify(RUNS_TEXT);
      return false;
    }
    return true;
  }

  /**
   * After a reload: a delete that runs is followed again; the result of one
   * that ended is shown again, unless it was put away.
   */
  private async resume(): Promise<void> {
    let progress: SetDeleteProgress;
    try {
      progress = await this.api.setDeleteProgress();
    } catch (e) {
      // The next successful status poll can retry the read, never the removal.
      if (!this.stopped && !isForbidden(e)) this.resumed = false;
      return;
    }
    if (this.stopped || this.store.get().setDeletion || this.store.get().deletion) return;
    if (progress.state === "confirming" || progress.state === "removing") {
      this.store.update({ setDeletion: { phase: progress.state, progress, message: null } });
      return this.follow(progress.attempt, progress.scanId);
    }
    if (!this.store.get().deletionReport &&
        (progress.state === "done" || progress.state === "failed") && !this.wasPutAway(outcomeKey(progress))) {
      const revision = this.store.get().deleteSet?.revision ?? null;
      this.store.update({
        setDeletion: { phase: progress.state, progress, message: null, revision },
        deletionReport: deletionReport(progress),
      });
    }
  }

  /** The result of a finished delete stays until the marks change after it. */
  private resultAfter(revision: number): Partial<AppState> {
    const d = this.store.get().setDeletion;
    if (!d || (d.phase !== "done" && d.phase !== "failed")) return {};
    if (d.revision === undefined || d.revision === null) return { setDeletion: { ...d, revision } };
    if (d.revision === revision) return {};
    if (d.progress) this.putAway(outcomeKey(d.progress));
    return { setDeletion: null };
  }

  /** Starts the delete of the whole set. The server asks in one system dialog; the page only follows. */
  async deleteAll(): Promise<void> {
    const state = this.store.get();
    const { status, deleteSet } = state;
    if (this.stopped || !status || !deleteSet || !canDeleteSet(state)) return;
    this.host.showSheet("set");
    this.host.dropNotice();
    this.store.update({ setDeletion: { phase: "asking", progress: null, message: null }, deletionReport: null });
    const attempt = newDeleteAttempt();
    try {
      if (deleteSet.scanId === null || deleteSet.scanId !== mapActionScan(this.store.get(), this.api.scanId)) {
        throw new StaleScanError(status.scanId);
      }
      await this.api.deleteTheSet(deleteSet.scanId, deleteSet.revision, attempt);
    } catch (e) {
      if (this.stopped) return;
      if (isForbidden(e)) return this.host.handleError(e);
      if (!deletionRefused(e)) {
        this.interrupted("checking");
        return this.follow(attempt, deleteSet.scanId);
      }
      const scanChanged = e instanceof StaleScanError || e instanceof NotReadyError;
      const marksChanged = e instanceof ApiError && e.code === "stale_revision";
      const message = marksChanged
        ? "The marks changed. Review the list again."
        : scanChanged ? "The scan changed. Review the list again." : errorText(e);
      // The refusal is final even if the helper changes during the refresh.
      // Keep submission disabled until the list catches up.
      const refresh = marksChanged || scanChanged || (e instanceof ApiError && e.code === "set_unavailable");
      this.store.update({
        setDeletion: { phase: "refused", progress: null, message },
        ...(refresh ? { marksRefreshing: true } : {}),
      });
      if (scanChanged) await this.host.poll();
      if (refresh) await this.refreshConflict(true);
      return;
    }
    await this.follow(attempt, deleteSet.scanId);
  }

  private interrupted(phase: "checking" | "unknown"): void {
    this.store.update({ setDeletion: { phase, progress: null, message: null } });
    if (phase === "unknown") void this.refreshConflict(true);
  }

  private follow(attempt: number | undefined, scanId: number | null): Promise<void> {
    return this.watch.follow(this.host, { attempt, scanId }, () => this.api.setDeleteProgress(),
      (progress) => this.showProgress(progress), (phase) => this.interrupted(phase));
  }

  private async showProgress(progress: SetDeleteProgress): Promise<void> {
    const current = this.store.get().setDeletion;
    if (!current || !deleteRuns(current)) return;
    const next = (phase: SetDeletion["phase"]) => {
      const finished = phase === "done" || phase === "failed";
      // Only a new request from this tab clears a carried result. A resumed job
      // can replace it with a new warning, but a quiet completion must keep it.
      const report = finished && deletionReport(progress);
      this.store.update({
        setDeletion: { phase, progress, message: null, ...(finished ? { revision: null } : {}) },
        ...(report ? { deletionReport: report } : {}),
      });
    };
    switch (progress.state) {
      case "done":
        next("removing");
        // Restore the disk map before the replacement tree arrives. Keep the
        // review open for anything the owner still needs to read or retry.
        if (progress.result && progress.errors === 0 && progress.members.length > 0 &&
            progress.members.every((m) => m.state === "removed")) this.host.showSheet("disk");
        if (progress.result) await this.host.openTree(progress.scanId, progress.result.scanId);
        if (this.stopped) return;
        next("done");
        this.tellResult();
        await this.refresh(true);
        void this.host.poll();
        return;
      case "cancelled":
        next("cancelled");
        if (removalPending(this.store.get())) void this.host.poll();
        return;
      case "failed":
        next("failed");
        this.tellResult();
        void this.refresh(true);
        void this.host.poll();
        return;
      default:
        if (progress.state !== "idle") next(progress.state);
    }
  }

  /** The result of the delete: on sheet II when it has something to read, else in the status line. */
  private tellResult(): void {
    const { setDeletion, sheet, status, deletionReport } = this.store.get();
    if (!setDeletion || sheet === "set") return;
    const p = setDeletion.progress;
    const result = reviewPhase(setDeletion, status?.rootPath ?? "");
    const read = result.tone === "error" || p?.state === "failed" || (p?.members ?? []).some((m) => m.state === "not_reached");
    if (!read) {
      if (!deletionReport) this.host.notify(result.text);
      return;
    }
    this.host.showSheet("set");
    this.store.update({ setDeletion });
  }

  private async edit(call: () => Promise<SetEdit>, say: (edit: SetEdit) => string, markPath?: string, showFolder?: () => void): Promise<void> {
    try {
      const edit = await call();
      const text = say(edit);
      if (edit.result === "added" || edit.result === "kept") this.announce(text, edit.revision);
      else this.host.notify(text);
      await this.refreshAfter(edit.revision);
    } catch (e) {
      if (e instanceof ApiError && e.code === "protected" && markPath && showFolder) {
        this.host.notify(markRefusal(markPath, e.message), { label: "Show folder", run: showFolder });
      } else await this.refused(e, { markPath });
    }
  }

  private async change(call: () => Promise<number>, text: string): Promise<void> {
    if (!this.open()) return;
    return this.pending(async () => {
      try {
        const revision = await call();
        this.announce(text, revision);
        await this.refreshAfter(revision);
      } catch (e) {
        await this.refused(e);
      }
    });
  }

  private async refreshAfter(revision: number): Promise<void> {
    this.seen(revision);
    const shown: SetView | null = this.store.get().deleteSet;
    if (shown?.revision === revision) return;
    if (this.asking) await this.asking.done;
    await this.refresh();
  }

  private async refreshConflict(check?: boolean): Promise<void> {
    if (this.asking) await this.asking.done;
    if (!this.stopped) await this.refresh(check);
  }

  private async refused(e: unknown, { undo, markPath }: { undo?: boolean; markPath?: string } = {}): Promise<void> {
    const report = (why: string) => this.host.notify(markPath ? markRefusal(markPath, why) : why);
    if (e instanceof ApiError && e.status === 409 && !(e instanceof StaleScanError)) {
      if (e.code === "stale_revision") {
        report(undo ? refusalText(e) : "The marks changed. Review the list and try again.");
        await this.refreshConflict();
      } else if (e.code === "delete_running") {
        this.host.notify(RUNS_TEXT);
      } else {
        report(refusalText(e));
      }
      return;
    }
    if (e instanceof ApiError && e.status === 404) {
      report(markPath ? "Missing from the last scan" : "That item is not in the last scan any more.");
      await this.refresh();
      return;
    }
    this.host.handleError(e);
    // A lost edit reply can still mean the server accepted the change.
    if (!(e instanceof ApiError) || e.status >= 500 || e.status === 408) await this.refreshConflict();
  }

  private get resultStorage(): TabStorage | undefined {
    return this.store.get().tree === null ? globalThis.localStorage : this.session;
  }

  private wasPutAway(key: string): boolean {
    try {
      return this.resultStorage?.getItem(SEEN_RESULT_KEY) === key;
    } catch {
      return false;
    }
  }

  private putAway(key: string): void {
    try {
      this.resultStorage?.setItem(SEEN_RESULT_KEY, key);
    } catch {
      // Private mode: the result may come back after a reload.
    }
  }
}

function refusalText(e: ApiError): string {
  switch (e.code) {
    case "not_in_set":
      return "Only an item inside a marked folder can be excluded.";
    case "stale_revision":
      return "The marks changed in the meantime; nothing was undone.";
    case "nothing_to_undo":
      return "Nothing to undo.";
    case "set_full":
      return "No more items can be marked.";
    default:
      return e.message;
  }
}
