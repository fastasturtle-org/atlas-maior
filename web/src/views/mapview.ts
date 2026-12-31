import type { ColourMode } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { safeText } from "../format/names.ts";
import { folderReadProblem, linuxServer, systemMount } from "../model/cross.ts";
import { nativePath } from "../model/platform.ts";
import { visibleMap } from "../model/camera.ts";
import { removalView, withSingleDelete, type RemovalView } from "../model/removal.ts";
import { layoutSetMarks } from "../model/setmarks.ts";
import { setLook, staleSetMap, type SetLook } from "../model/setsheet.ts";
import { NO_HIGHLIGHT, type Highlight, type TreemapRenderer } from "../render/renderer.ts";
import { deleteRuns, selectedSlot, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";
import { bindMapInput } from "./mapinput.ts";
import { drawFrame, extentOf } from "./sheetframe.ts";

/** The marks of the map; the hot row of the chain menu takes the place of the hover. */
export function highlightFor(state: AppState): Highlight {
  const layout = state.layout;
  const menu = state.menu;
  const hot = menu?.kind === "chain" ? (menu.rows[menu.hot]?.slot ?? -1) : menu?.kind === "group" ? menu.slot : -1;
  const hover = hot > 0 ? hot : state.hover && layout ? state.hover.slot : -1;
  const marks: Highlight = { hover, selected: selectedSlot(state), focus: state.keyFocus };
  return marks;
}

/** The mode the map draws: the chosen one. */
export function drawnColour(state: AppState, _last: ColourMode): ColourMode {
  return state.colour;
}

function sameMarks(a: Highlight, b: Highlight): boolean {
  return a.hover === b.hover && a.selected === b.selected && a.focus === b.focus;
}

/**
 * Where to hover again when a new layout lands: the last pointer position
 * over the map, so that the block under a still pointer gets its marks at
 * once. Not while a list row holds the hover or a menu, the command box or a delete dialog is open.
 */
export function rehoverPoint(state: AppState, prev: AppState, pointer: { x: number; y: number } | null): { x: number; y: number } | null {
  if (!pointer || !state.layout || !changed(state, prev, "layout", "camera", "zoomNames")) return null;
  if (state.homeOpen || state.menu || state.commandsOpen || deleteRuns(state.deletion) || state.hover?.source === "list") return null;
  return pointer;
}

/** Text of the empty map, or null when the folder has something to show. */
export function emptyModel(state: AppState): { title: string; detail: string; canGoUp: boolean } | null {
  const { current, children, phase } = state;
  if (phase !== "ready" || !current || !children || children.loading || children.dirId !== current.id) return null;
  const canGoUp = current.ancestors.length > 0;
  const path = safeText(nativePath(current.path, state.status));
  if (current.notEntered) {
    const system = systemMount(current.path, linuxServer(state.status));
    return { title: "Not scanned: this folder is on another file system.", detail: system ? system.line : path, canGoUp };
  }
  if (children.total === 0) {
    const scan = state.status?.ready;
    const problem = folderReadProblem(state.status, current.path);
    const unknown = scan && scan.errors > (scan.readErrors?.length ?? 0);
    const title = problem ?? (unknown ? "No readable items shown" : "This folder is empty");
    return { title, detail: path, canGoUp };
  }
  if (current.allocated === 0) {
    return { title: "Nothing here takes space on disk", detail: path, canGoUp };
  }
  return null;
}

/** The calm time on sheet I before the map of sheet II is asked ahead. */
const AHEAD_MS = 400;

export function mountMap(
  pane: HTMLElement,
  renderer: TreemapRenderer,
  store: Store<AppState>,
  controller: Controller,
): void {
  const frameCanvas = document.createElement("canvas");
  frameCanvas.className = "sheet-frame";
  frameCanvas.setAttribute("aria-hidden", "true");
  pane.prepend(frameCanvas, renderer.element);
  const canvasHost = renderer.element;
  const stale = el("p", { class: "map-stale", text: "Map out of date. Retrying…", attrs: { role: "status", hidden: "" } });
  pane.append(stale);
  let frameWidth = 0;

  const input = bindMapInput(pane, renderer, store, controller);
  const body = pane.closest<HTMLElement>(".body");
  const panel = body?.querySelector<HTMLElement>("#panel");
  const close = panel?.querySelector<HTMLButtonElement>("#panel-close");
  // A drawer can cover the selected item. Let the existing close button
  // reveal it explicitly without closing the list on every single click.
  const showOnMap = (state: AppState) => {
    if (!close || !panel || !body) return;
    const slot = selectedSlot(state);
    const layout = visibleMap(state);
    const covered = state.shell === "drawer" && state.panelOpen && state.sheet === "disk" &&
      layout && slot > 0 && canvasHost.getBoundingClientRect().left +
        layout.x[slot]! * state.viewport.width / layout.width >= body.getBoundingClientRect().right - panel.offsetWidth;
    close.classList.toggle("reveals-selection", !!covered);
    close.setAttribute("aria-label", covered ? "Show on map" : "Close the side panel");
  };

  /** The size of the map surface in the pane as it is laid out now. */
  const surfaceSize = () => {
    const box = pane.getBoundingClientRect();
    const style = getComputedStyle(pane);
    frameWidth = Number.parseFloat(style.getPropertyValue("--sheet-frame")) || 0;
    return { width: Math.max(1, Math.floor(box.width - 2 * frameWidth)), height: Math.max(1, Math.floor(box.height - 2 * frameWidth)) };
  };
  const measure = () => {
    const size = surfaceSize();
    controller.resize(size.width, size.height, window.devicePixelRatio || 1);
  };
  /**
   * The size the map surface takes on sheet II. The docked column has the
   * width of sheet I, but opens there; the page takes the attributes of sheet II for
   * one measure, inside this task, so nothing of it is painted.
   */
  const setSheetSize = () => {
    const app = pane.closest<HTMLElement>(".app");
    const state = store.get();
    if (!app || state.shell !== "dock") return { width: state.viewport.width, height: state.viewport.height };
    const was = { sheet: app.dataset.sheet, panel: app.dataset.panel };
    app.dataset.sheet = "set";
    app.dataset.panel = "open";
    const size = surfaceSize();
    app.dataset.sheet = was.sheet;
    app.dataset.panel = was.panel;
    surfaceSize();
    return size;
  };
  // Sheet I asks ahead for the map of sheet II, when the page is calm.
  let aheadTimer: ReturnType<typeof setTimeout> | undefined;
  const askAhead = () => {
    clearTimeout(aheadTimer);
    aheadTimer = setTimeout(() => {
      const now = store.get();
      if (now.sheet !== "disk" || now.phase !== "ready" || now.layoutLoading || !now.layout) return;
      void controller.prefetchSetMap(setSheetSize());
    }, AHEAD_MS);
  };
  new ResizeObserver(measure).observe(pane);
  // Moving the window to a screen with another pixel ratio does not resize the pane.
  const watchRatio = () => {
    matchMedia(`(resolution: ${window.devicePixelRatio}dppx)`).addEventListener(
      "change",
      () => {
        measure();
        watchRatio();
      },
      { once: true },
    );
  };
  watchRatio();

  let marks: Highlight = NO_HIGHLIGHT;
  let setMarks: Uint8Array | null = null;
  let removal: RemovalView | null = null;
  let colour: ColourMode = drawnColour(store.get(), "place");
  let look: SetLook = null;
  store.subscribe((state, prev) => {
    let erasing = false;
    // The column of sheet II has another width: the map takes its new size in this same round, before a paint.
    if (state.sheet !== prev.sheet) measure();
    if (
      state.sheet === "disk" &&
      (changed(state, prev, "sheet", "layout", "layoutLoading", "viewport", "setView", "colour", "shell", "panelOpen") || (state.setView === "only" && state.deleteSet !== prev.deleteSet))
    ) {
      askAhead();
    }
    const v = state.viewport;
    if (v !== prev.viewport) renderer.resize(v.width, v.height, v.pixelRatio);
    const setChanged = changed(state, prev, "deleteSet", "layout", "current", "deletion");
    const nextSetMarks = setChanged ? withSingleDelete(state, layoutSetMarks(state.layout, state.deleteSet, state.current)) : setMarks;
    const drawn = drawnColour(state, colour);
    const nextLook = setLook(state, look);
    if (changed(state, prev, "layout", "camera", "zoomNames", "palette", "viewport", "labels") || drawn !== colour || nextLook !== look || !sameSetMarks(nextSetMarks, setMarks)) {
      setMarks = nextSetMarks;
      colour = drawn;
      look = nextLook;
      const start = performance.now();
      const stats = renderer.draw(visibleMap(state), state.palette, { labels: state.labels, colour, setMarks, look });
      if (state.debug && state.layout && state.layout !== prev.layout) {
        controller.setDrawStats(stats);
        requestAnimationFrame(() =>
          requestAnimationFrame(() => controller.setDrawStats({ ...stats, frameMs: performance.now() - start })),
        );
      }
    }
    // After the draw: a new layout has copied the old marks into its fade, so they can go now.
    if (changed(state, prev, "deletion", "setDeletion", "deleteSet", "layout", "camera", "current", "viewport")) {
      const next = removalView(state, setMarks);
      if (next || removal) renderer.removal(next);
      removal = next;
      erasing = next !== null;
    }
    if (changed(state, prev, "hover", "menu", "selection", "aggregate", "layout", "keyFocus", "colour", "status")) {
      const next = highlightFor(state);
      if (changed(state, prev, "layout", "colour") || !sameMarks(next, marks)) renderer.highlight(next);
      marks = next;
    }
    if (changed(state, prev, "selection", "aggregate", "layout", "camera", "palette", "viewport", "hover")) paintFrame(state);
    pane.classList.toggle("is-loading", state.layoutLoading);
    if (changed(state, prev, "sheet", "setView", "layout", "current", "deleteSet", "status", "layoutLoading")) {
      const outdated = staleSetMap(state);
      canvasHost.inert = outdated;
      // A normal first switch waits briefly on the disk map before the marked view arrives.
      stale.hidden = !outdated || (!state.layout?.set && state.layoutLoading);
    }
    canvasHost.classList.toggle("is-pointing", state.hover?.source === "map");
    renderEmpty(state);
    if (changed(state, prev, "layout", "camera", "current", "selection", "aggregate", "viewport", "sheet", "panelOpen", "shell")) {
      showOnMap(state);
    }
    const again = rehoverPoint(state, prev, input.pointerAt());
    if (again) controller.hoverMap(input.slotAt(again.x, again.y), again);
    else if (erasing && state.hover?.source === "map") {
      // The erased part grows under a still pointer: the block it held is gone.
      const at = input.pointerAt();
      const slot = at ? input.slotAt(at.x, at.y) : -1;
      if (at && slot !== state.hover.slot) controller.hoverMap(slot, at);
    }
  });

  const paintFrame = (state: AppState) => {
    const v = state.viewport;
    const box = canvasHost.getBoundingClientRect();
    const pointer =
      state.hover?.source === "map" && state.hover.pointer
        ? { x: state.hover.pointer.x - box.left, y: state.hover.pointer.y - box.top }
        : null;
    drawFrame(
      frameCanvas,
      {
        width: v.width,
        height: v.height,
        frame: frameWidth,
        ratio: v.pixelRatio,
        letters: frameWidth >= 12,
        selection: extentOf(visibleMap(state), selectedSlot(state), v),
        pointer,
      },
      state.palette,
    );
  };

  const empty = el("div", { class: "map-empty", attrs: { hidden: "" } });
  const emptyTitle = el("p", { class: "map-empty-title" });
  const emptyPath = el("p", { class: "map-empty-path" });
  const emptyUp = el("button", { class: "button", attrs: { type: "button" } }, icon("up"), el("span", { class: "label", text: "Go up" }));
  emptyUp.addEventListener("click", () => void controller.goUp());
  empty.append(emptyTitle, emptyPath, emptyUp);
  pane.append(empty);
  const renderEmpty = (state: AppState) => {
    const model = emptyModel(state);
    empty.hidden = model === null || state.sheet === "set";
    if (!model) return;
    setText(emptyTitle, model.title);
    setText(emptyPath, model.detail);
    emptyUp.hidden = !model.canGoUp;
  };
}

function sameSetMarks(a: Uint8Array | null, b: Uint8Array | null): boolean {
  if (a === b) return true;
  if (!a || !b || a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
  return true;
}
