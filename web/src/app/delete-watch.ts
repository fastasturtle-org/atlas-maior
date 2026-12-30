import { ApiError, isForbidden } from "../api/errors.ts";
import type { SetDeleteProgress } from "../api/set.ts";
import type { DeleteProgress } from "../api/types.ts";

/** An opaque, JS-safe correlation ID created before sending the request. */
export function newDeleteAttempt(): number {
  const [high, low] = crypto.getRandomValues(new Uint32Array(2));
  return (high & 0xfffff) * 2 ** 32 + low + 1;
}

/** Transport errors, gateway timeouts and unreadable replies can follow an accepted POST. */
export function deletionRefused(e: unknown): boolean {
  if (!(e instanceof ApiError)) return false;
  if (e.code === "not_ready" || e.code === "set_unavailable") return true;
  return e.status >= 400 && e.status < 500 && e.status !== 408 && e.code !== "no_tree";
}

interface Host {
  pollMs: number;
  retryMs: number;
  poll(): Promise<void>;
  handleError(e: unknown): void;
}

interface Attempt {
  attempt?: number;
  scanId: number | null;
  id?: number;
}

/** Poll only the progress GET. Neither a lost acknowledgement nor a lost poll repeats a POST. */
export class DeleteWatch {
  private timer?: ReturnType<typeof setTimeout>;
  private stopped = false;

  stop(): void {
    this.stopped = true;
    clearTimeout(this.timer);
  }

  follow<P extends DeleteProgress | SetDeleteProgress>(
    host: Host,
    expected: Attempt,
    read: () => Promise<P>,
    show: (p: P) => void | Promise<void>,
    interrupted: (phase: "checking" | "unknown") => void,
  ): Promise<void> {
    let misses = 0;
    const poll = async () => {
      if (this.stopped) return;
      let progress: P;
      try {
        progress = await read();
      } catch (e) {
        if (this.stopped) return;
        if (isForbidden(e)) return host.handleError(e);
        if (e instanceof ApiError && (e.code === "delete_off" || e.code === "no_tree")) {
          interrupted("unknown");
          void host.poll();
          return;
        }
        interrupted("checking");
        this.timer = setTimeout(poll, host.retryMs);
        return;
      }
      if (this.stopped) return;
      const active = progress.state === "confirming" || progress.state === "removing";
      if (progress.state === "idle" || progress.attempt !== expected.attempt || progress.scanId !== expected.scanId ||
          (expected.id !== undefined && (!("id" in progress) || progress.id !== expected.id))) {
        // A GET can overtake the POST. Allow two more checks after the service is idle.
        // A different job may also have replaced our result, even for the same item.
        misses = active || progress.busy ? 0 : misses + 1;
        if (misses >= 3) {
          interrupted("unknown");
          void host.poll();
          return;
        }
        interrupted("checking");
        this.timer = setTimeout(poll, host.retryMs);
        return;
      }
      await show(progress);
      if (active && !this.stopped) this.timer = setTimeout(poll, host.pollMs);
    };
    return poll();
  }
}
