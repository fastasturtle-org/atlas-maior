import { TimeLeftTracker } from "../model/scanprogress.ts";
import type { AppState } from "./app-state.ts";
import type { Store } from "./store.ts";

/**
 * Keeps `timeLeft` of the state in step with `status`: one observation for each status the page
 * receives, in order. The update from inside the listener is applied after the current round.
 */
export function trackTimeLeft(store: Store<AppState>): void {
  const tracker = new TimeLeftTracker();
  store.subscribe((state, prev) => {
    if (state.status !== prev.status) store.update({ timeLeft: tracker.observe(state.status) });
  });
}
