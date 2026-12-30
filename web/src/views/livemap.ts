import type { LiveFolderMap } from "../api/types.ts";
import { FogModel, INK_MS } from "../model/fog.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { liveTiming } from "../model/livelook.ts";
import type { FogBackground } from "../render/fogbg.ts";
import type { TreemapRenderer } from "../render/renderer.ts";
import type { AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";

/** The scan has a live map that the page shows: the status says so, on sheet I. */
export function liveWanted(state: AppState): boolean {
  return state.status?.scanning?.map != null && state.status.state === "scanning" && state.sheet === "disk";
}

/** The background is drawn: from the first sizes until the map of this scan is drawn. */
export function liveShown(state: AppState): boolean {
  const live = state.live;
  if (!live || state.sheet !== "disk" || state.status?.state === "cancelled" || state.status?.state === "failed") return false;
  return state.layout === null || state.layout.scanId === live.base;
}

/** The title block stands on its small plate from the first status of a scan with a live map until the map comes. */
export function livePlate(state: AppState): boolean {
  return liveWanted(state) || liveShown(state);
}

/** A rescan with a live map: the map before gives way to the background, and the page rests as without a tree. */
export function rescanAsFirst(state: AppState): boolean {
  if (state.layout === null || state.sheet !== "disk") return false;
  // A live map that began in the first scan has no map before (base null): when its map is drawn, it is no rescan.
  if (state.live) return state.live.base !== null && state.layout.scanId === state.live.base;
  return liveWanted(state);
}

/** Find and Rescan rest while a scan runs with the live map: nothing to find yet. */
export function findOff(state: AppState): boolean {
  return state.status?.state === "scanning" && (state.layout === null || rescanAsFirst(state));
}

/** What the browser check and ?debug=1 read: the beats so far and their cost. */
export interface LiveStats {
  steps: number;
  stepMs: number[];
  /** Times (performance.now) of the start and the end of the last end transition. */
  endStart: number;
  endDone: number;
  phase: "off" | "on" | "ending";
  /** The share of the sheet with ink now, whether territories move now, corrections and inner maps asked so far. */
  developed: () => number;
  adjusting: () => boolean;
  /** The share of the scan done (files found against the estimate), to compare with the developed share. */
  progress: () => number;
  adjustments: number;
  folderAsks: number;
  /** Beats so far, those that moved territories, the largest corner move of one beat, the times of beats and of moves. */
  beats: number;
  beatsMoved: number;
  maxBeatMove: number;
  beatTimes: number[];
  moveTimes: () => readonly number[];
  /** Per beat: something visible changed (ink, a carve, a move). */
  beatChanges: () => readonly boolean[];
  /** Leaves and split cells of the fog now. */
  cells: () => { leaves: number; split: number };
  /** Answers of scan/map applied, and when the page saw the scan ready (performance time, 0 before). */
  answers: number;
  readyAt: number;
}

/** The share of the scan done, from the files found and the estimate of the status; 0 without one. */
export function scanProgress(state: AppState): number {
  const p = state.status?.scanning;
  const items = p?.expected?.items ?? 0;
  return items > 0 ? Math.min(1, p!.files / items) : 0;
}

/** The page chrome that shows nothing during the scan; at the end it comes up with the map, not at once. */
const CHROME = "#panel .panel-head, #panel .panel-body, .panel-edge, .status .path, .status .path-host, .legend-band > *, .scan-line, #status-scan, #status-free, .rail-sum";

/** At most this many inner maps of read folders are asked at once. */
const FOLDER_ASKS = 4;
/** A read cell smaller than this (CSS px on each side) gets no inner map. */
const FOLDER_MIN_PX = 18;

/**
 * The fog of a running scan in the box of the map (add-live-scan-map): the geometry stands still
 * and blocks come up in place, pale, with no names; it takes the pointer, so nothing under it
 * reacts. A rescan cross-fades from the map before; at the end the map of the scan develops in
 * its place within a second.
 */
export function mountLiveMap(
  pane: HTMLElement,
  map: HTMLElement,
  fog: FogBackground,
  fills: TreemapRenderer,
  store: Store<AppState>,
  folder: (id: number, w: number, h: number) => Promise<LiveFolderMap | null | "busy">,
  onLocked: () => void = () => undefined,
): LiveStats {
  const host = fog.element;
  host.setAttribute("aria-hidden", "true");
  host.hidden = true;
  fills.element.classList.add("live-fills");
  fills.element.setAttribute("aria-hidden", "true");
  fills.element.hidden = true;
  pane.append(fills.element, host);
  for (const type of ["pointerdown", "pointermove", "pointerup", "pointerenter", "pointerleave", "pointerover", "mousemove", "click", "dblclick", "contextmenu", "wheel"]) {
    host.addEventListener(type, (event) => event.stopPropagation());
  }
  let model: FogModel | null = null;
  let finalMoves: number[] = [];
  let finalChanges: boolean[] = [];
  let finalCounts = { leaves: 0, split: 0 };
  const stats: LiveStats = {
    steps: 0,
    stepMs: [],
    endStart: 0,
    endDone: 0,
    phase: "off",
    developed: () => model?.developed(performance.now()) ?? 0,
    adjusting: () => !!model && (model.moving(performance.now()) || model.replacing(performance.now())),
    progress: () => scanProgress(store.get()),
    adjustments: 0,
    folderAsks: 0,
    beats: 0,
    beatsMoved: 0,
    maxBeatMove: 0,
    beatTimes: [],
    moveTimes: () => model?.moveTimes ?? finalMoves,
    beatChanges: () => model?.beatChanges ?? finalChanges,
    cells: () => model?.counts() ?? finalCounts,
    answers: 0,
    readyAt: 0,
  };
  // The phase is also on the element, for the browser checks and the stills.
  const setPhase = (phase: LiveStats["phase"]) => {
    stats.phase = phase;
    host.dataset.phase = phase;
  };
  setPhase("off");
  let size = { w: 0, h: 0 };
  let base: number | null = null;
  let timer: ReturnType<typeof setTimeout> | undefined;
  let ending: ReturnType<typeof setTimeout> | undefined;
  let locked = false;
  let running: Animation[] = [];
  const asked = new Set<number>();
  let asking = 0;
  /** The server had no free slot for an inner map: no more asks until the next beat. */
  let busy = false;

  const fade = (el: HTMLElement, from: number, to: number, ms: number, delay = 0, easing = "linear") => {
    const a = el.animate([{ opacity: from }, { opacity: to }], { duration: ms, delay, easing, fill: "both" });
    running.push(a);
    return a;
  };
  const stopAll = () => {
    for (const a of running) a.cancel();
    running = [];
    clearTimeout(ending);
    ending = undefined;
  };
  const reduced = () => pane.ownerDocument.defaultView?.matchMedia?.("(prefers-reduced-motion: reduce)").matches ?? false;
  let timing = liveTiming(false);

  /**
   * Ask the inner map of each read folder that has room for one, a few at a time. After a
   * correction, an inner map whose cell changed size by more than a tenth is asked again; the new one
   * fades over the stretched old one.
   */
  let latest = -1;
  let lastBeat = 0;
  let reference: TreemapLayout | null = null;
  let pending: { id: number; w: number; h: number }[] = [];
  const askFolders = () => {
    if (!model || busy) return;
    const owner = model;
    while (pending.length && asking < FOLDER_ASKS) {
      const w = pending.pop()!;
      if (asked.has(w.id)) continue;
      asked.add(w.id);
      asking++;
      stats.folderAsks++;
      void folder(w.id, w.w, w.h)
        .then((answer) => {
          if (model !== owner || stats.phase !== "on") return;
          if (answer === "busy") {
            asked.delete(w.id);
            busy = true;
          } else if (answer) fog.addDetail(w.id, answer);
        })
        .catch(() => undefined)
        .finally(() => {
          asking--;
          if (stats.phase === "on") askFolders();
        });
    }
  };

  const queueFolders = (now: number) => {
    pending = [];
    busy = false;
    if (!model) return;
    const resize = model.settled || model.replacing(now);
    for (const { id, rect, read, kind } of model.leaves(now + INK_MS)) {
      if (!read || kind !== 1 || rect.w < FOLDER_MIN_PX || rect.h < FOLDER_MIN_PX) continue;
      const had = resize && fog.detailSize(id);
      if (had && (Math.abs(had.w - rect.w) > had.w * 0.1 || Math.abs(had.h - rect.h) > had.h * 0.1)) asked.delete(id);
      if (!asked.has(id)) pending.push({ id, w: rect.w, h: rect.h });
    }
    // The last answer can be close to ready. Spend the first slots on the largest areas.
    pending.sort((a, b) => a.w * a.h - b.w * b.h);
    askFolders();
  };

  /** A beat: the blocks read since the last one come up and, while a correction runs, the territories move a part, in one motion. */
  const beat = () => {
    const state = store.get();
    if (!state.live || !model || model.final) return;
    const start = performance.now();
    lastBeat = start;
    latest = state.live.sizes.revision;
    model.beat(state.live.sizes, scanProgress(state), start);
    stats.beats++;
    stats.beatTimes.push(start);
    stats.stepMs.push(performance.now() - start);
    stats.steps++;
    stats.adjustments = model.adjustments;
    stats.beatsMoved = model.beatsMoved;
    stats.maxBeatMove = model.maxBeatMove;
    fog.kick();
    queueFolders(start);
  };

  const schedule = () => {
    clearTimeout(timer);
    if (!model || model.final) return;
    // The request and the reveal both run once a second. If the next reply
    // is in flight, leave it a short margin rather than paint stale data.
    const freshSizes = store.get().live?.sizes.revision !== latest;
    const due = lastBeat + timing.stepMs + (freshSizes ? 0 : 100);
    timer = setTimeout(() => {
      if (stats.phase !== "on") return;
      beat();
      schedule();
    }, Math.max(0, due - performance.now()));
  };

  const fresh = (state: AppState) => {
    size = { w: state.viewport.width, h: state.viewport.height };
    asked.clear();
    busy = false;
    lastBeat = performance.now();
    latest = state.live!.sizes.revision;
    // scan/map describes the root. Nested live ids carry no path, so show
    // the last trustworthy picture of this folder and global progress only.
    reference = state.current && state.current.path !== state.status?.rootPath ? state.layout : null;
    model = reference ? null : new FogModel(state.live!.sizes, { W: size.w, H: size.h }, lastBeat);
    fog.attach(model, reference, timing.startMs === 0);
    queueFolders(lastBeat);
    schedule();
  };

  const start = (state: AppState) => {
    stopAll();
    setPhase("on");
    base = state.live!.base;
    timing = liveTiming(reduced());
    const v = state.viewport;
    fog.resize(v.width, v.height, v.pixelRatio);
    fog.setPalette(state.palette, state.colour);
    host.hidden = false;
    fills.element.hidden = true;
    host.style.pointerEvents = "";
    fresh(state);
    // A rescan: the map before is under the fog. The map has deeper levels, names and tabs, so the map
    // fades out while the fog fades in: one picture gives way to the other.
    if (timing.startMs > 0) {
      fade(host, 0, 1, timing.startMs);
      if (state.layout) fade(map, 1, 0, timing.startMs);
    } else if (state.layout) fade(map, 0, 0, 1);
  };

  const clearBackground = () => {
    finalMoves = model?.moveTimes ?? [];
    finalChanges = model?.beatChanges ?? [];
    finalCounts = model?.counts() ?? { leaves: 0, split: 0 };
    pending = [];
    fog.clear();
    model = null;
    reference = null;
  };

  /** The scan stopped or failed: the fog goes, the map before (if any) comes back. */
  const leave = () => {
    stopAll();
    clearTimeout(timer);
    setPhase("off");
    host.style.pointerEvents = "none";
    const done = () => {
      stopAll();
      host.hidden = true;
      clearBackground();
    };
    if (timing.endMs <= 0) return done();
    fade(host, 1, 0, 200);
    ending = setTimeout(done, 200);
  };

  const end = (state: AppState, layout: TreemapLayout) => {
    clearTimeout(timer);
    stopAll();
    setPhase("ending");
    stats.endStart = performance.now();
    // The map is usable at once; the fog only fades over it.
    host.style.pointerEvents = "none";
    const done = () => {
      stopAll();
      host.hidden = true;
      fills.element.hidden = true;
      clearBackground();
      setPhase("off");
      stats.endDone = performance.now();
    };
    if (timing.endMs <= 0) return done();
    const total = timing.endMs;
    // The side panel, the path line, the key and the status come up with the map, not at once.
    for (const el of pane.ownerDocument.querySelectorAll<HTMLElement>(CHROME)) fade(el, 0, 1, total * 0.6, total * 0.4, "ease-out");
    // Keep an opaque sheet under each fade. Fading the old sheet out and the
    // new one in at the same time used to leave a flash of bare paper.
    const v = state.viewport;
    fills.resize(v.width, v.height, v.pixelRatio);
    fills.draw(layout, state.palette, { labels: false, colour: state.colour });
    fills.element.hidden = false;
    fade(host, 1, 0, total * 0.55, 0, "ease-out");
    fade(fills.element, 1, 0, total * 0.35, total * 0.6, "ease-in-out");
    ending = setTimeout(done, total);
  };

  const render = (state: AppState, prev: AppState | null) => {
    if (rescanAsFirst(state) !== locked) {
      locked = !locked;
      if (locked) onLocked();
    }
    pane.classList.toggle("has-live", livePlate(state));
    if (state.live !== prev?.live && state.live) stats.answers++;
    if (state.status?.state === "ready" && prev?.status?.state === "scanning") stats.readyAt = performance.now();
    const shown = liveShown(state);
    if (shown && stats.phase !== "on") return start(state);
    if (shown) {
      const v = state.viewport;
      if (v.width !== size.w || v.height !== size.h || (prev && v.pixelRatio !== prev.viewport.pixelRatio) ||
          (reference && reference !== state.layout)) {
        fog.resize(v.width, v.height, v.pixelRatio);
        fresh(state);
      }
      if (state.palette !== prev?.palette || state.colour !== prev?.colour) fog.setPalette(state.palette, state.colour);
      if (state.live !== prev?.live && model) {
        if (state.live!.sizes.final) beat();
        schedule();
      }
      return;
    }
    if (stats.phase !== "on") return;
    const layout = state.layout;
    if (layout && layout.scanId !== base && state.sheet === "disk") return end(state, layout);
    leave();
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "live", "layout", "sheet", "palette", "colour", "viewport", "status")) render(state, prev);
  });
  render(store.get(), null);
  return stats;
}
