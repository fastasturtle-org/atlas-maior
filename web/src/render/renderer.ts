import type { ColourMode } from "../api/types.ts";
import type { Palette } from "../colors/palette.ts";
import type { TreemapLayout } from "../model/layout.ts";
import type { RemovalView } from "../model/removal.ts";

/** Marks on top of the map. Slots are -1 for none. */
export interface Highlight {
  /** The exact target. A crossing frame temporarily clears the entire region caption. */
  hover: number;
  selected: number;
  /** Blocks of this class of the colouring stay bright, the rest of the map is dimmed. */
  focus: number | null;
}

export const NO_HIGHLIGHT: Highlight = { hover: -1, selected: -1, focus: null };

export interface DrawOptions {
  /** Names on the map; off leaves the lines only. */
  labels: boolean;
  /** What the fills show; a change on the same layout cross-fades, as does a layout of another folder or scan. */
  colour: ColourMode;
  /** The delete set mark of each slot (see setMarks); null or absent: nothing marked. */
  setMarks?: Uint8Array | null;
  /**
   * Sheet II: "disk" veils every block that the set does not delete, with the
   * names and tabs over the veil and kept items outlined; "only" is a map of
   * only the set, so it has no hatch. Null or absent: the map of sheet I.
   */
  look?: "disk" | "only" | null;
}

export interface DrawStats {
  /** Time to issue the drawing commands, label placement included. */
  ms: number;
  /** Time of the label placement alone (0 when it came from the cache). */
  placeMs: number;
  labels: number;
  /** Time until the second animation frame after the draw, so the browser has painted it; debug mode only. */
  frameMs?: number;
}

/**
 * Draws a treemap that the server laid out. An implementation owns its
 * drawing surface; it never computes layout. A layout made for another size
 * is stretched to the surface until a new one comes. All colours come from
 * the palette, so a new look needs no change here.
 */
export interface TreemapRenderer {
  readonly element: HTMLElement;
  /** Size in CSS pixels and the device pixel ratio. */
  resize(width: number, height: number, pixelRatio: number): void;
  draw(layout: TreemapLayout | null, palette: Palette, options: DrawOptions): DrawStats;
  highlight(marks: Highlight): void;
  /** The places of a running delete on their own layer, for the drawn layout; null clears them. */
  removal(view: RemovalView | null): void;
  /** What a running delete did at a surface point: erased, the rest of the item in work, or nothing (see removalAt). */
  removalAt(x: number, y: number): "erased" | "working" | null;
  /** The visible folder caption at this point on the surface, or -1. */
  nameAt(x: number, y: number): number;
  /** The selection control and its preview, in surface pixels. */
  obstruction?(layer: "plate" | "preview", box: { x: number; y: number; w: number; h: number } | null): void;
  /** The labels on the map; full: it shows the whole name of its block and its size. */
  labelBoxes(): readonly { slot: number; type?: string; box: { x: number; y: number; w: number; h: number }; full?: boolean }[];
  destroy(): void;
}
