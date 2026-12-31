import { formatDuration, formatSize, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import type { ScanStatus } from "../api/types.ts";

/** The line never reaches its end before the scan does: the estimate can be low. */
export const SCAN_FRACTION_CAP = 0.97;

/** The time left shows from this point on: the first seconds give no steady rate. */
export const TIME_LEFT_AFTER_MS = 3000;

/**
 * The progress line of a running scan.
 * idle: no scan runs.
 * determinate: the server gives an estimate; fraction is 0..SCAN_FRACTION_CAP.
 * indeterminate: no estimate.
 */
export type ScanLine = { kind: "idle" } | { kind: "determinate"; fraction: number } | { kind: "indeterminate" };

/** Share of the estimate that is done, or null when there is no estimate. */
export function scanFraction(items: number, expected: number | null): number | null {
  if (expected === null || !Number.isFinite(expected) || expected <= 0) return null;
  if (!Number.isFinite(items) || items <= 0) return 0;
  return Math.min(SCAN_FRACTION_CAP, items / expected);
}

interface Estimate {
  items: number;
  expected: number | null;
  source: "last_scan" | "volume" | null;
  elapsedMs: number;
}

function estimateOf(status: ScanStatus | null): Estimate | null {
  if (status?.state !== "scanning" || !status.scanning) return null;
  const p = status.scanning;
  return { items: p.files + p.dirs, expected: p.expected?.items ?? null, source: p.expected?.source ?? null, elapsedMs: p.elapsedMs };
}

export function scanLine(status: ScanStatus | null): ScanLine {
  if (status?.state !== "scanning") return { kind: "idle" };
  const e = estimateOf(status);
  const fraction = scanFraction(e?.items ?? 0, e?.expected ?? null);
  return fraction === null ? { kind: "indeterminate" } : { kind: "determinate", fraction };
}

/** The server gives an estimate for the running scan. */
export function scanHasEstimate(status: ScanStatus | null): boolean {
  const e = estimateOf(status);
  return e !== null && scanFraction(e.items, e.expected) !== null;
}

/** What the status line says about the time left. */
export type TimeLeft =
  | { kind: "none" }
  /** seconds: rounded to a step; rough: the estimate is rough (the used nodes of a volume). */
  | { kind: "left"; seconds: number; rough: boolean }
  /** The rate fell: the estimate is above the last number by more than one step, so no number shows. */
  | { kind: "slow" }
  | { kind: "finishing" };

export const NO_TIME_LEFT: TimeLeft = { kind: "none" };

/** The rate of the last seconds of the scan; the overall rate until the window has this much data. */
export const RATE_WINDOW_MS = 10_000;
export const RATE_WINDOW_MIN_MS = 3000;
/** Above this share of the estimate the scan is "finishing…": the estimate may be too high or too low. */
export const FINISHING_FRACTION = 0.9;
/**
 * A time left above this many times the elapsed time is not an honest number. The rule starts
 * after the first minute: a long scan at a steady rate must not start with "finishing…".
 */
export const FINISHING_LEFT_PER_ELAPSED = 3;
export const FINISHING_LEFT_AFTER_MS = 60_000;
/** After a slow part the estimate must stay within one step for this long before its number shows. */
export const SLOW_STEADY_MS = 5000;

/** The step of the shown seconds: 5 s up to 5 minutes, 10 s above. */
export function timeLeftStep(seconds: number): number {
  return seconds < 300 ? 5 : 10;
}

function roundToStep(seconds: number): number {
  const step = timeLeftStep(seconds);
  return Math.round(seconds / step) * step;
}

/** "about 0:25 left", "roughly 0:25 left" for a rough estimate, or "finishing…"; null when there is nothing to show. */
export function timeLeftText(left: TimeLeft): string | null {
  switch (left.kind) {
    case "none":
      return null;
    case "finishing":
      return "finishing…";
    case "slow":
      return "slow part…";
    case "left":
      return `${left.rough ? "roughly" : "about"} ${formatDuration(left.seconds * 1000)} left`;
  }
}

interface Sample {
  t: number;
  items: number;
}

/**
 * The time left of one running scan, from the polls of its status. The time axis is the elapsed
 * time of the server, so the result depends only on the statuses seen, not on the page clock.
 *
 * The rate is that of the last 10 s (the overall rate in the first seconds). A countdown does
 * not count up: the shown number falls freely and may be at most one step above the lowest
 * number it had. When the estimate goes higher than that, the scan has a slow part and the text
 * is "slow part…" without a number. The number comes back when the estimate is at or below the
 * last number again, or when the estimate has stayed within one step for 5 s (then once, with
 * its new, larger value). The text is "finishing…" when the scan passes 90 % of the estimate or
 * the estimate itself, when the time left would be more than 3 times the elapsed time, and when
 * the number stands still for twice its step (10 s, or 20 s above 5 minutes). The first two
 * and the last one stay until the scan ends.
 */
export class TimeLeftTracker {
  private samples: Sample[] = [];
  private latched = false;
  /** The last shown number, the lowest number since the last big change, the time of the last change. */
  private shown: number | null = null;
  private floor = 0;
  private changedAt = 0;
  /** In a slow part: the raw estimate that has to stay steady, and since when. */
  private slowRef: number | null = null;
  private slowAt = 0;

  reset(): void {
    this.samples = [];
    this.latched = false;
    this.shown = null;
    this.floor = 0;
    this.changedAt = 0;
    this.slowRef = null;
    this.slowAt = 0;
  }

  observe(status: ScanStatus | null): TimeLeft {
    const e = estimateOf(status);
    if (!e) {
      this.reset();
      return NO_TIME_LEFT;
    }
    const last = this.samples[this.samples.length - 1];
    // A new scan: the clock or the count went back.
    if (last && (e.elapsedMs < last.t || e.items < last.items)) this.reset();
    const prev = this.samples[this.samples.length - 1];
    if (!prev || e.elapsedMs > prev.t) {
      this.samples.push({ t: e.elapsedMs, items: e.items });
      // Keep one sample from before the window, so the window spans all of its time.
      while (this.samples.length > 2 && this.samples[1]!.t <= e.elapsedMs - RATE_WINDOW_MS) this.samples.shift();
    }
    const expected = e.expected;
    if (expected === null || !(expected > 0) || !(e.elapsedMs >= TIME_LEFT_AFTER_MS) || !(e.items > 0)) {
      return NO_TIME_LEFT;
    }
    if (this.latched) return { kind: "finishing" };
    if (e.items >= expected || e.items / expected > FINISHING_FRACTION) {
      this.latched = true;
      return { kind: "finishing" };
    }

    const raw = (expected - e.items) / this.rate(e);
    const checked = e.elapsedMs >= FINISHING_LEFT_AFTER_MS;
    if (!Number.isFinite(raw)) return checked ? { kind: "finishing" } : NO_TIME_LEFT;
    if (checked && raw > FINISHING_LEFT_PER_ELAPSED * (e.elapsedMs / 1000)) return { kind: "finishing" };
    if (!this.smooth(raw, e.elapsedMs)) return { kind: "slow" };
    const shown = this.shown!;
    if (shown === 0) return { kind: "finishing" };
    if (e.elapsedMs - this.changedAt > 2 * timeLeftStep(shown) * 1000) {
      this.latched = true;
      return { kind: "finishing" };
    }
    return { kind: "left", seconds: shown, rough: e.source === "volume" };
  }

  /** Items per second: of the window when it has enough data, else the overall rate. */
  private rate(e: Estimate): number {
    const first = this.samples[0]!;
    const span = e.elapsedMs - first.t;
    if (span >= RATE_WINDOW_MIN_MS) return ((e.items - first.items) * 1000) / span;
    return (e.items * 1000) / e.elapsedMs;
  }

  private show(value: number, t: number, floor: number): void {
    if (value !== this.shown) this.changedAt = t;
    this.shown = value;
    this.floor = floor;
    this.slowRef = null;
  }

  /** Updates the shown number; false when the scan is in a slow part and no number shows. */
  private smooth(raw: number, t: number): boolean {
    const target = roundToStep(raw);
    if (this.shown === null) {
      this.show(target, t, target);
      return true;
    }
    if (this.slowRef !== null) {
      if (target <= this.shown) {
        this.show(target, t, target);
        return true;
      }
      if (Math.abs(raw - this.slowRef) > timeLeftStep(target)) {
        this.slowRef = raw;
        this.slowAt = t;
      } else if (t - this.slowAt >= SLOW_STEADY_MS) {
        this.show(target, t, target);
        return true;
      }
      return false;
    }
    if (target <= this.shown) {
      this.show(target, t, Math.min(this.floor, target));
      return true;
    }
    if (target <= this.floor + timeLeftStep(this.floor)) {
      this.show(target, t, this.floor);
      return true;
    }
    this.slowRef = raw;
    this.slowAt = t;
    return false;
  }
}

/** "Scanning… 1,234,567 files · 412 GB · 0:23 · about 0:25 left"; null when no scan runs. */
export function scanningText(status: ScanStatus | null, left: TimeLeft = NO_TIME_LEFT): string | null {
  if (status?.state !== "scanning" || !status.scanning) return null;
  const p = status.scanning;
  const action = p.mount ? `Adding ${safeText(p.mount.path.split("/").at(-1)!)}…` : "Scanning…";
  const text = `${action} ${plural(p.files, "file", "files")} · ${formatSize(p.allocated)} · ${formatDuration(p.elapsedMs)}`;
  const tail = timeLeftText(left);
  return tail === null ? text : `${text} · ${tail}`;
}

/** The reason of a failed scan, in one plain sentence; null when the last scan did not fail. */
export function scanErrorText(status: ScanStatus | null): string | null {
  if (status?.state !== "failed") return null;
  const reason = (status.error ?? "").trim();
  return reason === "" ? "Scan failed." : `Scan failed: ${reason}`;
}
