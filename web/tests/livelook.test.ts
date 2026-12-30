import { describe, expect, it } from "vitest";
import { FOG_STRENGTH, LIVE_STEP_MS, liveTiming } from "../src/model/livelook.ts";

describe("look and time of the fog", () => {
  it("keeps Place fills visible but paler than the ready sheet, a little stronger at night", () => {
    expect(FOG_STRENGTH.light).toBeGreaterThan(0.5);
    expect(FOG_STRENGTH.dark).toBeGreaterThan(FOG_STRENGTH.light);
    expect(FOG_STRENGTH.dark).toBeLessThan(1);
  });

  it("beats each second and ends within a second; no motion with reduced motion", () => {
    expect(liveTiming(false)).toEqual({ stepMs: LIVE_STEP_MS, startMs: 600, endMs: 1000 });
    expect(LIVE_STEP_MS).toBe(1000);
    expect(liveTiming(true)).toEqual({ stepMs: 2000, startMs: 0, endMs: 0 });
  });
});
