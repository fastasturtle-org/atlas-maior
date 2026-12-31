// @vitest-environment happy-dom
import { expect, it, vi } from "vitest";
import { cutNames, cutSpan } from "../src/views/midcut.ts";

it("fits a column of long names before rechecking the first box", () => {
  const context = { measureText: (s: string) => ({ width: s.length }) } as CanvasRenderingContext2D;
  const canvas = vi.spyOn(HTMLCanvasElement.prototype, "getContext").mockReturnValue(context);
  try {
    const list = document.createElement("ol");
    const names = ["Long photo name summer.png", "Long photo name winter.jpg"];
    const cells = names.map((name) => cutSpan("span", "name", name));
    list.append(...cells);
    const reads: number[] = [];
    let width = 12;
    for (const cell of cells) {
      Object.defineProperties(cell, {
        clientWidth: { get: () => width },
        scrollWidth: { get: () => {
          reads.push(cells.filter((c) => c.textContent?.includes("…")).length);
          return cell.textContent!.length;
        } },
      });
    }
    cutNames(list);
    expect(reads).not.toContain(1);
    expect(cells[0]!.textContent).toMatch(/….*\.png$/);
    expect(cells[1]!.textContent).toMatch(/….*\.jpg$/);
    expect(cells.map((c) => c.title)).toEqual(names);
    width = 100;
    cutNames(list);
    expect(cells.map((c) => c.textContent)).toEqual(names);
  } finally {
    canvas.mockRestore();
  }
});
