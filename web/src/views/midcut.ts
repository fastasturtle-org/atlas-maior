import { CUT_MIN, cutHash, cutMiddle, cutToWidth, graphemes } from "../format/names.ts";
import { el } from "./dom.ts";

/** A text element for a name: a hash-like name cut to its ends at once (cutHash), any name cut in the middle (see cutNames) when its box is too narrow. */
/** `hint`: a cut name has its whole name in the native hint; off where the page shows its own tooltip. */
export function cutSpan(tag: "span" | "b", cls: string, text: string, hint = true): HTMLElement {
  const short = cutHash(text);
  return el(tag, { class: cls, text: short, attrs: { "data-cut": short }, ...(short !== text && hint ? { title: text } : {}) });
}

let ruler: CanvasRenderingContext2D | null | undefined;

/**
 * Cuts the text of each element with data-cut under `root` in the middle (cutToWidth: the start, "…",
 * the end with the extension) to the width that the layout gives it; a CSS ellipsis stays the last
 * resort. Writes all whole texts first and reads all boxes in one layout. A cut text has its whole
 * text in the hint of the element.
 */
export function cutNames(root: ParentNode, hint = true): void {
  const items = [...root.querySelectorAll<HTMLElement>("[data-cut]")];
  if (items.length === 0) return;
  ruler ??= typeof document === "undefined" ? null : document.createElement("canvas").getContext("2d");
  for (const e of items) if (e.textContent !== e.dataset.cut) e.textContent = e.dataset.cut ?? "";
  const over = items.filter((e) => e.clientWidth > 0 && e.scrollWidth > e.clientWidth + 0.5).map((e) => ({ e, room: e.clientWidth, style: getComputedStyle(e) }));
  for (const { e, room, style } of over) {
    const full = e.dataset.cut ?? "";
    if (ruler) {
      ruler.font = `${style.fontStyle} ${style.fontWeight} ${style.fontSize} ${style.fontFamily}`;
      ruler.letterSpacing = style.letterSpacing === "normal" ? "0px" : style.letterSpacing;
      e.textContent = cutToWidth(full, room - 1, (t) => ruler!.measureText(t).width);
    }
    // A face that the canvas does not measure as the page draws it (a fallback for CJK or emoji): cut on by the box.
    for (let keep = graphemes(e.textContent ?? "").length - 1; e.scrollWidth > e.clientWidth + 0.5 && keep >= CUT_MIN; keep--) e.textContent = cutMiddle(full, keep);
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
