// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { mountPanelFit, snapRows } from "../src/views/panelfit.ts";

/** A column whose content height is the index height in its own area, or with all its rows. */
function column(height: number, fixed: number, indexMin: number, indexAll: number) {
  const body = document.createElement("div");
  Object.defineProperty(body, "clientHeight", { get: () => height });
  Object.defineProperty(body, "scrollHeight", {
    get: () => Math.max(height, fixed + (body.classList.contains("is-whole") ? indexAll : Math.min(indexAll, Math.max(indexMin, height - fixed)))),
  });
  return {
    body,
    resize: (h: number) => {
      height = h;
    },
  };
}

describe("one scroller in the margin column", () => {
  let fire: () => void = () => {};
  afterEach(() => {
    vi.useRealTimers();
    vi.unstubAllGlobals();
  });
  const stub = () => {
    vi.useFakeTimers();
    vi.stubGlobal(
      "ResizeObserver",
      class {
        constructor(callback: () => void) {
          fire = () => {
            callback();
            vi.advanceTimersToNextFrame();
          };
        }
        observe() {}
      },
    );
  };

  it("lets the index scroll in its own area while the column fits it at its least height", () => {
    stub();
    const c = column(900, 560, 176, 1400);
    mountPanelFit(c.body, []);
    fire();
    expect(c.body.classList.contains("is-whole")).toBe(false);
  });

  it("scrolls the column as a whole on a window too short for that, and back on a taller one", () => {
    stub();
    const c = column(680, 560, 176, 1400);
    mountPanelFit(c.body, []);
    fire();
    expect(c.body.classList.contains("is-whole")).toBe(true);
    c.resize(760);
    fire();
    expect(c.body.classList.contains("is-whole")).toBe(false);
  });

  it("keeps the scroll position of the column when it stays whole", () => {
    stub();
    const c = column(600, 560, 176, 1400);
    mountPanelFit(c.body, []);
    fire();
    c.body.scrollTop = 300;
    fire();
    expect(c.body.classList.contains("is-whole")).toBe(true);
    expect(c.body.scrollTop).toBe(300);
  });

  it("does nothing while the panel is hidden", () => {
    stub();
    const c = column(0, 560, 176, 1400);
    mountPanelFit(c.body, []);
    fire();
    expect(c.body.classList.contains("is-whole")).toBe(false);
  });

  it("cuts a scrolling index to whole rows, and leaves an index that shows all its rows", () => {
    const list = (room: number, content: number) => {
      const l = document.createElement("ol");
      const li = document.createElement("li");
      li.getBoundingClientRect = () => ({ height: 23 }) as DOMRect;
      l.append(li);
      Object.defineProperty(l, "clientHeight", { get: () => room });
      Object.defineProperty(l, "scrollHeight", { get: () => content });
      return l;
    };
    const cut = list(140, 600);
    snapRows(cut);
    expect(cut.style.maxHeight).toBe("138px");
    const exact = list(138, 600);
    snapRows(exact);
    expect(exact.style.maxHeight).toBe("");
    const all = list(140, 115);
    snapRows(all);
    expect(all.style.maxHeight).toBe("");
  });
});
