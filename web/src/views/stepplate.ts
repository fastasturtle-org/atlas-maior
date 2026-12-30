import type { Controller } from "../app/controller.ts";
import { formatFigure } from "../format/format.ts";
import { cutHash, cutMiddle } from "../format/names.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { visibleMap } from "../model/camera.ts";
import { trailSteps, widenTarget } from "../model/trail.ts";
import type { TreemapRenderer } from "../render/renderer.ts";
import { anyDeleteRuns, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el } from "./dom.ts";
import type { NodeSizes } from "./nodesizes.ts";
import { keyCap } from "./keycap.ts";

export interface Box {
  x: number;
  y: number;
  w: number;
  h: number;
}

/** Gap between the plate and the block it stands on. */
const GAP = 1;
/** Distance kept from the edge of the map. */
const EDGE = 2;
/** Inset of Up alone from the top right corner of its block. */
const CORNER = 4;

/**
 * Where the plate goes, in surface pixels: above the block of the item at
 * the end of the trail, left edges aligned; beside it (right, else left)
 * when there is no room above; always inside the map. It stays on that block
 * while Up widens the selection, so it never jumps and never covers the block.
 */
export function platePosition(anchor: Box, plate: { w: number; h: number }, surface: { w: number; h: number }): { x: number; y: number; side: "above" | "beside" } {
  const clampX = (x: number) => Math.max(EDGE, Math.min(surface.w - plate.w - EDGE, x));
  if (anchor.y - plate.h - GAP >= 0) return { x: clampX(anchor.x - 1), y: anchor.y - plate.h - GAP, side: "above" };
  const right = anchor.x + anchor.w + GAP + 2;
  const x = right + plate.w <= surface.w - EDGE ? right : anchor.x - GAP - 2 - plate.w;
  return { x: clampX(x), y: Math.max(0, Math.min(surface.h - plate.h, anchor.y)), side: "beside" };
}

/** The block the plate stands on: of the item at the end of the trail, else of its nearest folder with a block, else of the selection. */
export function anchorSlot(state: Pick<AppState, "layout" | "current" | "trail" | "selection">): number {
  const layout = state.layout;
  if (!layout) return -1;
  const steps = trailSteps(state.current, state.trail);
  for (let k = steps.length - 1; k >= 0; k--) {
    const slot = layout.slotOf.get(steps[k]!.id);
    if (slot !== undefined && slot > 0) return slot;
  }
  return state.selection === null ? -1 : (layout.slotOf.get(state.selection) ?? -1);
}

function boxOf(layout: TreemapLayout, slot: number, surface: { w: number; h: number }): Box {
  const sx = surface.w / layout.width;
  const sy = surface.h / layout.height;
  return { x: layout.x[slot]! * sx, y: layout.y[slot]! * sy, w: layout.w[slot]! * sx, h: layout.h[slot]! * sy };
}

/** Keep a printed tab, including its checkout name. Only an unlabelled
 * item or a partial file caption needs a second label. */
type LabelBox = ReturnType<TreemapRenderer["labelBoxes"]>[number];
export function plateMode(labels: readonly LabelBox[], slot: number): "button" | "outside" {
  return labels.some((l) => l.slot === slot && (l.full || l.type === "tab")) ? "button" : "outside";
}

/** Try the corners in reading order from the right, clear of the lettering. */
export function upPosition(block: Box, size: { w: number; h: number }, surface: { w: number; h: number }, labels: readonly LabelBox[]) {
  if (block.w >= size.w + 2 * CORNER && block.h >= size.h + 2 * CORNER) {
    for (const x of [block.x + block.w - size.w - CORNER, block.x + CORNER]) {
      for (const y of [block.y + CORNER, block.y + block.h - size.h - CORNER]) {
        if (labels.every(({ box: b }) => x + size.w + 2 <= b.x || x >= b.x + b.w + 2 ||
          y + size.h + 2 <= b.y || y >= b.y + b.h + 2)) return { x, y, side: "corner" };
      }
    }
  }
  return platePosition(block, size, surface);
}

/** The longest name on the plate, in characters; a longer one is cut in the middle. */
export const PLATE_NAME_CAP = 28;

/**
 * The name tag of the selection on the map: `[↑] debug/ 618 MB`, the name
 * and the size of the selected item, as a tab of the map names its block. The
 * key at its left end is Up: a click selects the folder above, its hint names
 * that folder, and under the pointer or the focus the map outlines it. The
 * key alone sits by a printed caption. It stays out of the way during
 * removal, at the end of the trail and on sheet II.
 */
export function mountStepPlate(renderer: TreemapRenderer, store: Store<AppState>, controller: Controller, sizes: NodeSizes): void {
  const host = renderer.element;
  const name = el("span", { class: "step-name" });
  const size = el("span", { class: "step-size" });
  const up = el("button", { class: "step-up", attrs: { type: "button", "aria-keyshortcuts": "ArrowUp" } }, keyCap("up"));
  const plate = el("div", { class: "step-plate" }, up, name, size);
  const preview = el("div", { class: "step-preview", attrs: { "aria-hidden": "true" } });
  plate.hidden = true;
  preview.hidden = true;
  host.append(preview, plate);
  let target: number | null = null;
  let anchor = -1;

  for (const type of ["pointermove", "pointerdown", "pointerup", "click", "dblclick", "contextmenu"]) {
    plate.addEventListener(type, (event) => event.stopPropagation());
  }
  plate.addEventListener("contextmenu", (event) => {
    event.preventDefault();
    const state = store.get();
    if (state.selection !== null && !anyDeleteRuns(state)) {
      void controller.openChainMenu(state.selection, event.clientX, event.clientY);
    }
  });
  up.addEventListener("click", () => {
    // A pointer press must not leave the preview pinned to a moving button.
    host.focus({ preventScroll: true });
    controller.widen();
  });
  const showPreview = (on: boolean) => {
    const state = store.get();
    const slot = on && target !== null && state.layout ? (state.layout.slotOf.get(target) ?? -1) : -1;
    preview.hidden = slot <= 0;
    if (slot <= 0 || !state.layout) return renderer.obstruction?.("preview", null);
    const b = boxOf(visibleMap(state)!, slot, { w: host.clientWidth, h: host.clientHeight });
    renderer.obstruction?.("preview", b);
    Object.assign(preview.style, { left: `${b.x}px`, top: `${b.y}px`, width: `${b.w}px`, height: `${b.h}px` });
  };
  plate.addEventListener("pointerenter", () => controller.clearHover());
  up.addEventListener("pointerenter", () => showPreview(true));
  up.addEventListener("pointerleave", () => showPreview(document.activeElement === up));
  up.addEventListener("focus", () => showPreview(true));
  up.addEventListener("blur", () => showPreview(false));

  // The labels of the map are drawn in the frame after a change: the plate takes its place after them.
  let frame = 0;
  const later = () => {
    frame = 0;
    place();
  };
  const place = () => {
    const state = store.get();
    if (plate.hidden || !state.layout || anchor <= 0) return;
    const surface = { w: host.clientWidth, h: host.clientHeight };
    // Keep Up anchored to the end of the trail even after the first step.
    // The card, path and red outline show the new selection.
    const labels = renderer.labelBoxes();
    const mode = plateMode(labels, anchor);
    plate.dataset.mode = mode;
    const box = { w: plate.offsetWidth, h: plate.offsetHeight };
    const block = boxOf(visibleMap(state)!, anchor, surface);
    const at = mode === "button" ? upPosition(block, box, surface, labels) : platePosition(block, box, surface);
    plate.dataset.side = at.side;
    const x = Math.round(at.x);
    const y = Math.round(at.y);
    plate.style.transform = `translate(${x}px, ${y}px)`;
    renderer.obstruction?.("plate", { x, y, ...box });
  };

  const render = (state: AppState) => {
    const widen = state.sheet === "disk" && state.selection !== null && !anyDeleteRuns(state) ? widenTarget(state) : null;
    const steps = widen ? trailSteps(state.current, widen.trail ?? state.trail) : [];
    const parent = steps.find((s) => s.id === widen?.id);
    const selected = steps.find((s) => s.id === state.selection);
    anchor = widen ? anchorSlot(state) : -1;
    const layout = visibleMap(state);
    if (!widen || !parent || !selected || anchor <= 0 || !layout || !layout.w[anchor] || !layout.h[anchor]) {
      if (document.activeElement === up) host.focus({ preventScroll: true });
      plate.hidden = true;
      preview.hidden = true;
      renderer.obstruction?.("plate", null);
      renderer.obstruction?.("preview", null);
      target = null;
      return;
    }
    if (target !== widen.id) showPreview(false);
    target = widen.id;
    name.textContent = `${cutMiddle(cutHash(selected.name), PLATE_NAME_CAP)}${selected.isDir ? "/" : ""}`;
    name.title = selected.name;
    const bytes = sizes.size(state, selected.id);
    size.textContent = bytes === null ? "" : formatFigure(bytes);
    const above = sizes.size(state, parent.id);
    up.title = `Select the folder above: ${parent.name}/${above === null ? "" : ` ${formatFigure(above)}`} · ↑`;
    up.setAttribute("aria-label", `Select the folder above: ${parent.name}`);
    plate.hidden = false;
    place();
    if (document.activeElement === up || up.matches(":hover")) showPreview(true);
    if (!frame) frame = requestAnimationFrame(later);
  };
  sizes.onChange(() => render(store.get()));
  store.subscribe((state, prev) => {
    if (changed(state, prev, "selection", "selectionInfo", "trail", "layout", "camera", "zoomNames", "current", "viewport", "sheet", "deletion", "setDeletion", "labels")) render(state);
  });
}
