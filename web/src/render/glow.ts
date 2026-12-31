import type { LabelBox } from "../hit/focus.ts";
import type { Box } from "./labels.ts";

/** An inner glow on the hovered folder. Draw the shadow of a ring outside the block, clipped to its inside. */
export function paintGlow(g: CanvasRenderingContext2D, r: Box, labels: readonly LabelBox[], colour: string, ratio: number): void {
  if (r.w < 2 || r.h < 2) return;
  const width = Math.max(6, Math.min(14, Math.min(r.w, r.h) * 0.1));
  g.save();
  g.beginPath();
  g.rect(r.x, r.y, r.w, r.h);
  // Only opaque tabs need holes. Region names sit above this layer.
  // Clip holes to the block so the even-odd rule never includes an area outside it.
  for (const { type, box } of labels) {
    if (type !== "tab") continue;
    const x0 = Math.max(box.x, r.x);
    const y0 = Math.max(box.y, r.y);
    const x1 = Math.min(box.x + box.w, r.x + r.w);
    const y1 = Math.min(box.y + box.h, r.y + r.h);
    if (x1 > x0 && y1 > y0) g.rect(x0, y0, x1 - x0, y1 - y0);
  }
  g.clip("evenodd");
  const out = 4 * width + 20;
  g.beginPath();
  g.rect(r.x - out, r.y - out, r.w + 2 * out, r.h + 2 * out);
  g.rect(r.x, r.y, r.w, r.h);
  g.fillStyle = colour;
  g.shadowColor = colour;
  // The blur is in device pixels. A half-plane casts a half-strength shadow at its edge.
  g.shadowBlur = 1.6 * width * ratio;
  for (let k = 0; k < 3; k++) g.fill("evenodd");
  g.restore();
}
