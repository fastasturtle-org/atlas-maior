/**
 * One scroller in the margin column of the dock and the drawer. The index
 * scrolls in its own area while the column fits the place block, the index
 * at its least height (2 rows) and the whole key. On a shorter window the column
 * gets the class `is-whole`: it scrolls as a whole, and the index is no
 * scroller of its own (it grows with its rows and "Show more"). So two
 * scroll bars never stand side by side. The bottom sheet always scrolls as
 * one column.
 *
 * An index that scrolls in its own area shows whole rows only: its height is
 * cut down to a whole number of rows, and the rest of the room goes under the key.
 */
export function mountPanelFit(body: HTMLElement, watch: readonly Element[]): void {
  const list = body.querySelector<HTMLElement>(".list");
  const check = () => {
    // Measure the column with the index in its own area; put the class back at once if it still overflows.
    const top = body.scrollTop;
    if (list) list.style.maxHeight = "";
    body.classList.remove("is-whole");
    const whole = body.clientHeight > 0 && body.scrollHeight > body.clientHeight + 1;
    body.classList.toggle("is-whole", whole);
    if (whole) body.scrollTop = top;
    else if (list) snapRows(list);
  };
  if (typeof ResizeObserver === "undefined") return;
  // Snapping changes the list's own height. Keep these writes out of
  // ResizeObserver delivery so the same element can be measured again.
  let frame = 0;
  const observer = new ResizeObserver(() => {
    if (!frame) frame = requestAnimationFrame(() => { frame = 0; check(); });
  });
  for (const element of [body, ...watch, ...(list ? [list] : [])]) observer.observe(element);
}

/** Cuts the area of a scrolling list to whole rows. */
export function snapRows(list: HTMLElement): void {
  const row = list.querySelector("li")?.getBoundingClientRect().height ?? 0;
  const room = list.clientHeight;
  if (!(row > 0) || list.scrollHeight <= room + 1) return;
  const rows = Math.floor((room + 0.5) / row);
  if (rows >= 1 && rows * row < room - 0.5) list.style.maxHeight = `${rows * row}px`;
}
