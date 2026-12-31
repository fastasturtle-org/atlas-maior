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
export function cutNames(root: ParentNode, hint = true): void {
  const items = [...root.querySelectorAll<HTMLElement>("[data-cut]")];
  if (items.length === 0) return;
  ruler ??= typeof document === "undefined" ? null : document.createElement("canvas").getContext("2d");
  for (const e of items) {
    const preferred = cutHash(e.dataset.cut ?? "");
    if (e.textContent !== preferred) e.textContent = preferred;
  }
  const over = items.filter((e) => e.clientWidth > 0 && e.scrollWidth > e.clientWidth + 0.5).map((e) => ({ e, room: e.clientWidth, style: getComputedStyle(e) }));
  for (const { e, room, style } of over) {
    const full = e.dataset.cut ?? "";
    if (ruler) {
      ruler.font = `${style.fontStyle} ${style.fontWeight} ${style.fontSize} ${style.fontFamily}`;
      ruler.letterSpacing = style.letterSpacing === "normal" ? "0px" : style.letterSpacing;
      e.textContent = fitName(full, (t) => ruler!.measureText(t).width <= room - 1);
    }
    // A fallback font for CJK or emoji can differ from the canvas measurement.
    if (e.scrollWidth > e.clientWidth) {
      e.textContent = fitName(full, (candidate) => {
        e.textContent = candidate;
        return e.scrollWidth <= e.clientWidth;
      });
    }
    if (hint && !e.title) e.title = full;
  }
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
