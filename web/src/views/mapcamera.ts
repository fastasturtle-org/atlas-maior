import type { Controller } from "../app/controller.ts";
import { FIT, panBy, wheelFactor, zoomAt, type Camera } from "../model/camera.ts";
import { anyDeleteRuns, type AppState } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";

const DRAG_DISTANCE = 4;

export function bindCamera(surface: HTMLElement, store: Store<AppState>, controller: Controller, point: (x: number, y: number) => void) {
  const reset = surface.ownerDocument.querySelector<HTMLButtonElement>("#reset-zoom");
  let pending: Camera | null = null;
  let frame = 0;
  let drag: { id: number; x: number; y: number; camera: Camera } | null = null;
  let dragged = false;
  let namesTimer: ReturnType<typeof setTimeout> | undefined;
  let namesRequest: AbortController | null = null;
  const enabled = (s: AppState) => s.phase === "ready" && !!s.layout && s.layout.count > 1 &&
    s.status?.state !== "scanning" && !anyDeleteRuns(s);
  const flush = () => {
    if (frame) cancelAnimationFrame(frame);
    frame = 0;
    const camera = pending;
    pending = null;
    if (camera) store.update(camera === FIT ? { camera, zoomNames: null } : { camera });
  };
  const queue = (camera: Camera) => {
    pending = camera;
    if (!frame) frame = requestAnimationFrame(flush);
  };
  const stop = () => {
    if (drag && surface.hasPointerCapture?.(drag.id)) surface.releasePointerCapture(drag.id);
    surface.classList.remove("is-panning");
    drag = null;
  };
  const fit = () => {
    stop();
    pending = FIT;
    flush();
  };
  surface.addEventListener("lostpointercapture", (event) => {
    if (event.pointerId === drag?.id) stop();
  });
  surface.ownerDocument.defaultView?.addEventListener("blur", stop);
  reset?.addEventListener("click", () => {
    surface.focus({ preventScroll: true });
    fit();
  });
  store.subscribe((state, prev) => {
    if (state.camera.zoom !== prev.camera.zoom || state.layout !== prev.layout) {
      clearTimeout(namesTimer);
      namesRequest?.abort();
      if (state.zoomNames && state.layout !== prev.layout) store.update({ zoomNames: null });
      if (state.camera.zoom > 1 && enabled(state)) {
        namesTimer = setTimeout(() => {
          namesRequest = new AbortController();
          void controller.loadZoomNames(namesRequest.signal);
        }, 180);
      }
    }
    if (state.camera !== prev.camera) {
      const zoomed = state.camera.zoom > 1;
      surface.classList.toggle("is-zoomed", zoomed);
      if (reset) {
        reset.hidden = !zoomed;
        reset.textContent = `${Math.round(state.camera.zoom * 100)}% · Reset`;
      }
    }
    if (!pending && state.camera === FIT) return;
    if (!enabled(state) || state.sheet !== prev.sheet || state.setView !== prev.setView ||
        state.layout?.scanId !== prev.layout?.scanId || state.layout?.rootId !== prev.layout?.rootId) fit();
  });

  surface.addEventListener("wheel", (event) => {
    if ((!event.ctrlKey && !event.metaKey) || !event.deltaY) return;
    const state = store.get();
    if (!enabled(state) || state.commandsOpen || state.menu) return;
    const box = surface.getBoundingClientRect();
    if (!box.width || !box.height) return;
    event.preventDefault();
    if (drag) return;
    point(event.clientX, event.clientY);
    const factor = wheelFactor(event.deltaY, event.deltaMode, box.height);
    queue(zoomAt(pending ?? state.camera, factor, (event.clientX - box.left) / box.width, (event.clientY - box.top) / box.height));
  }, { passive: false });

  return {
    down(e: PointerEvent) {
      flush();
      dragged = false;
      const state = store.get();
      if (!enabled(state) || state.camera.zoom <= 1 || e.button !== 0 || !e.isPrimary || e.shiftKey || e.ctrlKey || e.metaKey) return;
      drag = { id: e.pointerId, x: e.clientX, y: e.clientY, camera: state.camera };
      surface.setPointerCapture(e.pointerId);
    },
    move(e: PointerEvent): boolean {
      if (!drag || drag.id !== e.pointerId) return false;
      const dx = e.clientX - drag.x, dy = e.clientY - drag.y;
      if (!dragged && Math.hypot(dx, dy) < DRAG_DISTANCE) return false;
      dragged = true;
      surface.classList.add("is-panning");
      if (surface.clientWidth && surface.clientHeight) queue(panBy(drag.camera, dx / surface.clientWidth, dy / surface.clientHeight));
      return true;
    },
    up(e: PointerEvent): boolean {
      if (!drag || drag.id !== e.pointerId) return false;
      stop();
      flush();
      return dragged;
    },
    cancel: stop,
    suppressClick: () => dragged,
  };
}
