import type { TreemapLayout } from "../model/layout.ts";
import type { TreemapRenderer } from "../render/renderer.ts";
import type { AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { livePlate } from "./livemap.ts";

/** The pale map shows while the first scan runs and its own map has not come. */
export function shapeShown(state: AppState): boolean {
  return state.shape !== null && state.layout === null && state.sheet === "disk" && !livePlate(state);
}

/**
 * The shape of the last scan as a pale picture on a renderer of its own, under
 * the title block. It takes no pointer and gives nothing to the rest of the
 * page: its ids are blocks of the shape, not nodes. The real map takes its
 * place in the same box, so nothing around it moves.
 */
export function mountShapeMap(pane: HTMLElement, renderer: TreemapRenderer, store: Store<AppState>): void {
  const host = renderer.element;
  host.classList.add("shape-map");
  host.setAttribute("aria-hidden", "true");
  pane.append(host);
  let drawn: TreemapLayout | null = null;
  const render = (state: AppState) => {
    const shown = shapeShown(state);
    host.hidden = !shown;
    pane.classList.toggle("has-shape", shown);
    if (!shown) {
      drawn = null;
      return;
    }
    const v = state.viewport;
    renderer.resize(v.width, v.height, v.pixelRatio);
    renderer.draw(state.shape, state.palette, { labels: true, colour: "place" });
    drawn = state.shape;
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "shape", "layout", "sheet", "palette", "viewport", "live", "status") && (shapeShown(state) || drawn)) render(state);
  });
  render(store.get());
}
