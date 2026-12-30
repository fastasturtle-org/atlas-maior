import { describe, expect, it } from "vitest";
import { FIT, MAX_ZOOM, panBy, visibleMap, wheelFactor, zoomAt } from "../src/model/camera.ts";
import { regions } from "../src/model/regions.ts";
import { hitTest } from "../src/hit/hit.ts";
import { sampleLayout } from "./helpers.ts";
import { buildLayout } from "../src/model/layout.ts";
import { bytesPerPixel } from "../src/views/legend.ts";
import { initialState } from "../src/state/app-state.ts";
import { buildPlan } from "../src/render/plan.ts";

describe("map camera", () => {
  it("keeps the anchor under a wheel or trackpad and reverses the motion", () => {
    const view = zoomAt(FIT, 2, 0.4, 0.6);
    expect(view.x).toBeCloseTo(0.2);
    expect(view.y).toBeCloseTo(0.3);
    for (const [delta, mode] of [[-120, 0], [-4, 1], [-0.125, 0], [-1, 2]]) {
      const factor = wheelFactor(delta!, mode!, 600);
      const next = zoomAt(view, factor, 0.3, 0.5);
      expect(next.x + 0.3 / next.zoom).toBeCloseTo(view.x + 0.3 / view.zoom);
      expect(next.y + 0.5 / next.zoom).toBeCloseTo(view.y + 0.5 / view.zoom);
      expect(zoomAt(next, 1 / factor, 0.3, 0.5).x).toBeCloseTo(view.x);
    }
  });

  it("clamps the view and never pans beyond the map", () => {
    expect(panBy(FIT, 1, 3)).toBe(FIT);
    const view = zoomAt(FIT, 1e4, 0.5, 0.5);
    expect(view.zoom).toBe(MAX_ZOOM);
    const atEdge = panBy(view, -32, 32);
    expect(atEdge.x + 1 / view.zoom).toBe(1);
    expect(atEdge.y).toBe(0);
    expect(panBy(atEdge, -1, 1)).toBe(atEdge);
    expect(zoomAt(atEdge, 0.01, 0, 1)).toBe(FIT);
  });

  it("keeps colours, slots, parentage and hits after a clipped pan", () => {
    const layout = sampleLayout();
    const camera = panBy(zoomAt(FIT, 2, 0.34, 0.29), -0.07, 0.15);
    const view = visibleMap({ layout, camera })!;
    expect(regions(view)).toBe(regions(layout));
    expect(view.id).toBe(layout.id);
    expect(view.parent).toBe(layout.parent);
    const plan = buildPlan(view, initialState("light").palette);
    expect(plan.grounds.flatMap((batch) => batch.slots)).toContain(1);
    expect(visibleMap({ layout, camera })).toBe(view);
    expect(visibleMap({ layout, camera: FIT })).toBe(layout);
    for (let x = 1; x < layout.width; x += 3) {
      for (let y = 1; y < layout.height; y += 7) {
        const px = layout.width * camera.x + x / camera.zoom;
        const py = layout.height * camera.y + y / camera.zoom;
        expect(hitTest(view, x, y)).toBe(hitTest(layout, px, py));
      }
    }
  });

  it("joins rounded sibling edges before a 16× zoom and keeps a true area scale", () => {
    const layout = buildLayout({
      scanId: 1, rootId: 0, width: 200, height: 120, truncated: false, labels: {},
      rects: [
        [0, -1, 0, 1, -1, 0, 0, 200, 120],
        [1, 0, 1, 0, 0, 0, 0, 99.9, 120],
        [2, 0, 1, 0, 1, 100, 0, 100, 120],
      ],
    });
    const camera = zoomAt(FIT, 16, 0.5, 0.5);
    const view = visibleMap({ layout, camera })!;
    expect(view.x[1]! + view.w[1]!).toBe(view.x[2]);
    expect(hitTest(view, 99.75, 35)).toBe(1);
    expect(hitTest(view, 100, 35)).toBe(2);
    const state = { ...initialState("light"), layout, current: { id: 0, allocated: 6144000 } as never };
    expect(bytesPerPixel(state)).toBe(256);
    expect(bytesPerPixel({ ...state, camera })).toBe(1);
  });

  it("uses extra names only for the relevant sheet and leaves the original layout intact", () => {
    const layout = sampleLayout();
    const camera = zoomAt(FIT, 4, 0.2, 0.2);
    const first = visibleMap({ layout, camera })!;
    const zoomNames = { source: layout, scale: 4, labels: new Map([[3, "new name"]]), values: new Map([[3, 10]]) };
    const detailed = visibleMap({ layout, camera, zoomNames })!;
    expect(detailed.labels.get(3)).toBe("new name");
    expect(detailed.x).toEqual(first.x);
    expect(detailed.w).toEqual(first.w);
    expect(visibleMap({ layout, camera: FIT, zoomNames })).toBe(layout);
    expect(visibleMap({ layout: sampleLayout(), camera, zoomNames })!.labels.has(3)).toBe(false);
  });
});
