import type { Sheet } from "./app-state.ts";
import { canReload, joinTreeHash, splitTreeHash, withSheet, type TabStorage } from "./location.ts";
import { readPosition, sourceSession } from "./source-memory.ts";

/** Each document owns exactly one source. Only its folder and sheet may change in place. */
export class SourceHistory {
  readonly tree: string | null;
  private rest: string;
  restoreFolder: boolean;

  constructor(
    private readonly location: Pick<Location, "pathname" | "search" | "hash">,
    private readonly history: Pick<History, "state" | "pushState" | "replaceState">,
    private readonly session: TabStorage,
    private token: string | null,
  ) {
    const { tree, rest } = splitTreeHash(location.hash);
    this.tree = tree;
    this.rest = rest;
    // A source control first opens the requested sheet at the root. Consume
    // this hint once. A pasted URL, reload or history visit owns its path.
    this.restoreFolder = history.state?.maiorSource === (tree ?? "local") && (rest === "" || rest === "#;2");
    if (this.restoreFolder) history.replaceState(null, "");
  }

  clear(): void {
    this.token = null;
    this.rest = "";
    this.restoreFolder = false;
  }

  canReload(): boolean {
    return canReload(this.token, this.session);
  }

  hash(): string {
    return this.rest;
  }

  private url(tree: string | null, rest: string): string {
    return this.location.pathname + this.location.search + joinTreeHash(tree, rest);
  }

  push(hash: string): void {
    this.history.pushState(null, "", this.url(this.tree, hash));
    this.rest = hash;
    this.restoreFolder = false;
  }

  replace(hash: string): void {
    this.history.replaceState(null, "", this.url(this.tree, hash));
    this.rest = hash;
    this.restoreFolder = false;
  }

  /** The target page validates the remembered folder against its own first full status. */
  open(tree: string | null, sheet?: Sheet): void {
    const desired = sheet ?? readPosition(sourceSession(this.session, tree)).sheet;
    this.history.pushState({ maiorSource: tree ?? "local" }, "", this.url(tree, withSheet("", desired)));
  }

  pop(maySwitch: () => boolean): "stay" | "reload" | "travel" {
    const { tree, rest } = splitTreeHash(this.location.hash);
    if (tree !== this.tree) {
      if (maySwitch()) return "reload";
      // popstate fires after the URL changes. Restore this document's
      // address rather than routing a foreign folder through its client.
      this.push(this.rest);
      return "stay";
    }
    this.restoreFolder = false;
    this.rest = rest;
    return "travel";
  }
}
