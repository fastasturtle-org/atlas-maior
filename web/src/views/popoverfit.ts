/** The least height of a popover that has to scroll inside. */
const MIN_HEIGHT = 120;
/** The space left between a popover and the edge of the visible area. */
const EDGE = 8;

export interface Placement {
  side: "below" | "above";
  /** A height to limit the popover to, when it fits on neither side as it is. */
  maxHeight: number | null;
}

/**
 * Where a popover goes: below its anchor when it fits there, else above when it fits there,
 * else on the side with more room, limited to that room (it scrolls inside).
 * `below` and `above` are the free pixels on each side in the visible area.
 */
export function placePopover(height: number, below: number, above: number): Placement {
  if (height <= below - EDGE) return { side: "below", maxHeight: null };
  if (height <= above - EDGE) return { side: "above", maxHeight: null };
  const side = below >= above ? "below" : "above";
  return { side, maxHeight: Math.max(MIN_HEIGHT, Math.floor((side === "below" ? below : above) - EDGE)) };
}

/** Puts the open popover of `anchor` in the visible part of its scroll area (or of the window). */
export function fitPopover(popover: HTMLElement, anchor: HTMLElement): void {
  popover.classList.remove("is-above");
  popover.style.maxHeight = "";
  const area = anchor.closest<HTMLElement>(".panel-body")?.getBoundingClientRect();
  const top = Math.max(0, area?.top ?? 0);
  const bottom = Math.min(window.innerHeight, area?.bottom ?? window.innerHeight);
  const box = anchor.getBoundingClientRect();
  const height = popover.getBoundingClientRect().height + EDGE / 2;
  const place = placePopover(height, bottom - box.bottom, box.top - top);
  popover.classList.toggle("is-above", place.side === "above");
  popover.style.maxHeight = place.maxHeight === null ? "" : `${place.maxHeight}px`;
}
