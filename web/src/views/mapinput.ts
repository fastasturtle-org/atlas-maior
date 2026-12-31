import type { Controller } from "../app/controller.ts";
import { focusSlot } from "../hit/focus.ts";
import { hitTest } from "../hit/hit.ts";
import { chainItem } from "../model/chain.ts";
import { visibleMap } from "../model/camera.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { staleSetMap } from "../model/setsheet.ts";
import type { TreemapRenderer } from "../render/renderer.ts";
import type { AppState } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { DOUBLE_CLICK_MS } from "./childlist.ts";
import { holdPlace } from "./placehold.ts";
import { bindCamera } from "./mapcamera.ts";

const LONG_PRESS_MS = 500;
const DOUBLE_TAP_MS = 300;
const TAP_SLOP_PX = 10;

/** Touch gestures on the map: tap, double tap and long press, from pointer events. */
export class TouchGestures {
  private start: { x: number; y: number; id: number } | null = null;
  private pressTimer: ReturnType<typeof setTimeout> | undefined;
  private lastTap: { x: number; y: number; t: number } | null = null;
  private pressed = false;

  constructor(
    private readonly on: {
      tap(x: number, y: number): void;
      doubleTap(x: number, y: number): void;
      longPress(x: number, y: number): void;
    },
    private readonly now: () => number = () => performance.now(),
  ) {}

  down(x: number, y: number, id: number): void {
    this.cancel();
    this.start = { x, y, id };
    this.pressed = false;
    this.pressTimer = setTimeout(() => {
      this.pressed = true;
      this.lastTap = null;
      this.on.longPress(x, y);
    }, LONG_PRESS_MS);
  }

  move(x: number, y: number, id: number): void {
    if (!this.start || this.start.id !== id) return;
    if (Math.hypot(x - this.start.x, y - this.start.y) > TAP_SLOP_PX) this.cancel();
  }

  up(x: number, y: number, id: number): void {
    if (!this.start || this.start.id !== id) return;
    clearTimeout(this.pressTimer);
    const pressed = this.pressed;
    this.start = null;
    if (pressed) return;
    const t = this.now();
    const last = this.lastTap;
    if (last && t - last.t <= DOUBLE_TAP_MS && Math.hypot(x - last.x, y - last.y) <= TAP_SLOP_PX * 2) {
      this.lastTap = null;
      this.on.doubleTap(x, y);
    } else {
      this.lastTap = { x, y, t };
      this.on.tap(x, y);
    }
  }

  cancel(): void {
    clearTimeout(this.pressTimer);
    this.start = null;
  }
}

/** Converts a point on the surface to layout pixels; a stretched layout (during a resize) has other units. */
export function toLayoutPoint(
  layout: TreemapLayout,
  surface: { width: number; height: number },
  x: number,
  y: number,
): { x: number; y: number } {
  const sx = surface.width > 0 ? layout.width / surface.width : 1;
  const sy = surface.height > 0 ? layout.height / surface.height : 1;
  return { x: x * sx, y: y * sy };
}

/**
 * Pointer input of the map: hover, click, Shift-click, double click and the
 * menu of the folders above for mouse and pen; tap, double tap and long press
 * on touch. `slotAt` is the slot a client point means; `pointerAt` the last
 * mouse position over the map, to hover again under a still pointer.
 */
export function bindMapInput(
  pane: HTMLElement,
  renderer: TreemapRenderer,
  store: Store<AppState>,
  controller: Controller,
): { slotAt(clientX: number, clientY: number): number; pointerAt(): { x: number; y: number } | null } {
  const canvasHost = renderer.element;
  // A folder caption belongs to its folder even where it crosses a smaller block.
  const hitAt = (clientX: number, clientY: number): { block: number; name: number } => {
    const state = store.get();
    const layout = visibleMap(state);
    if (!layout) return { block: -1, name: -1 };
    const box = canvasHost.getBoundingClientRect();
    const x = clientX - box.left;
    const y = clientY - box.top;
    const p = toLayoutPoint(layout, state.viewport, x, y);
    const block = hitTest(layout, p.x, p.y);
    return { block, name: block >= 0 ? renderer.nameAt(x, y) : -1 };
  };
  /** What a running delete did at a client point (see TreemapRenderer.removalAt). */
  const removalAt = (clientX: number, clientY: number) => {
    const box = canvasHost.getBoundingClientRect();
    return renderer.removalAt(clientX - box.left, clientY - box.top);
  };
  // An erased part has no blocks: no hover there. An item that a delete removes takes no clicks.
  const slotAt = (clientX: number, clientY: number): number => {
    if (removalAt(clientX, clientY) === "erased") return -1;
    const hit = hitAt(clientX, clientY);
    return focusSlot(hit.block, hit.name);
  };
  const inDelete = (clientX: number, clientY: number) => removalAt(clientX, clientY) !== null;
  const openMenuAt = (x: number, y: number) => {
    if (inDelete(x, y)) return;
    const layout = store.get().layout;
    const slot = slotAt(x, y);
    if (!layout || slot <= 0) return;
    if (layout.id[slot]! < 0) return controller.openGroupMenu(slot, x, y);
    void controller.openChainMenu(chainItem(layout, slot), x, y);
  };
  const descendAt = (x: number, y: number) => {
    if (inDelete(x, y)) return;
    const hit = hitAt(x, y);
    void controller.descend(hit.block, hit.name);
  };

  // Mouse and pen: hover, click, double click, right click.
  const revealCard = () => {
    if (!store.get().panelOpen) return;
    const column = pane.closest(".body")?.querySelector<HTMLElement>(".panel-body.is-whole");
    if (column?.scrollTop) column.scrollTop = 0;
  };
  let pending: PointerEvent | null = null;
  // The last mouse position over the map, to hover again under a still pointer when the map changes.
  let pointerAt: { x: number; y: number } | null = null;
  const camera = bindCamera(canvasHost, store, controller, (x, y) => { pointerAt = { x, y }; });
  canvasHost.addEventListener("pointerenter", (event) => {
    if (event.pointerType !== "touch") pointerAt = { x: event.clientX, y: event.clientY };
  });
  canvasHost.addEventListener("pointermove", (event) => {
    if (camera.move(event)) {
      pending = null;
      pointerAt = null;
      touch.cancel();
      controller.clearHover();
      return;
    }
    if (event.pointerType === "touch") {
      touch.move(event.clientX, event.clientY, event.pointerId);
      return;
    }
    pointerAt = { x: event.clientX, y: event.clientY };
    if (pending === null) {
      requestAnimationFrame(() => {
        const e = pending;
        pending = null;
        if (e) controller.hoverMap(slotAt(e.clientX, e.clientY), { x: e.clientX, y: e.clientY });
      });
    }
    pending = event;
  });
  canvasHost.addEventListener("pointerleave", (event) => {
    if (event.pointerType === "touch") return;
    pending = null;
    pointerAt = null;
    controller.clearHover();
  });
  let lastPointer = "mouse";
  let longPressed = false;
  let release: { x: number; y: number; button: number } | null = null;
  canvasHost.tabIndex = -1;
  canvasHost.addEventListener("pointerdown", (event) => {
    camera.down(event);
    // Some platforms open a context menu on press, others on release.
    release = event.button === 2 ? { x: event.clientX, y: event.clientY, button: 2 } : null;
    lastPointer = event.pointerType;
    longPressed = false;
    if (event.pointerType === "touch") touch.down(event.clientX, event.clientY, event.pointerId);
  });
  canvasHost.addEventListener("pointerup", (event) => {
    if (camera.up(event)) {
      release = null;
      if (event.pointerType !== "touch") {
        pointerAt = { x: event.clientX, y: event.clientY };
        controller.hoverMap(slotAt(event.clientX, event.clientY), pointerAt);
      }
      return;
    }
    if (event.pointerType === "touch") touch.up(event.clientX, event.clientY, event.pointerId);
    else release = { x: event.clientX, y: event.clientY, button: event.button };
  });
  canvasHost.addEventListener("pointercancel", () => {
    camera.cancel();
    release = null;
    touch.cancel();
  });
  // Touchend still targets the map, but the browser can synthesize a click
  // on the newly opened menu at this point. Only a fresh tap should act.
  canvasHost.addEventListener("touchend", (event) => {
    if (longPressed) event.preventDefault();
    longPressed = false;
  }, { passive: false });
  // A click on the selected block clears it at once; the place block holds its content for the time of a double click.
  const held = (clear: () => void) => {
    holdPlace(DOUBLE_CLICK_MS);
    clear();
  };
  // A click can round a fractional pointer coordinate into the neighbouring file.
  const point = (event: MouseEvent) =>
    release && release.button === event.button && Math.abs(release.x - event.clientX) < 1 && Math.abs(release.y - event.clientY) < 1
      ? release : { x: event.clientX, y: event.clientY };
  // Closing an overlay can expose the map to the second click of a double click.
  // Only a gesture that began on this map may enter one of its folders.
  let clickedMap = false;
  canvasHost.addEventListener("blur", () => { clickedMap = false; });
  canvasHost.addEventListener("click", (event) => {
    // The second click of a double click is not a repeat click: it would clear the selection for a moment.
    const { x, y } = point(event);
    if (event.detail > 1) return;
    clickedMap = false;
    if (lastPointer === "touch" || camera.suppressClick() || inDelete(x, y)) return;
    canvasHost.focus({ preventScroll: true });
    clickedMap = true;
    const slot = slotAt(x, y);
    if (slot > 0) revealCard();
    if (event.shiftKey) controller.shiftClickSlot(slot);
    else controller.clickSlot(slot, held);
  });
  // The ground of the sheet (the margin and the ruler band around the blocks) is not a block: it clears the selection.
  pane.addEventListener("click", (event) => {
    if (event.target === pane) controller.clickSlot(-1);
  });
  canvasHost.addEventListener("dblclick", (event) => {
    const { x, y } = point(event);
    if (clickedMap && lastPointer !== "touch" && !camera.suppressClick()) descendAt(x, y);
    clickedMap = false;
  });
  canvasHost.addEventListener("contextmenu", (event) => {
    event.preventDefault();
    const { x, y } = point(event);
    if (lastPointer !== "touch") openMenuAt(x, y);
  });

  // Touch: tap selects, double tap enters, long press opens the menu.
  const touch = new TouchGestures({
    tap: (x, y) => {
      if (inDelete(x, y)) return;
      const slot = slotAt(x, y);
      if (slot > 0) revealCard();
      controller.clickSlot(slot, held);
    },
    doubleTap: (x, y) => descendAt(x, y),
    longPress: (x, y) => {
      longPressed = true;
      openMenuAt(x, y);
    },
  });

  // Neither a held touch nor a stationary pointer belongs to the replacement map.
  store.subscribe((state, prev) => {
    if (state.layout !== prev.layout || state.sheet !== prev.sheet) clickedMap = false;
    if (!(state.homeOpen && !prev.homeOpen) && !(staleSetMap(state) && !staleSetMap(prev))) return;
    pending = null;
    pointerAt = null;
    release = null;
    camera.cancel();
    touch.cancel();
  });

  return { slotAt, pointerAt: () => pointerAt };
}
