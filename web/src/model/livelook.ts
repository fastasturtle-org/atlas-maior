import type { Scheme } from "../colors/palette.ts";

// Place inks are already mixed with paper. Keep the finished regions visible through the fog.
export const FOG_STRENGTH: Record<Scheme, number> = { light: 0.72, dark: 0.8 };

/** The page asks for new sizes at most this often; the fog beats this often. */
export const LIVE_STEP_MS = 1000;

export interface LiveTiming {
  /** A beat of the fog this often. */
  stepMs: number;
  /** A rescan: the map before gives way to the fog in this time. */
  startMs: number;
  /** The fog gives way to the map in this time. */
  endMs: number;
}

/** With prefers-reduced-motion: no fades, a beat every 2 s. */
export function liveTiming(reduced: boolean): LiveTiming {
  if (reduced) return { stepMs: 2000, startMs: 0, endMs: 0 };
  return { stepMs: LIVE_STEP_MS, startMs: 600, endMs: 1000 };
}
