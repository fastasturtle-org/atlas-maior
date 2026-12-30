/**
 * Scrolling of the index. Only the scroll area of the list changes: the
 * browser's `scrollIntoView` also scrolls every ancestor, which moved the
 * whole map sideways in the drawer layout.
 */

/**
 * The new `scrollTop` that shows a row in full. All values are in the
 * coordinates of the scroll area's content. Scrolling down ends with a row
 * edge at the top, and scrolling up starts at a row top, so no row is cut in
 * half at the top. The row just under the leading `../` row scrolls to the
 * start, so the `../` row stays whole.
 *
 * @param origin top of the first row of the list
 * @param leading height of the `../` row, 0 when there is none
 */
export function scrollTopFor(
  scrollTop: number,
  viewHeight: number,
  rowTop: number,
  rowHeight: number,
  origin: number,
  leading: number,
): number {
  const rowBottom = rowTop + rowHeight;
  if (rowTop < scrollTop) {
    return Math.max(0, rowTop - origin <= leading ? origin : rowTop);
  }
  if (rowBottom > scrollTop + viewHeight) {
    if (rowHeight <= 0) return rowBottom - viewHeight;
    const snapped = origin + Math.ceil((rowBottom - viewHeight - origin) / rowHeight) * rowHeight;
    return Math.max(0, Math.min(snapped, rowTop));
  }
  // In view already; a `../` row that is cut stays no longer so.
  return scrollTop > origin && scrollTop < origin + leading ? origin : scrollTop;
}

/**
 * Shows a row of the list by changing the `scrollTop` of the scroll area
 * only. Does nothing when the area is not on screen (a closed panel).
 */
export function revealRow(row: HTMLElement, area: HTMLElement): void {
  if (area.clientHeight <= 0) return;
  const areaBox = area.getBoundingClientRect();
  const rowBox = row.getBoundingClientRect();
  const first = row.parentElement?.firstElementChild as HTMLElement | null | undefined;
  const firstBox = first ? first.getBoundingClientRect() : rowBox;
  const toContent = (y: number) => y - areaBox.top + area.scrollTop;
  const leading = first?.dataset.up === "1" ? firstBox.height : 0;
  const next = scrollTopFor(
    area.scrollTop,
    area.clientHeight,
    toContent(rowBox.top),
    rowBox.height,
    toContent(firstBox.top),
    leading,
  );
  if (next !== area.scrollTop) area.scrollTop = next;
}
