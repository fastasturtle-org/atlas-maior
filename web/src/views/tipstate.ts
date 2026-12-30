/**
 * When the map tooltip shows. It waits a delay when the pointer comes onto
 * the map, then stays while the pointer moves from item to item; leaving the
 * map hides it after a short grace, so that a gap between blocks or the map
 * edge does not make it blink.
 */
export type TipPhase = "hidden" | "pending" | "shown" | "leaving";

/** item: the pointer is on an item of the map; leave: it is not; timer: the running timer fired; hide: scroll, navigation, Escape. */
export type TipEvent = "item" | "leave" | "timer" | "hide";

/** What to do with the one timer: start the show delay, start the grace, stop it, or leave it as it is. */
export type TipTimer = "delay" | "grace" | "stop" | "keep";

export interface TipStep {
  phase: TipPhase;
  timer: TipTimer;
}

export const TIP_GRACE_MS = 80;

export function tipStep(phase: TipPhase, event: TipEvent): TipStep {
  if (event === "hide") return { phase: "hidden", timer: "stop" };
  switch (phase) {
    case "hidden":
      return event === "item" ? { phase: "pending", timer: "delay" } : { phase, timer: "keep" };
    case "pending":
      if (event === "timer") return { phase: "shown", timer: "stop" };
      if (event === "leave") return { phase: "hidden", timer: "stop" };
      return { phase, timer: "keep" };
    case "shown":
      return event === "leave" ? { phase: "leaving", timer: "grace" } : { phase, timer: "keep" };
    case "leaving":
      if (event === "item") return { phase: "shown", timer: "stop" };
      if (event === "timer") return { phase: "hidden", timer: "stop" };
      return { phase, timer: "keep" };
  }
}

export function tipVisible(phase: TipPhase): boolean {
  return phase === "shown" || phase === "leaving";
}

/**
 * On one axis: whether the box goes after the pointer (right or below) or
 * before it. It keeps the side it had while it fits between `low` and
 * `high`, so the corner near the pointer stays where it is when the box
 * changes size; it flips only when it would leave that range.
 */
export function tipAfter(pointer: number, size: number, low: number, high: number, offset: number, previous: boolean): boolean {
  const fitsAfter = pointer + offset + size <= high;
  const fitsBefore = pointer - offset - size >= low;
  if (previous) return fitsAfter || !fitsBefore;
  return !fitsBefore && fitsAfter;
}
