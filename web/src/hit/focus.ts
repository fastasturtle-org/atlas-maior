import type { Box, MapLabel } from "../render/labels.ts";

/** One printed label on the surface, in CSS pixels. */
export interface LabelBox {
  slot: number;
  type: MapLabel["type"];
  box: Box;
  full: boolean;
}

export function isFolderLabel(label: MapLabel | LabelBox): boolean {
  return label.type === "tab" || label.type === "region";
}

/** The label shows the whole name of its block and its size. */
export function fullLabel(l: MapLabel): boolean {
  switch (l.type) {
    case "region":
      return true;
    case "tab":
      return l.fig !== null && !l.text.includes("\u2026");
    case "file":
      return l.fig !== null && !l.lines.some((t) => t.includes("\u2026"));
    case "figure":
      return false;
  }
}

/** Stretch the positions in surface pixels. Tabs stay anchored at the top left, other labels at the centre. */
export function labelBoxes(labels: readonly MapLabel[], stretch: { sx: number; sy: number }): LabelBox[] {
  const { sx, sy } = stretch;
  return labels.map((l) => {
    const b = l.box;
    const box =
      l.type === "tab"
        ? { x: b.x * sx, y: b.y * sy, w: b.w, h: b.h }
        : { x: (b.x + b.w / 2) * sx - b.w / 2, y: (b.y + b.h / 2) * sy - b.h / 2, w: b.w, h: b.h };
    return { slot: l.slot, type: l.type, box, full: fullLabel(l) };
  });
}

/** The folder whose name lies under a surface point, or -1. Names do not overlap. */
export function nameAt(targets: readonly LabelBox[], x: number, y: number): number {
  for (const t of targets) {
    const b = t.box;
    if (x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h) return t.slot;
  }
  return -1;
}

/** The thing the pointer means: the folder of a name under it, else the deepest block. */
export function focusSlot(blockSlot: number, nameSlot: number): number {
  return nameSlot > 0 ? nameSlot : blockSlot;
}
