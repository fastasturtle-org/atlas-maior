import { cutHash, fitName } from "../format/names.ts";
import { el } from "./dom.ts";

/** A text element for a name: a hash-like name cut to its ends at once (cutHash), any name cut in the middle (see cutNames) when its box is too narrow. */
/** `hint`: a cut name has its whole name in the native hint; off where the page shows its own tooltip. */
export function cutSpan(tag: "span" | "b", cls: string, text: string, hint = true): HTMLElement {
  const short = cutHash(text);
  return el(tag, { class: cls, text: short, attrs: { "data-cut": text }, ...(short !== text && hint ? { title: text } : {}) });
}

let ruler: CanvasRenderingContext2D | null | undefined;

/**
 * Fit names to their boxes from the original text so a hash or a previous
 * resize never supplies a second ellipsis. Batch the initial reads of box
 * widths. Only a mismatch between the canvas and the DOM needs extra reads.
 */
export function cutNames(root: ParentNode | HTMLElement[], hint = true): void {
  const names = (part: ParentNode) => [...part.querySelectorAll<HTMLElement>("[data-cut]")];
  const items = Array.isArray(root) ? root.flatMap(names) : names(root);
  if (items.length === 0) return;
  ruler ??= typeof document === "undefined" ? null : document.createElement("canvas").getContext("2d");
  for (const e of items) {
    const preferred = cutHash(e.dataset.cut ?? "");
    if (e.textContent !== preferred) e.textContent = preferred;
  }
  // Computed styles are live. Snapshot every width and font before changing the first
  // name, then check the results together to avoid a full layout per row.
  const over = items.filter((e) => e.clientWidth > 0 && e.scrollWidth > e.clientWidth).map((e) => {
    const style = getComputedStyle(e);
    const font = `${style.fontStyle} ${style.fontWeight} ${style.fontSize} ${style.fontFamily}`;
    return { e, room: e.clientWidth, full: e.dataset.cut ?? "", font, spacing: style.letterSpacing };
  });
  if (ruler) {
    for (const { e, room, full, font, spacing } of over) {
      ruler.font = font;
      ruler.letterSpacing = spacing === "normal" ? "0px" : spacing;
      e.textContent = fitName(full, (t) => ruler!.measureText(t).width <= room - 1);
    }
  }
  // A fallback font for CJK or emoji can differ from the canvas measurement.
  const missed = over.filter(({ e }) => e.scrollWidth > e.clientWidth);
  for (const { e, full } of missed) {
    e.textContent = fitName(full, (candidate) => {
      e.textContent = candidate;
      return e.scrollWidth <= e.clientWidth;
    });
  }
  if (hint) for (const { e, full } of over) if (!e.title) e.title = full;
}

/** Cuts the names under `root` again whenever its box changes size (a wider panel, a window resize). */
export function keepNamesCut(root: HTMLElement, hint = true): void {
  if (typeof ResizeObserver === "undefined") return;
  let width = -1;
  new ResizeObserver(() => {
    if (root.clientWidth === width) return;
    width = root.clientWidth;
    cutNames(root, hint);
  }).observe(root);
}
