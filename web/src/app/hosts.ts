import type { ApiClient } from "../api/client.ts";
import { ApiError, errorText } from "../api/errors.ts";
import { refusalText, type HostMove } from "../model/hosts.ts";
import { canOpenHosts, type AppState } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";

export interface HostsHost {
  notify(text: string): void;
  poll(): Promise<void>;
  /** Loads the page again on another tree: a host id, or null for the local tree. */
  go(tree: string | null): void;
}

/**
 * SSH hosts from the page: the dialog "Open SSH host", the way to a host and
 * back, closing a host, and "Connect again". A change of tree loads the page
 * again, so nothing of one tree is left in the page of another.
 */
export class HostActions {
  private asked = 0;

  constructor(
    private readonly api: ApiClient,
    private readonly store: Store<AppState>,
    private readonly host: HostsHost,
  ) {
    store.subscribe((state, prev) => {
      if (!canOpenHosts(state)) {
        if (state.hostDialog) this.closeDialog();
        return;
      }
      const opened = (state.commandsOpen && !prev.commandsOpen) || (state.menu?.kind === "more" && prev.menu?.kind !== "more") ||
        (state.homeOpen && !prev.homeOpen);
      if (opened || !canOpenHosts(prev)) void this.loadSources();
    });
  }

  /** The open hosts, for "Go to <host>". A server without hosts has none. */
  async loadSources(): Promise<void> {
    if (!canOpenHosts(this.store.get())) return;
    try {
      const hosts = await this.api.sources();
      if (canOpenHosts(this.store.get())) this.store.update({ hosts });
    } catch {
      // A server without the route, or a moment without connection: the commands keep the list they had.
    }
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
    if (!canOpenHosts(this.store.get()) || this.store.get().hostDialog) return;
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
    if (!dialog || dialog.busy || !canOpenHosts(this.store.get())) return;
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
      if (!this.store.get().hostDialog) {
        if (opened.created) await this.api.closeHost(opened.id);
        return;
      }
      this.host.go(opened.id);
    } catch (e) {
      const now = this.store.get().hostDialog;
      const text = (e instanceof ApiError && refusalText(e.code)) || errorText(e);
      if (now && asked === this.asked) this.store.update({ hostDialog: { ...now, busy: false, error: text } });
    }
  }

  back(): void {
    this.host.go(null);
  }

  goTo(id: string): void {
    this.host.go(id);
  }

  /** Closes the host of this page, then goes to this computer. */
  async close(): Promise<void> {
    const tree = this.store.get().tree;
    if (tree === null) return;
    try {
      await this.api.closeHost(tree);
    } catch (e) {
      // Closed already (404 no_tree): the way back is the same.
      if (!(e instanceof ApiError && e.status === 404)) {
        this.host.notify(errorText(e));
        return;
      }
    }
    this.host.go(null);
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
