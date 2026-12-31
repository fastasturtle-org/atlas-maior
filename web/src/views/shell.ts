import type { Controller } from "../app/controller.ts";
import type { AppState, ShellLayout } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { escapeStep } from "./keys.ts";

export const NARROW_MAX = 699;
export const DOCK_MIN_WIDTH = 1200;
export const WIDE_MIN_WIDTH = 1600;
/** Under this height there is no room for a side panel next to the map. */
export const DOCK_MIN_HEIGHT = 480;

export function shellLayout(width: number, height: number): ShellLayout {
  if (width <= NARROW_MAX) return "sheet";
  if (width < DOCK_MIN_WIDTH || height < DOCK_MIN_HEIGHT) return "drawer";
  return "dock";
}

export interface WidthLimits {
  min: number;
  max: number;
  initial: number;
}

export function panelWidthLimits(windowWidth: number): WidthLimits {
  return windowWidth >= WIDE_MIN_WIDTH ? { min: 300, max: 440, initial: 372 } : { min: 280, max: 380, initial: 340 };
}

export function clampWidth(width: number, limits: WidthLimits): number {
  return Math.round(Math.max(limits.min, Math.min(limits.max, width)));
}

/**
 * The panel width while the edge is dragged. The panel is at the right, so a
 * move to the left makes it wider. Only the move from the grab point counts,
 * so the edge stays under the pointer where it was grabbed.
 */
export function dragWidth(startWidth: number, startX: number, x: number, limits: WidthLimits): number {
  return clampWidth(startWidth + (startX - x), limits);
}

const KEY_STEP = 16;
const KEY_PAGE_STEP = 64;

/** The width after a key on the panel edge, or null for a key that the edge does not use. */
export function edgeKeyWidth(key: string, width: number, limits: WidthLimits): number | null {
  switch (key) {
    case "ArrowLeft":
      return clampWidth(width + KEY_STEP, limits);
    case "ArrowRight":
      return clampWidth(width - KEY_STEP, limits);
    case "PageUp":
      return clampWidth(width + KEY_PAGE_STEP, limits);
    case "PageDown":
      return clampWidth(width - KEY_PAGE_STEP, limits);
    case "Home":
      return limits.min;
    case "End":
      return limits.max;
    default:
      return null;
  }
}

export type SheetStop = "peek" | "half" | "full";

/** Leave space below the sheet header for column titles, the touch actions and several review lines. */
const MIN_REVIEW_HEIGHT = 180;

/** Skip the intermediate stop when it would leave no room to review the marked items. */
export function sheetStops(bodyHeight: number, peek: number, review = false): Record<SheetStop, number> {
  const full = Math.max(peek, bodyHeight - 8);
  const half = Math.round(bodyHeight * 0.5);
  return { peek, half: half < peek + (review ? MIN_REVIEW_HEIGHT : 0) ? full : half, full };
}

export function nearestStop(height: number, stops: Record<SheetStop, number>): SheetStop {
  let best: SheetStop = "peek";
  for (const stop of ["peek", "half", "full"] as const) {
    if (Math.abs(stops[stop] - height) < Math.abs(stops[best] - height)) best = stop;
  }
  return best;
}

const WIDTH_KEY = "maior.panel.width";
const OPEN_KEY = "maior.panel.open";

export interface ShellElements {
  app: HTMLElement;
  body: HTMLElement;
  panel: HTMLElement;
  edge: HTMLElement;
  grabber: HTMLElement;
  sheetHead: HTMLElement;
}

type Storage = Pick<globalThis.Storage, "getItem" | "setItem">;

/**
 * The page layout by window size: bottom sheet, drawer or docked panel. It
 * only sets data attributes and custom properties; the CSS places things.
 * The map follows its pane size, so every change here gives it a new layout.
 */
export function mountShell(parts: ShellElements, store: Store<AppState>, controller: Controller, storage: Storage): void {
  const { app, body, panel, edge, grabber, sheetHead } = parts;
  const contents = panel.querySelectorAll<HTMLElement>(".panel-body, .set-sheet");
  let limits = panelWidthLimits(window.innerWidth);
  let width = clampWidth(Number(storage.getItem(WIDTH_KEY)) || limits.initial, limits);
  let stop: SheetStop = "peek";

  const dockOpen = () => storage.getItem(OPEN_KEY) !== "0";
  const defaultOpen = (layout: ShellLayout) => store.get().sheet === "set" || (layout === "dock" && dockOpen());

  const applyWidth = () => {
    app.style.setProperty("--panel-w", `${width}px`);
    edge.setAttribute("aria-valuemin", String(limits.min));
    edge.setAttribute("aria-valuemax", String(limits.max));
    edge.setAttribute("aria-valuenow", String(width));
  };
  const currentStops = () => {
    const peek = Math.ceil(sheetHead.getBoundingClientRect().bottom - panel.getBoundingClientRect().top) || 96;
    return sheetStops(body.clientHeight, peek, store.get().sheet === "set");
  };
  const syncPanelFocus = (layout: ShellLayout, open: boolean) => {
    // At peek the tabs and grabber still work, but neither list may keep focus
    // or receive a key below the window. Move focus before hiding its owner.
    const collapsed = layout === "sheet" && !open;
    panel.toggleAttribute("inert", layout !== "sheet" && !open);
    for (const section of contents) {
      if (collapsed && section.contains(document.activeElement)) grabber.focus({ preventScroll: true });
      section.toggleAttribute("inert", collapsed);
    }
  };
  const applySheet = () => {
    if (store.get().shell !== "sheet") return;
    const stops = currentStops();
    if (stop === "half" && stops.half === stops.full) stop = "full";
    app.style.setProperty("--sheet-h", `${stops[stop]}px`);
    app.style.setProperty("--sheet-peek", `${stops.peek}px`);
    panel.dataset.stop = stop;
  };

  const measure = () => {
    limits = panelWidthLimits(window.innerWidth);
    width = clampWidth(width, limits);
    applyWidth();
    const layout = shellLayout(window.innerWidth, window.innerHeight);
    if (layout !== store.get().shell) {
      stop = "peek";
      controller.setShell(layout, defaultOpen(layout));
    }
    applySheet();
  };

  store.subscribe((state, prev) => {
    if (state.sheet !== prev.sheet) app.dataset.sheet = state.sheet;
    // With delete off the set stays empty: sheet II keeps the column of sheet I, so a switch does not resize the map.
    if (state.status?.deleteEnabled !== prev.status?.deleteEnabled) app.dataset.delete = state.status?.deleteEnabled === false ? "off" : "on";
    if (state.shell === prev.shell && state.panelOpen === prev.panelOpen) {
      if (state.sheet !== prev.sheet) applySheet();
      return;
    }
    app.dataset.layout = state.shell;
    app.dataset.panel = state.panelOpen ? "open" : "closed";
    syncPanelFocus(state.shell, state.panelOpen);
    // Clearing an expired or replaced session isn't a user preference.
    if (state.phase !== "no-token" && state.shell === "dock" && state.shell === prev.shell)
      storage.setItem(OPEN_KEY, state.panelOpen ? "1" : "0");
    if (state.shell === "sheet") {
      if (state.panelOpen && stop === "peek") stop = "half";
      if (!state.panelOpen) stop = "peek";
      applySheet();
    }
    if (state.shell === "drawer" && prev.shell === "drawer") moveDrawerFocus(state.panelOpen);
  });

  // The drawer is a layer over the map: opening it takes the focus in, closing it gives the focus back.
  let opener: HTMLElement | null = null;
  const moveDrawerFocus = (open: boolean) => {
    if (open) {
      const active = document.activeElement;
      opener = active instanceof HTMLElement && !panel.contains(active) && active !== document.body ? active : null;
      (panel.querySelector<HTMLElement>("[role=listbox]") ?? panel).focus({ preventScroll: true });
      return;
    }
    const back = opener;
    opener = null;
    const inside = panel.contains(document.activeElement);
    if (back?.isConnected && (inside || document.activeElement === document.body)) back.focus({ preventScroll: true });
    else if (inside) (document.activeElement as HTMLElement).blur();
  };

  // Docked panel: drag the edge, or use the arrow, page, Home and End keys on it.
  edge.addEventListener("pointerdown", (event) => {
    if (store.get().shell !== "dock") return;
    event.preventDefault();
    edge.setPointerCapture(event.pointerId);
    app.classList.add("is-resizing");
    const startWidth = width;
    const startX = event.clientX;
    const move = (e: PointerEvent) => {
      width = dragWidth(startWidth, startX, e.clientX, limits);
      applyWidth();
    };
    const up = () => {
      edge.removeEventListener("pointermove", move);
      edge.removeEventListener("pointerup", up);
      edge.removeEventListener("pointercancel", up);
      app.classList.remove("is-resizing");
      storage.setItem(WIDTH_KEY, String(width));
    };
    edge.addEventListener("pointermove", move);
    edge.addEventListener("pointerup", up);
    edge.addEventListener("pointercancel", up);
  });
  edge.addEventListener("dblclick", () => {
    width = limits.initial;
    applyWidth();
    storage.setItem(WIDTH_KEY, String(width));
  });
  edge.addEventListener("keydown", (event) => {
    const next = edgeKeyWidth(event.key, width, limits);
    if (next === null) return;
    event.preventDefault();
    width = next;
    applyWidth();
    storage.setItem(WIDTH_KEY, String(width));
  });

  // Bottom sheet: drag the grabber; a tap steps through the heights.
  grabber.addEventListener("pointerdown", (event) => {
    if (store.get().shell !== "sheet") return;
    event.preventDefault();
    grabber.setPointerCapture(event.pointerId);
    const bottom = body.getBoundingClientRect().bottom;
    const startY = event.clientY;
    let moved = false;
    app.classList.add("is-dragging");
    const move = (e: PointerEvent) => {
      if (Math.abs(e.clientY - startY) > 4) moved = true;
      if (!moved) return;
      const stops = currentStops();
      const h = Math.max(stops.peek, Math.min(stops.full, bottom - e.clientY));
      app.style.setProperty("--sheet-h", `${h}px`);
    };
    const up = (e: PointerEvent) => {
      grabber.removeEventListener("pointermove", move);
      grabber.removeEventListener("pointerup", up);
      grabber.removeEventListener("pointercancel", up);
      app.classList.remove("is-dragging");
      if (moved) {
        stop = nearestStop(bottom - e.clientY, currentStops());
      } else {
        stop = stop === "peek" ? "half" : stop === "half" ? "full" : "peek";
      }
      if (store.get().panelOpen !== (stop !== "peek")) controller.setPanelOpen(stop !== "peek");
      applySheet();
    };
    grabber.addEventListener("pointermove", move);
    grabber.addEventListener("pointerup", up);
    grabber.addEventListener("pointercancel", up);
  });
  grabber.addEventListener("keydown", (event) => {
    if (event.key !== "Enter" && event.key !== " ") return;
    event.preventDefault();
    event.stopPropagation(); // Enter expands the sheet without opening the selection on the map.
    if (event.repeat) return;
    stop = stop === "peek" ? "half" : stop === "half" ? "full" : "peek";
    if (store.get().panelOpen !== (stop !== "peek")) controller.setPanelOpen(stop !== "peek");
    applySheet();
  });

  // The drawer closes with Escape when it has focus, unless a layer above it closes first.
  panel.addEventListener("keydown", (event) => {
    if (event.key === "Escape" && store.get().shell === "drawer" && escapeStep(store.get(), false) === "panel") {
      event.stopPropagation();
      controller.setPanelOpen(false);
    }
  });

  window.addEventListener("resize", measure);
  // The peek height follows the header, whose text comes later.
  // Writing the peek size resizes the map. Finish delivering the current batch first.
  let pending = false;
  const observer = new ResizeObserver(() => {
    if (pending || store.get().shell !== "sheet") return;
    pending = true;
    requestAnimationFrame(() => { pending = false; applySheet(); });
  });
  observer.observe(body);
  observer.observe(sheetHead);
  applyWidth();
  const first = shellLayout(window.innerWidth, window.innerHeight);
  controller.setShell(first, defaultOpen(first));
  app.dataset.layout = first;
  app.dataset.sheet = store.get().sheet;
  app.dataset.panel = store.get().panelOpen ? "open" : "closed";
  syncPanelFocus(first, store.get().panelOpen);
  applySheet();
  // The phone header's switch, volume and scan line mount later in this
  // task. Include them in the first measurement before painting the map.
  if (first === "sheet") queueMicrotask(applySheet);
}
