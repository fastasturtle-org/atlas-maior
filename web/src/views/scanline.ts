import { scanLine, type ScanLine } from "../model/scanprogress.ts";
import type { AppState } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";

/**
 * The 2 px progress line along the bottom edge of the top bar. The bar inside
 * is scaled, not resized, so a poll never changes the layout. When the scan
 * ends, the line completes and fades (the CSS class `is-done`); a stopped scan fades where it was. While the scan runs but the
 * filled part has grown by less than a visible amount in the last 2 s, the class `is-still`
 * gives it a quiet moving sheen, so the line shows that the scan is alive.
 */
export const STILL_AFTER_MS = 2000;
/** The smallest growth of the fraction that counts as movement (a pixel or two of a wide bar). */
export const VISIBLE_STEP = 0.002;

export function mountScanLine(line: HTMLElement, store: Store<AppState>): void {
  const bar = line.firstElementChild as HTMLElement;
  let shown: ScanLine["kind"] = "idle";
  // The line of one scan never goes back.
  let reached = 0;
  // The line over the last 2 s (and one older point), and the timer for a scan that stops answering.
  let history: { t: number; f: number }[] = [];
  let timer: ReturnType<typeof setTimeout> | undefined;

  const evaluate = () => {
    const cutoff = Date.now() - STILL_AFTER_MS;
    while (history.length > 1 && history[1]!.t <= cutoff) history.shift();
    const base = history[0];
    line.classList.toggle("is-still", base !== undefined && base.t <= cutoff && reached - base.f < VISIBLE_STEP);
  };
  const stopStill = () => {
    clearTimeout(timer);
    timer = undefined;
    history = [];
    line.classList.remove("is-still");
  };
  const watch = () => {
    history.push({ t: Date.now(), f: reached });
    evaluate();
    clearTimeout(timer);
    timer = setTimeout(evaluate, STILL_AFTER_MS);
  };

  const apply = (next: ScanLine, stopped = false) => {
    if (next.kind === "idle") {
      if (shown === "idle") return;
      shown = "idle";
      stopStill();
      // Complete, then fade; a new scan starts over from the left.
      if (!stopped) bar.style.transform = "scaleX(1)";
      line.classList.remove("is-active", "is-indeterminate");
      line.classList.add("is-done");
      return;
    }
    if (shown === "idle") {
      // A new scan: back to the start without a transition.
      line.classList.remove("is-done");
      bar.style.transition = "none";
      bar.style.transform = "scaleX(0)";
      reached = 0;
      void bar.offsetWidth;
      bar.style.transition = "";
    }
    shown = next.kind;
    line.classList.add("is-active");
    line.classList.toggle("is-indeterminate", next.kind === "indeterminate");
    if (next.kind === "determinate") {
      reached = Math.max(reached, next.fraction);
      bar.style.transform = `scaleX(${reached.toFixed(4)})`;
      watch();
    } else {
      bar.style.transform = "";
      // The moving segment already shows that the scan is alive.
      stopStill();
    }
  };

  store.subscribe((state, prev) => {
    if (state.status !== prev.status) apply(scanLine(state.status), state.status?.cancelled === true);
  });
  apply(scanLine(store.get().status));
}
