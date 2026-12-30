// @vitest-environment happy-dom
import { describe, expect, it, vi } from "vitest";
import { revealRow, scrollTopFor } from "../src/views/listscroll.ts";

describe("scrollTopFor", () => {
  // Rows of 20 px; the list starts at 0 with a `../` row, so the first item row is at 20.
  const at = (scrollTop: number, rowIndex: number, view = 100, leading = 20) =>
    scrollTopFor(scrollTop, view, rowIndex * 20, 20, 0, leading);

  it("keeps the position when the row is in view", () => {
    expect(at(100, 7)).toBe(100);
  });
  it("scrolls down so that a row top is at the top edge", () => {
    // Row 9 ends at 200; the least move is 100, which is a row edge already.
    expect(at(0, 9)).toBe(100);
    // A view of 90 px: the least move is 130, the next row edge is 140.
    expect(scrollTopFor(0, 90, 200, 20, 0, 20)).toBe(140);
  });
  it("scrolls up to the top of the row", () => {
    expect(at(100, 3)).toBe(60);
  });
  it("shows the `../` row whole when the first item row is reached", () => {
    expect(at(60, 1)).toBe(0);
    expect(at(10, 1)).toBe(0);
  });
  it("starts at the list origin when the list sits under other content", () => {
    expect(scrollTopFor(500, 100, 320, 20, 300, 20)).toBe(300);
  });
  it("never goes below zero and never past the row", () => {
    expect(scrollTopFor(10, 100, -5, 20, 0, 0)).toBe(0);
    expect(scrollTopFor(0, 10, 100, 20, 0, 0)).toBe(100);
  });
});

/** An area at the page position `top` and rows of a fixed height, with the layout boxes set by hand. */
function rig(rowCount: number, rowHeight: number, viewHeight: number, areaTop = 40) {
  const page = document.createElement("div");
  const area = document.createElement("div");
  const list = document.createElement("ol");
  area.append(list);
  page.append(area);
  document.body.append(page);
  Object.defineProperty(area, "clientHeight", { value: viewHeight });
  area.getBoundingClientRect = () => ({ top: areaTop, height: viewHeight }) as DOMRect;
  const rows: HTMLElement[] = [];
  for (let i = 0; i < rowCount; i++) {
    const row = document.createElement("li");
    row.getBoundingClientRect = () => ({ top: areaTop - area.scrollTop + i * rowHeight, height: rowHeight }) as DOMRect;
    list.append(row);
    rows.push(row);
  }
  return { page, area, rows };
}

describe("revealRow", () => {
  it("changes only the scrollTop of the area, never the scroll of an ancestor", () => {
    const { page, area, rows } = rig(50, 20, 100);
    const scrollIntoView = vi.fn();
    for (const row of rows) row.scrollIntoView = scrollIntoView;
    page.scrollLeft = 0;
    revealRow(rows[20]!, area);
    expect(area.scrollTop).toBe(320);
    expect(scrollIntoView).not.toHaveBeenCalled();
    expect(page.scrollLeft).toBe(0);
    expect(document.documentElement.scrollLeft).toBe(0);
  });
  it("leaves no row cut in half at the top after a move down", () => {
    const { area, rows } = rig(50, 20, 90);
    for (const [i, row] of rows.entries()) row.dataset.up = i === 0 ? "1" : "0";
    revealRow(rows[10]!, area);
    expect(area.scrollTop % 20).toBe(0);
    revealRow(rows[1]!, area);
    expect(area.scrollTop).toBe(0);
  });
  it("does nothing while the area is not on screen", () => {
    const { area, rows } = rig(50, 20, 0);
    revealRow(rows[20]!, area);
    expect(area.scrollTop).toBe(0);
  });
});
