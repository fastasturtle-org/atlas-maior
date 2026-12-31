import type { ApiClient } from "../api/client.ts";
import { errorText, isForbidden, NotReadyError, StaleScanError } from "../api/errors.ts";
import type { DeleteProgress, NodeInfo, ScanStatus } from "../api/types.ts";
import { safeText } from "../format/names.ts";
import { deleteRuns, mapActionScan, removalPending, type AppState, type Deletion } from "../state/app-state.ts";
import { ITEM_ATTEMPT_KEY, type TabStorage } from "../state/location.ts";
import { changed, type Store } from "../state/store.ts";
import { deletionReport } from "../views/deletelog.ts";
import { deleteTarget } from "../views/placemodel.ts";
import { WAIT_DELETE_TEXT } from "../views/setmodel.ts";
import { deletionRefused, DeleteWatch, newDeleteAttempt } from "./delete-watch.ts";
import { span } from "./spans.ts";

/** What the delete of one item needs from the rest of the controller. */
export interface DeleteHost {
  handleError(e: unknown): void;
  poll(): Promise<void>;
  /** Shows a new tree at the folder shown before (or the nearest one left); false when that failed. */
  openTree(source: number | null, scanId: number): Promise<boolean>;
  select(id: number | null): void;
  closeMenu(): void;
  /** The details of a node, from the cache of the page. */
  node(id: number): Promise<NodeInfo>;
  /** A notice of before (an Undo of the set) does not stay next to a delete. */
  dropNotice(): void;
  notify(text: string): void;
  readonly pollMs: number;
  readonly retryMs: number;
}

interface ItemAttempt {
  attempt: number;
  scanId: number;
  id: number;
}

/**
 * Deletes one item: the place of the block ("Delete now…", Mod+Backspace,
 * the command list) or a row of the folder menu. Every way comes here with a
 * node id, and every delete is the same request; the server asks in a system
 * dialog, the page asks nothing itself and only follows the progress.
 */
export class ItemDelete {
  private readonly watch = new DeleteWatch();
  private stopped = false;
  private checked = false;
  private recovering = false;
  private saved: string | null = null;
  private preparing: symbol | null = null;

  constructor(
    private readonly api: ApiClient,
    private readonly store: Store<AppState>,
    private readonly host: DeleteHost,
    private readonly session?: TabStorage,
  ) {
    api.session.addEventListener("abort", () => this.forget(), { once: true });
    store.subscribe((state, prev) => {
      // Hover can move after a key press. Selection, navigation and leaving the map cancel a pending lookup.
      if (this.preparing !== null && (state.status?.scanId !== prev.status?.scanId ||
          changed(state, prev, "tree", "phase", "sheet", "selection", "aggregate", "current", "homeOpen", "switchingRoot") ||
          removalPending(state))) this.cancelPreparation();
      if ((prev.deletionReport && !state.deletionReport) || state.setDeletion?.phase === "asking") this.forget();
    });
  }

  /** Save only the IDs needed to match a progress GET, never a path or a credential. */
  private remember(request: ItemAttempt): void {
    if (!this.session) return;
    this.saved = JSON.stringify({ tree: this.store.get().tree, ...request });
    try {
      this.session.setItem(ITEM_ATTEMPT_KEY, this.saved);
    } catch {
      // Private or full storage cannot preserve progress across reloads.
    }
  }

  private forget(): void {
    if (!this.saved) return;
    try {
      if (this.session?.getItem(ITEM_ATTEMPT_KEY) === this.saved) this.session.removeItem(ITEM_ATTEMPT_KEY);
    } catch {
      // Storage may have been disabled after the request started.
    }
    this.saved = null;
  }

  /** Claim this tab's request before either the map or the review can accept actions. */
  resume(status: ScanStatus): void {
    if (this.checked || this.stopped || !status.deleteEnabled || !this.session) return;
    this.checked = true;
    const state = this.store.get();
    if (state.deletion || state.setDeletion || status.setDeleteState === "confirming" || status.setDeleteState === "removing") return;
    let request: ItemAttempt;
    try {
      const saved = this.session.getItem(ITEM_ATTEMPT_KEY);
      if (!saved) return;
      const { tree, attempt, scanId, id } = JSON.parse(saved);
      if (tree !== state.tree || ![attempt, scanId, id].every((n) => Number.isSafeInteger(n) && n > 0)) return;
      this.saved = saved;
      request = { attempt, scanId, id };
    } catch {
      return;
    }
    this.recovering = true;
    this.store.update({ deletion: { name: "", path: "", phase: "checking", progress: null, message: null } });
    void this.follow(request);
  }

  stop(): void {
    this.stopped = true;
    this.watch.stop();
  }

  /** Only a request that has not yet been sent can be cancelled here. */
  cancelPreparation(): void {
    this.preparing = null;
  }

  async start(id: number | null = deleteTarget(this.store.get())?.id ?? null, explain = false): Promise<void> {
    this.cancelPreparation();
    this.host.closeMenu();
    const state = this.store.get();
    // Every way to start a delete while one runs (a key, a menu, a sign, a command) gets one notice.
    if (state.status?.deleteEnabled && removalPending(state)) return this.host.notify(WAIT_DELETE_TEXT);
    const scan = mapActionScan(state, this.api.scanId);
    if (id === null || scan === null || !this.idle()) return;
    const intent = Symbol();
    this.preparing = intent;
    let info: NodeInfo;
    try {
      info = await this.known(id);
    } catch (e) {
      if (this.preparing === intent) {
        this.cancelPreparation();
        this.host.handleError(e);
      }
      return;
    }
    if (this.preparing !== intent) return;
    this.cancelPreparation();
    // The scan root is never deleted; a delete that started meanwhile goes first.
    if (info.id !== id || info.scanId !== scan || mapActionScan(this.store.get(), this.api.scanId) !== scan ||
        info.ancestors.length === 0 || !this.idle()) return;
    if (!info.deletable) {
      if (explain) this.host.notify(`${safeText(info.name)} cannot be deleted${info.protected ? `: ${safeText(info.protected)}` : ""}.`);
      return;
    }
    this.host.dropNotice();
    const base = { name: info.name, path: info.path, progress: null, message: null };
    this.recovering = false;
    this.store.update({ deletion: { ...base, phase: "asking" }, deletionReport: null });
    const request = { attempt: newDeleteAttempt(), scanId: info.scanId, id: info.id };
    this.remember(request);
    try {
      await this.api.deleteItem(info.id, request.attempt);
    } catch (e) {
      if (this.stopped) return;
      if (isForbidden(e)) return this.host.handleError(e);
      if (deletionRefused(e)) {
        this.forget();
        const message = e instanceof StaleScanError ? "The last scan has changed. Select the item again." : errorText(e);
        this.store.update({ deletion: { ...base, phase: "refused", message } });
        if (e instanceof StaleScanError || e instanceof NotReadyError) void this.host.poll();
        return;
      }
      this.store.update({ deletion: { ...base, phase: "checking" } });
    }
    await this.follow(request);
  }

  private follow(request: ItemAttempt): Promise<void> {
    return this.watch.follow(this.host, request, () => this.api.deleteProgress(), (progress) => this.show(progress), (phase) => {
      if (phase === "unknown") this.forget();
      const current = this.store.get().deletion;
      if (current) this.store.update({ deletion: { ...current, phase, progress: null } });
    });
  }

  private idle(): boolean {
    const state = this.store.get();
    return !this.stopped && !state.homeOpen && !!state.status?.deleteEnabled && !removalPending(state);
  }

  /** The details the page has already (the selection, the shown folder), else from the cache. */
  private known(id: number): Promise<NodeInfo> {
    const { selectionInfo, current } = this.store.get();
    if (selectionInfo?.id === id) return Promise.resolve(selectionInfo);
    if (current?.id === id) return Promise.resolve(current);
    return this.host.node(id);
  }

  private async show(progress: DeleteProgress): Promise<void> {
    const current = this.store.get().deletion;
    if (!current || !deleteRuns(current)) return;
    const path = progress.path;
    const deletion = !current.path && path ? { ...current, path, name: path.slice(path.lastIndexOf("/") + 1) } : current;
    switch (progress.state) {
      case "done":
        return this.finish(deletion, progress);
      case "cancelled":
        this.forget();
        this.store.update({ deletion: { ...deletion, phase: "cancelled", progress, message: null } });
        void this.host.poll();
        return;
      case "failed":
        this.report(deletion, progress, "failed");
        return;
      default:
        if (progress.state !== "idle") this.store.update({ deletion: { ...deletion, phase: progress.state, progress } });
    }
  }

  private report(deletion: Deletion, progress: DeleteProgress, phase: "done" | "failed"): void {
    const report = deletionReport(progress, this.recovering);
    if (!report) this.forget();
    this.store.update({ deletion: { ...deletion, phase, progress, message: progress.problem }, deletionReport: report });
    void this.host.poll();
  }

  /**
   * Shows the new tree at once: the same folder (or the nearest that is left), the parent of the item selected.
   * The last progress goes in first, so the map shows the place erased before the new tree fades in.
   */
  private async finish(deletion: Deletion, progress: DeleteProgress): Promise<void> {
    const start = performance.now();
    this.store.update({ deletion: { ...deletion, phase: "removing", progress } });
    const result = progress.result;
    // A reloaded page may still be opening its initial folder. Let the status poll refresh that map.
    if (!this.recovering && result && (await this.host.openTree(progress.scanId, result.scanId)) &&
        !this.stopped && this.api.scanId === result.scanId && result.parentId !== this.store.get().current?.id) {
      this.host.select(result.parentId);
    }
    if (this.stopped) return;
    this.report(deletion, progress, "done");
    span("delete:refresh", start);
  }
}
