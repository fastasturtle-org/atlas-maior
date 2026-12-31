import { TREE_ID, type OpenHost } from "../api/hosts.ts";
import type { ApiClient } from "../api/client.ts";
import { ApiError, errorText } from "../api/errors.ts";
import { canSwitchSource, refusalText, type HostMove } from "../model/hosts.ts";
import { canOpenHosts, type AppState, type Sheet } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";

export interface HostsHost {
  notify(text: string): void;
  poll(): Promise<void>;
  /** Loads the page again on another tree: a host id, or null for the local tree. */
  go(tree: string | null, sheet?: Sheet): void;
  showSheet(sheet: Sheet): void;
  canReload(): boolean;
  forget(tree: string): void;
}

const SOURCE_REFRESH_MS = 5000;

function sameHost(a: OpenHost, b: OpenHost): boolean {
  return a.id === b.id && a.host === b.host && a.path === b.path && a.state === b.state && a.problem === b.problem;
}

/**
 * SSH hosts from the page: the dialog "Open SSH host", the way to a host and
 * back, closing a host, and "Connect again". A change of tree loads the page
 * again, so nothing of one tree is left in the page of another.
 */
export class HostActions {
  private asked = 0;
  private sourceRequest = 0;
  private nextRefresh = 0;
  private closing = false;
  private stopped = false;

  constructor(
    private readonly api: ApiClient,
    private readonly store: Store<AppState>,
    private readonly host: HostsHost,
  ) {
    store.subscribe((state, prev) => {
      if (!canOpenHosts(state) && state.hostDialog) this.closeDialog();
      const opened = (state.commandsOpen && !prev.commandsOpen) || (state.menu?.kind === "more" && prev.menu?.kind !== "more") ||
        (state.homeOpen && !prev.homeOpen);
      if (opened || state.remote?.state !== prev.remote?.state || (!canOpenHosts(prev) && canOpenHosts(state))) {
        void this.loadSources();
      }
    });
  }

  stop(): void {
    this.stopped = true;
    ++this.asked;
    ++this.sourceRequest;
  }

  /** The broker already knows every connection state. Never poll all the hosts themselves. */
  async loadSources(force = true): Promise<void> {
    const state = this.store.get();
    if (this.stopped || this.api.session.aborted || (state.tree === null && !canOpenHosts(state))) return;
    if (!force && performance.now() < this.nextRefresh) return;
    const next = performance.now() + SOURCE_REFRESH_MS;
    this.nextRefresh = Infinity;
    const request = ++this.sourceRequest;
    try {
      const sources = await this.api.sources();
      const now = this.store.get();
      if (request !== this.sourceRequest || this.api.session.aborted || (now.tree === null && !canOpenHosts(now))) return;
      // A host closed and reopened in another tab can move to the end of
      // the broker's list. Keep existing controls under the same pointer.
      const pending = new Map(sources.hosts.map((host) => [host.id, host]));
      const hosts: OpenHost[] = [];
      for (const old of now.hosts) {
        const current = pending.get(old.id);
        if (current) {
          hosts.push(current);
          pending.delete(old.id);
        } else if (old.id !== now.tree) this.host.forget(old.id);
      }
      hosts.push(...pending.values());
      const { localRoot } = sources;
      if (localRoot === now.localRoot && hosts.length === now.hosts.length && hosts.every((h, i) => sameHost(h, now.hosts[i]!))) return;
      this.store.update({ hosts, localRoot });
    } catch {
      // A server without the route, or a moment without connection: keep the previous list.
    } finally {
      if (request === this.sourceRequest) this.nextRefresh = next;
    }
  }

  /** Commands, Home and both sheet controls share the same check, including after an async request. */
  maySwitch(): boolean {
    const state = this.store.get();
    if (this.stopped || this.closing || this.api.session.aborted || state.phase === "no-token") return false;
    if (!canSwitchSource(state)) {
      this.host.notify(state.pendingMarks ? "Saving marks…" : "Wait for the current operation to finish before switching maps.");
      return false;
    }
    if (!this.host.canReload()) {
      this.host.notify("Allow session storage in this tab to switch maps without losing the connection.");
      return false;
    }
    return true;
  }

  showSheet(tree: string | null, sheet: Sheet): void {
    if (tree === this.store.get().tree) this.host.showSheet(sheet);
    else if ((tree === null || TREE_ID.test(tree)) && this.maySwitch()) this.host.go(tree, sheet);
  }

  /** A command of hostMoves. */
  run(move: HostMove): void {
    if (move.disabled) return;
    if (move.kind === "open") this.openDialog();
    else if (move.kind === "back") this.back();
    else if (move.kind === "close") void this.close();
    else if (move.id !== null) this.goTo(move.id);
  }

  openDialog(): void {
    if (!canOpenHosts(this.store.get()) || this.store.get().hostDialog || !this.maySwitch()) return;
    this.store.update({ hostDialog: { names: [], busy: false, error: null }, commandsOpen: false, menu: null });
    const asked = ++this.asked;
    this.api.sshHosts().then(
      (names) => {
        const dialog = this.store.get().hostDialog;
        if (dialog && asked === this.asked) this.store.update({ hostDialog: { ...dialog, names } });
      },
      () => undefined,
    );
  }

  closeDialog(): void {
    if (this.store.get().hostDialog) this.store.update({ hostDialog: null });
  }

  /** Opens the host (or finds it open) and goes to its tree; a refusal stays in the dialog. */
  async connect(hostText: string, pathText: string): Promise<void> {
    const dialog = this.store.get().hostDialog;
    if (!dialog || dialog.busy || !canOpenHosts(this.store.get()) || !this.maySwitch()) return;
    const host = hostText.trim();
    const path = pathText.trim() || "~";
    if (host === "") {
      this.store.update({ hostDialog: { ...dialog, error: "Type the name of a host." } });
      return;
    }
    const asked = this.asked;
    this.store.update({ hostDialog: { ...dialog, busy: true, error: null } });
    try {
      const opened = await this.api.openHost(host, path);
      // A newer dialog may have reused this host before the first reply.
      if (asked !== this.asked || !canOpenHosts(this.store.get())) return;
      if (!this.store.get().hostDialog || !this.maySwitch()) {
        this.closeDialog();
        if (opened.created) await this.api.closeHost(opened.id);
        void this.loadSources();
        return;
      }
      if (opened.created) this.host.forget(opened.id);
      if (opened.id === this.store.get().tree) {
        this.closeDialog();
        this.host.showSheet(this.store.get().sheet);
      } else this.host.go(opened.id);
    } catch (e) {
      const now = this.store.get().hostDialog;
      const text = (e instanceof ApiError && refusalText(e.code)) || errorText(e);
      if (now && asked === this.asked) this.store.update({ hostDialog: { ...now, busy: false, error: text } });
    }
  }

  back(): void {
    if (this.maySwitch()) this.host.go(null);
  }

  goTo(id: string): void {
    if (TREE_ID.test(id) && this.maySwitch()) this.host.go(id);
  }

  /** Closes the host of this page, then goes to this computer. */
  async close(): Promise<void> {
    const tree = this.store.get().tree;
    if (tree === null || !TREE_ID.test(tree) || !this.maySwitch()) return;
    this.closing = true;
    try {
      await this.api.closeHost(tree);
    } catch (e) {
      // Closed already (404 no_tree): the way back is the same.
      if (!(e instanceof ApiError && e.status === 404)) {
        this.host.notify(errorText(e));
        return;
      }
    } finally {
      this.closing = false;
    }
    if (this.stopped || this.api.session.aborted || tree !== this.store.get().tree) return;
    this.host.forget(tree);
    this.back();
  }

  /** "Connect again" of a failed host: the sheet shows the first step at once. */
  async reconnect(): Promise<void> {
    const remote = this.store.get().remote;
    try {
      await this.api.reconnect();
      if (remote && remote.state !== "ready") this.store.update({ remote: { ...remote, state: "connecting", problem: null, message: "" } });
    } catch (e) {
      // 409 connected: it connects already; the status says how far.
      if (!(e instanceof ApiError && e.status === 409)) this.host.notify(errorText(e));
    }
    await this.host.poll();
  }
}
