import type { ApiClient } from "../api/client.ts";
import { errorText, isForbidden, NotReadyError, StaleScanError } from "../api/errors.ts";
import type { DeleteProgress, NodeInfo } from "../api/types.ts";
import { deleteRuns, displayedScan, type AppState, type Deletion } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { unloggedDeletion } from "../views/deletelog.ts";
import { deleteTarget } from "../views/placemodel.ts";
import { WAIT_DELETE_TEXT } from "../views/setmodel.ts";
import { deletionRefused, DeleteWatch, newDeleteAttempt } from "./delete-watch.ts";
import { span } from "./spans.ts";

/** What the delete of one item needs from the rest of the controller. */
export interface DeleteHost {
  handleError(e: unknown): void;
  poll(): Promise<void>;
  /** Shows a new tree at the folder shown before (or the nearest one left); false when that failed. */
  openTree(scanId: number): Promise<boolean>;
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

/**
 * Deletes one item: the place of the block ("Delete now…", Mod+Backspace,
 * the command list) or a row of the folder menu. Every way comes here with a
 * node id, and every delete is the same request; the server asks in a system
 * dialog, the page asks nothing itself and only follows the progress.
 */
export class ItemDelete {
  private readonly watch = new DeleteWatch();
  private stopped = false;

  constructor(
    private readonly api: ApiClient,
    private readonly store: Store<AppState>,
    private readonly host: DeleteHost,
  ) {}

  stop(): void {
    this.stopped = true;
    this.watch.stop();
  }

  async start(id: number | null = deleteTarget(this.store.get())?.id ?? null): Promise<void> {
    this.host.closeMenu();
    const { status, deletion, setDeletion } = this.store.get();
    // Every way to start a delete while one runs (a key, a menu, a sign, a command) gets one notice.
    if (status?.deleteEnabled && (deleteRuns(deletion) || deleteRuns(setDeletion))) return this.host.notify(WAIT_DELETE_TEXT);
    const scan = displayedScan(this.store.get());
    if (id === null || scan === null || scan !== this.api.scanId || !this.idle()) return;
    let info: NodeInfo;
    try {
      info = await this.known(id);
    } catch (e) {
      return this.host.handleError(e);
    }
    // The scan root is never deleted; a delete that started meanwhile goes first.
    if (info.id !== id || info.scanId !== scan || displayedScan(this.store.get()) !== scan || this.api.scanId !== scan ||
        !info.deletable || info.ancestors.length === 0 || !this.idle()) return;
    this.host.dropNotice();
    const base = { name: info.name, path: info.path, progress: null, message: null };
    this.store.update({ deletion: { ...base, phase: "asking" }, unloggedDeletion: null });
    const attempt = newDeleteAttempt();
    const interrupted = (phase: "checking" | "unknown") => this.store.update({ deletion: { ...base, phase } });
    try {
      await this.api.deleteItem(info.id, attempt);
    } catch (e) {
      if (this.stopped) return;
      if (isForbidden(e)) return this.host.handleError(e);
      if (deletionRefused(e)) {
        const message = e instanceof StaleScanError ? "The last scan has changed. Select the item again." : errorText(e);
        this.store.update({ deletion: { ...base, phase: "refused", message } });
        if (e instanceof StaleScanError || e instanceof NotReadyError) void this.host.poll();
        return;
      }
      interrupted("checking");
    }
    await this.watch.follow(this.host, { attempt, scanId: info.scanId, id: info.id },
      () => this.api.deleteProgress(), (progress) => this.show(progress), interrupted);
  }

  private idle(): boolean {
    const { status, deletion, setDeletion, phase } = this.store.get();
    return !this.stopped && phase === "ready" && !!status?.deleteEnabled && !deleteRuns(deletion) && !deleteRuns(setDeletion);
  }

  /** The details the page has already (the selection, the shown folder), else from the cache. */
  private known(id: number): Promise<NodeInfo> {
    const { selectionInfo, current } = this.store.get();
    if (selectionInfo?.id === id) return Promise.resolve(selectionInfo);
    if (current?.id === id) return Promise.resolve(current);
    return this.host.node(id);
  }

  private async show(progress: DeleteProgress): Promise<void> {
    const deletion = this.store.get().deletion;
    if (!deletion || !deleteRuns(deletion)) return;
    switch (progress.state) {
      case "done":
        return this.finish(deletion, progress);
      case "cancelled":
        this.store.update({ deletion: { ...deletion, phase: "cancelled", progress, message: null } });
        return;
      case "failed":
        this.store.update({
          deletion: { ...deletion, phase: "failed", progress, message: progress.problem },
          unloggedDeletion: unloggedDeletion(progress),
        });
        if (progress.rescan) void this.host.poll();
        return;
      default:
        if (progress.state !== "idle") this.store.update({ deletion: { ...deletion, phase: progress.state, progress } });
    }
  }

  /**
   * Shows the new tree at once: the same folder (or the nearest that is left), the parent of the item selected.
   * The last progress goes in first, so the map shows the place erased before the new tree fades in.
   */
  private async finish(deletion: Deletion, progress: DeleteProgress): Promise<void> {
    const start = performance.now();
    this.store.update({ deletion: { ...deletion, phase: "removing", progress } });
    const result = progress.result;
    if (result && (this.api.scanId ?? 0) <= result.scanId && (await this.host.openTree(result.scanId)) &&
        !this.stopped && this.api.scanId === result.scanId && result.parentId !== this.store.get().current?.id) {
      this.host.select(result.parentId);
    }
    if (this.stopped) return;
    this.store.update({ deletion: { ...deletion, phase: "done", progress, message: null }, unloggedDeletion: unloggedDeletion(progress) });
    span("delete:refresh", start);
    void this.host.poll();
  }
}
