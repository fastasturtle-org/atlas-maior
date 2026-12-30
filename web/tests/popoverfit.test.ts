import { describe, expect, it } from "vitest";
import { placePopover } from "../src/views/popoverfit.ts";

describe("where the popover goes", () => {
  it("stays below the block when it fits there", () => {
    expect(placePopover(200, 400, 100)).toEqual({ side: "below", maxHeight: null });
  });

  it("goes above when it does not fit below but fits above", () => {
    expect(placePopover(300, 150, 500)).toEqual({ side: "above", maxHeight: null });
  });

  it("takes the side with more room and scrolls inside when neither side fits", () => {
    expect(placePopover(600, 300, 200)).toEqual({ side: "below", maxHeight: 292 });
    expect(placePopover(600, 200, 300)).toEqual({ side: "above", maxHeight: 292 });
  });

  it("never limits the height under a readable minimum", () => {
    expect(placePopover(600, 40, 30).maxHeight).toBe(120);
  });
});
