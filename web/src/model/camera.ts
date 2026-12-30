import type { TreemapLayout } from "./layout.ts";

/** Top-left corner in fractions of the original sheet, independent of CSS and device scale. */
export interface Camera {
  readonly zoom: number;
  readonly x: number;
  readonly y: number;
}

export const FIT: Camera = { zoom: 1, x: 0, y: 0 };
export const MAX_ZOOM = 16;
const clamp = (n: number, max: number) => Math.min(max, Math.max(0, n));

function bounded(camera: Camera, zoom: number, x: number, y: number): Camera {
  if (zoom < 1 + 1e-8) return FIT;
  const end = 1 - 1 / zoom;
  x = clamp(x, end);
  y = clamp(y, end);
  return x === camera.x && y === camera.y && zoom === camera.zoom ? camera : { x, y, zoom };
}

/** Point and distance inputs are fractions of the visible window. */
export function zoomAt(camera: Camera, factor: number, x: number, y: number): Camera {
  if (!Number.isFinite(factor) || factor <= 0) return camera;
  const zoom = Math.max(1, Math.min(MAX_ZOOM, camera.zoom * factor));
  const step = 1 / camera.zoom - 1 / zoom;
  return bounded(camera, zoom, camera.x + x * step, camera.y + y * step);
}

export function panBy(camera: Camera, dx: number, dy: number): Camera {
  return bounded(camera, camera.zoom, camera.x - dx / camera.zoom, camera.y - dy / camera.zoom);
}

export function wheelFactor(delta: number, mode: number, height: number): number {
  const px = delta * (mode === 1 ? 16 : mode === 2 ? height : 1);
  return 2 ** Math.max(-1, Math.min(1, -px / 300));
}

export interface ZoomNames extends Pick<TreemapLayout, "labels" | "values"> {
  source: TreemapLayout;
  scale: number;
}

type View = { layout: TreemapLayout | null; camera: Camera; zoomNames?: ZoomNames | null };
const projections = new WeakMap<Camera, TreemapLayout>();
const ends = new WeakMap<TreemapLayout, { right: Float32Array; bottom: Float32Array }>();

// The server rounds x and width independently. A tenth of a CSS pixel can
// become several device pixels at 16×. Match an end to its sibling's start
// or the parent's edge before projecting both ink and hit boxes.
function sharedEnds(layout: TreemapLayout) {
  const cached = ends.get(layout);
  if (cached) return cached;
  const { count, x, y, w, h, firstChild, nextSibling } = layout;
  const right = new Float32Array(count), bottom = new Float32Array(count);
  const startX = new Set<number>(), startY = new Set<number>();
  const close = (edge: number, outer: number, starts: Set<number>) => {
    if (Math.abs(edge - outer) < 0.2) return outer;
    const t = Math.round(edge * 10);
    if (starts.has(t)) return t / 10;
    if (starts.has(t + 1)) return (t + 1) / 10;
    if (starts.has(t - 1)) return (t - 1) / 10;
    return edge;
  };
  right[0] = layout.width;
  bottom[0] = layout.height;
  for (let p = 0; p < count; p++) {
    if (firstChild[p]! < 0) continue;
    startX.clear();
    startY.clear();
    for (let i = firstChild[p]!; i > 0; i = nextSibling[i]!) {
      startX.add(Math.round(x[i]! * 10));
      startY.add(Math.round(y[i]! * 10));
    }
    for (let i = firstChild[p]!; i > 0; i = nextSibling[i]!) {
      right[i] = close(x[i]! + w[i]!, right[p]!, startX);
      bottom[i] = close(y[i]! + h[i]!, bottom[p]!, startY);
    }
  }
  const result = { right, bottom };
  ends.set(layout, result);
  return result;
}

/**
 * Clip at the viewport, keeping slots and names attached to their original
 * items. A single projection feeds drawing, caption placement and hit tests.
 */
export function visibleMap({ layout, camera, zoomNames }: View): TreemapLayout | null {
  if (!layout || camera.zoom === 1) return layout;
  const { labels, values } = zoomNames?.source === layout ? zoomNames : layout;
  const cached = projections.get(camera);
  if (cached?.source === layout && cached.labels === labels) return cached;
  const { count, width, height } = layout;
  const { right, bottom } = sharedEnds(layout);
  const x = new Float32Array(count), y = new Float32Array(count);
  const w = new Float32Array(count), h = new Float32Array(count);
  const left = camera.x * width, top = camera.y * height;
  for (let i = 0; i < count; i++) {
    const u = layout.x[i]! - left, v = layout.y[i]! - top;
    x[i] = clamp(u * camera.zoom, width);
    y[i] = clamp(v * camera.zoom, height);
    w[i] = Math.max(0, clamp((right[i]! - left) * camera.zoom, width) - x[i]!);
    h[i] = Math.max(0, clamp((bottom[i]! - top) * camera.zoom, height) - y[i]!);
  }
  const result = { ...layout, source: layout, labels, values, x, y, w, h };
  projections.set(camera, result);
  return result;
}
