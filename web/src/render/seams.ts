import { Kind } from "../api/types.ts";
import type { MapTheme } from "../colors/palette.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { entityOfSlot } from "../model/namedlook.ts";
import { regions } from "../model/regions.ts";
import type { Boxes, Stretch } from "./canvas2d.ts";
import type { MapLabel } from "./labels.ts";

// Only snap the ink. Moving a block to meet its parent changes the area and hit target.
export function seamBounds(box: Boxes, layout: TreemapLayout): Int32Array {
  const edges = new Int32Array(4 * layout.count);
  const snap = (edge: number, outer: number) => Math.abs(edge - outer) <= 1 ? outer : edge;
  if (!layout.count) return edges;
  edges.set([-1, -1, box.w[0]! - 1, box.h[0]! - 1]);
  for (let i = 1; i < layout.count; i++) {
    const at = i * 4, p = layout.parent[i]! * 4;
    const left = box.x[i]! - 1, top = box.y[i]! - 1;
    edges[at] = snap(left, edges[p]!);
    edges[at + 1] = snap(top, edges[p + 1]!);
    edges[at + 2] = snap(left + box.w[i]!, edges[p + 2]!);
    edges[at + 3] = snap(top + box.h[i]!, edges[p + 3]!);
  }
  return edges;
}

export function paintSeams(
  g: CanvasRenderingContext2D, width: number, height: number, layout: TreemapLayout,
  box: Boxes, theme: MapTheme, scale: Stretch, labels: readonly MapLabel[],
): void {
  const { owner } = regions(layout);
  const bounds = seamBounds(box, layout);
  const night = theme.scheme === "dark";
  const rgb = parseInt((night ? theme.paper : theme.inkHex).slice(1), 16);
  const inks = (night ? [0.218, 0.391, 0.69, 0.97] : [0.16, 0.30, 0.51, 0.76]).map((a) =>
    new Uint32Array(new Uint8Array([rgb >> 16, rgb >> 8, rgb, Math.round(a * 255)]).buffer)[0]!);
  const layers = inks.map(() => [] as number[]);
  const medium = layout.width * layout.height * 0.002;
  for (let i = 1; i < layout.count; i++) {
    if (layout.w[i]! < 3 || layout.h[i]! < 3) continue;
    const folder = layout.kind[i] === Kind.Dir;
    if (layout.level[i] === 1 || (folder && !owner[i])) layers[3]!.push(i);
    else if (owner[i] === i) layers[2]!.push(i);
    else if (folder && (layout.w[i]! * layout.h[i]! >= medium || entityOfSlot(layout, i))) layers[1]!.push(i);
    else layers[0]!.push(i);
  }

  // A shared pixel takes just the strongest ink. The sheet frame already closes the perimeter.
  const image = g.createImageData(width, height);
  const pixels = new Uint32Array(image.data.buffer);
  for (const [level, slots] of layers.entries()) {
    const colour = inks[level]!;
    for (const i of slots) {
      const at = i * 4;
      const left = bounds[at]!, top = bounds[at + 1]!;
      const right = bounds[at + 2]!, bottom = bounds[at + 3]!;
      const x = Math.max(0, left), end = Math.min(width, right + 1);
      if (top >= 0) pixels.fill(colour, top * width + x, top * width + end);
      if (bottom < height - 1) pixels.fill(colour, bottom * width + x, bottom * width + end);
      const endY = bottom === height - 1 ? height : bottom;
      for (let y = top + 1; y < endY; y++) {
        if (left >= 0) pixels[y * width + left] = colour;
        if (right < width - 1) pixels[y * width + right] = colour;
      }
    }
  }
  g.putImageData(image, 0, 0);
  // Thin the engraving under names without changing the colours or covering age information.
  const { ratio, sx, sy } = scale;
  for (const l of labels) {
    if (l.type !== "region") continue;
    const i = l.slot;
    g.save();
    g.setTransform(ratio, 0, 0, ratio, 0, 0);
    g.beginPath();
    g.rect(layout.x[i]! * sx + 1, layout.y[i]! * sy + 1, layout.w[i]! * sx - 2, layout.h[i]! * sy - 2);
    g.clip();
    g.globalCompositeOperation = "destination-out";
    g.translate(l.x * sx, (l.box.y + l.box.h / 2) * sy);
    g.scale(l.box.w * 0.77, l.box.h * 1.13);
    const shade = g.createRadialGradient(0, 0, 0, 0, 0, 1);
    shade.addColorStop(0, "rgba(0,0,0,0.96)");
    shade.addColorStop(0.58, "rgba(0,0,0,0.8)");
    shade.addColorStop(1, "transparent");
    g.fillStyle = shade;
    g.fillRect(-1, -1, 2, 2);
    g.restore();
  }
}
