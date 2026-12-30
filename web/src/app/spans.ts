/**
 * Named spans on the performance timeline ("maior:treemap:parse", ...), so
 * that `pnpm perf` and the browser profiler can split the time of a map.
 */
let count = 0;

export function span(name: string, start: number, end: number = performance.now()): void {
  if (typeof performance === "undefined" || typeof performance.measure !== "function") return;
  if (++count > 4000) {
    performance.clearMeasures();
    count = 0;
  }
  performance.measure(`maior:${name}`, { start, end });
}
