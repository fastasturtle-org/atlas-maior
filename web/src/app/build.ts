/**
 * The page keeps the build id of the first status answer. When the server is
 * restarted with other page files, a later answer has another id and the page
 * reloads itself once, so that an open tab never keeps old code.
 */

export const RELOADED_KEY = "maior.reloaded-for";

export interface BuildDecision {
  /** The id the page counts as its own after this answer. */
  known: string | null;
  reload: boolean;
}

/**
 * known: the id remembered so far; seen: the id of the answer (null or empty
 * from an older server); reloadedFor: the id the page already reloaded for
 * (kept in session storage, so a reload never repeats for one id).
 */
export function decideReload(known: string | null, seen: string | null | undefined, reloadedFor: string | null): BuildDecision {
  if (!seen) return { known, reload: false };
  if (known === null || known === seen) return { known: seen, reload: false };
  if (reloadedFor === seen) return { known: seen, reload: false };
  return { known, reload: true };
}

type SessionStorageLike = Pick<Storage, "getItem" | "setItem">;

export class BuildWatch {
  private known: string | null = null;

  constructor(
    private readonly storage: SessionStorageLike,
    private readonly reload: () => void,
  ) {}

  see(build: string | null | undefined): void {
    const decision = decideReload(this.known, build, this.storage.getItem(RELOADED_KEY));
    this.known = decision.known;
    if (!decision.reload || !build) return;
    this.storage.setItem(RELOADED_KEY, build);
    this.reload();
  }
}
