import { Kind } from "../api/types.ts";
import { formatFigure } from "../format/format.ts";
import { cutHash, nodeName } from "../format/names.ts";
import { linuxServer, notScannedNote } from "../model/cross.ts";
import type { AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { placeRowTip, rowTipModel, type RowTipModel } from "./rowtip.ts";
import { tipAfter, tipStep, tipVisible, TIP_GRACE_MS, type TipEvent, type TipPhase } from "./tipstate.ts";

/** The short tooltip: the name and the size. The path, the rule and the set state are in the path line. */
export interface TooltipModel {
  title: string;
  size: string;
  /** The named place at or above the item leads, with the size of the whole place (all its parts). */
  place?: { name: string; size: string };
}

/** The nearest named place at or above the hovered node, from its details. */
function namedPlaceOf(state: AppState): TooltipModel["place"] | undefined {
  const places = state.hoverInfo?.rules?.state === "ready" ? state.hoverInfo.rules.places : [];
  const e = places.filter((p) => p.entity).at(-1)?.entity;
  return e ? { name: e.name, size: formatFigure(e.total) } : undefined;
}

export function tooltipModel(state: AppState): TooltipModel | null {
  const { hover, hoverInfo: info, layout } = state;
  if (!hover || hover.source !== "map" || !info || !layout || hover.slot < 0) return null;
  if (layout.kind[hover.slot] === Kind.Other) return { title: "Small items", size: "" };
  if (info.id !== hover.id) return null;
  const size = info.notEntered ? notScannedNote(info.path, linuxServer(state.status)) : formatFigure(info.allocated);
  const place = namedPlaceOf(state);
  // The folder of the place itself, in one part: its size is the size of the place, said once.
  if (place) return { title: cutHash(nodeName(info)), size: place.size === size ? "" : size, place };
  return { title: cutHash(nodeName(info)), size };
}

const OFFSET = 14;
const EDGE = 4;

export interface Area {
  x: number;
  y: number;
  width: number;
  height: number;
}

/** A label of the map in page pixels; slot is the block it names; full: it shows the whole name and the size. */
export interface PlacedLabel {
  slot: number;
  box: Area;
  full?: boolean;
}

export interface TipSide {
  right: boolean;
  below: boolean;
}

/** The order of the sides when they cover the same labels: right and below first. */
const SIDES: readonly TipSide[] = [
  { right: true, below: true },
  { right: false, below: true },
  { right: true, below: false },
  { right: false, below: false },
];

function overlaps(a: Area, b: Area): boolean {
  return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

/**
 * Where the box goes: on the side of the pointer that covers the fewest
 * labels of other blocks, never over the label of the hovered block when
 * another side avoids it, and inside the area. A side where the box does
 * not fit counts as worse than any label. The side it had stays while no
 * other side is better, so the box does not jump between blocks.
 */
export function placeTooltip(
  pointer: { x: number; y: number },
  box: { width: number; height: number },
  area: Area,
  previous: TipSide = { right: true, below: true },
  labels: readonly PlacedLabel[] = [],
  hovered = -1,
): { left: number; top: number; right: boolean; below: boolean } {
  const xLow = area.x + EDGE;
  const yLow = area.y + EDGE;
  const xHigh = area.x + area.width - EDGE;
  const yHigh = area.y + area.height - EDGE;
  const place = (side: TipSide) => {
    const left = side.right ? pointer.x + OFFSET : pointer.x - OFFSET - box.width;
    const top = side.below ? pointer.y + OFFSET : pointer.y - OFFSET - box.height;
    const fits = left >= xLow && left + box.width <= xHigh && top >= yLow && top + box.height <= yHigh;
    const rect = {
      x: Math.max(xLow, Math.min(left, xHigh - box.width)),
      y: Math.max(yLow, Math.min(top, yHigh - box.height)),
      width: box.width,
      height: box.height,
    };
    let cost = fits ? 0 : 10_000;
    for (const l of labels) if (overlaps(rect, l.box)) cost += l.slot === hovered ? 1000 : 1;
    return { side, rect, cost };
  };
  const same = (a: TipSide, b: TipSide) => a.right === b.right && a.below === b.below;
  let best = place(previous);
  for (const side of SIDES) {
    if (same(side, previous)) continue;
    const next = place(side);
    if (next.cost < best.cost) best = next;
  }
  // No side fits: the old rule, so the box stays beside the pointer as far as the area lets it.
  if (best.cost >= 10_000) {
    const right = tipAfter(pointer.x, box.width, xLow, xHigh, OFFSET, previous.right);
    const below = tipAfter(pointer.y, box.height, yLow, yHigh, OFFSET, previous.below);
    const fallback = place({ right, below });
    if (fallback.cost <= best.cost) best = fallback;
  }
  return { left: best.rect.x, top: best.rect.y, right: best.side.right, below: best.side.below };
}

/** The widest tooltip: 420 px, less in a narrow area. */
export function tooltipWidth(area: Area): number {
  return Math.max(160, Math.min(420, area.width - 2 * EDGE));
}

/** The first tooltip comes after this delay; while the pointer stays on the map, the next ones come at once. */
export const TOOLTIP_DELAY_MS = 300;

/** One key of the hint line: its cap, what it does, and a figure (the size of the folder of Up). */
export interface KeyHint {
  key: string;
  word: string;
  fig: string;
}

/** The hint line of the tooltip: the keys that act on the item under the pointer; empty for none. */
export interface TipHint {
  keys(state: AppState): KeyHint[];
  onChange(listener: () => void): void;
}

/** The rows of the folder list: the box of the row of an item and of the side panel, in window pixels; null when the row is not drawn. */
export type RowAnchor = (id: number) => { row: Area; panel: Area } | null;

/** The hover that has a tooltip: a block of the map, or a row of the folder list under a mouse (not a touch). */
export function tipHover(state: Pick<AppState, "hover">, touch = false): boolean {
  const hover = state.hover;
  return hover?.source === "map" || (hover?.source === "list" && hover.row === true && !touch);
}

/**
 * The tooltip of the map and of the rows of the folder list. On the map it
 * stays inside `map` (the window when there is none); `labels` gives the
 * labels of the map in page pixels. `rows` places it beside a row.
 */
export function mountTooltip(
  tip: HTMLElement,
  store: Store<AppState>,
  delayMs = TOOLTIP_DELAY_MS,
  map?: HTMLElement,
  labels: () => readonly PlacedLabel[] = () => [],
  hint?: TipHint,
  cap?: (key: string) => HTMLElement,
  rows?: RowAnchor,
): void {
  const area = (): Area =>
    map ? map.getBoundingClientRect() : { x: 0, y: 0, width: window.innerWidth, height: window.innerHeight };
  const title = el("span", { class: "tip-title" });
  const size = el("span", { class: "tip-size" });
  const rule = el("span", { class: "tip-rule" });
  rule.hidden = true;
  const placeName = el("span", { class: "tip-place-name" });
  const placeSize = el("span", { class: "tip-size" });
  const placeLine = el("span", { class: "tip-place" }, placeName, placeSize);
  placeLine.hidden = true;
  const hintLine = el("span", { class: "tip-hint" });
  hintLine.hidden = true;
  let hintKey = "";
  // The place line comes first by its CSS order; the name, the size and the keys keep their places in the box.
  tip.replaceChildren(title, size, rule, hintLine, placeLine);
  /** The keys line; it never sets the width of the tooltip (it wraps by key). Whether it shows. */
  const fillHint = (state: AppState): boolean => {
    const keys = hint && state.selection === null ? hint.keys(state) : [];
    hintLine.hidden = keys.length === 0;
    const key = JSON.stringify(keys);
    if (key !== hintKey) {
      hintKey = key;
      hintLine.replaceChildren(
        ...keys.map((k) =>
          el("span", { class: "tip-key" }, cap ? cap(k.key) : k.key, el("span", { class: "tip-key-word", text: k.word }), k.fig ? el("span", { class: "tip-key-fig", text: k.fig }) : null),
        ),
      );
    }
    return keys.length > 0;
  };
  let shown: TooltipModel | null = null;
  let shownRow: RowTipModel | null = null;
  // A tap on a row fires the mouse events of a hover too; a touch has no tooltip, as on the map.
  let touch = false;
  let phase: TipPhase = "hidden";
  let timer: ReturnType<typeof setTimeout> | undefined;
  let side: TipSide = { right: true, below: true };

  const fill = (model: TooltipModel, bounds: Area) => {
    tip.style.maxWidth = `${tooltipWidth(bounds)}px`;
    setText(title, model.title);
    setText(size, model.size);
    size.hidden = model.size === "";
    placeLine.hidden = !model.place;
    tip.classList.toggle("has-place", !!model.place);
    setText(placeName, model.place?.name ?? "");
    setText(placeSize, model.place?.size ?? "");
    shown = model;
  };

  const view = (): Area => ({ x: 0, y: 0, width: window.innerWidth, height: window.innerHeight });

  /** Beside a row: the same one piece as on the map; while the details of the next row load, it keeps the row it shows. */
  const renderRow = (state: AppState) => {
    const model = rowTipModel(state);
    if (model) {
      delete tip.dataset.label;
      tip.classList.remove("is-keys-only");
      tip.classList.add("is-row");
      tip.style.maxWidth = `${tooltipWidth(view())}px`;
      title.hidden = false;
      setText(title, model.title);
      setText(size, model.size);
      size.hidden = model.size === "";
      rule.hidden = model.rule === null;
      placeLine.hidden = true;
      tip.classList.remove("has-place");
      rule.replaceChildren(...(model.rule ? [el("span", { class: "tip-rule-title", text: model.rule.title })] : []));
      fillHint(state);
      shown = null;
      shownRow = model;
      tip.hidden = false;
    } else if (!shownRow) {
      tip.hidden = true;
      return;
    }
    const at = rows?.(shownRow.id);
    if (!at) {
      tip.hidden = true;
      return;
    }
    const place = placeRowTip(at.row, at.panel, { width: tip.offsetWidth, height: tip.offsetHeight }, view());
    tip.style.transform = `translate(${Math.round(place.left)}px, ${Math.round(place.top)}px)`;
  };

  /**
   * Shown: new content replaces the old in place, the name, the size and the keys line in one go. While the
   * details of a new block load, the tooltip keeps all it shows; with nothing to keep it waits for them.
   */
  const render = (state: AppState) => {
    if (!tipVisible(phase)) {
      tip.hidden = true;
      delete tip.dataset.label;
      shown = null;
      shownRow = null;
      return;
    }
    if (state.hover?.source === "list" && state.hover.row) return renderRow(state);
    const bounds = area();
    const hovered = state.hover?.source === "map" ? state.hover.slot : -1;
    const placed = labels();
    const wasHidden = tip.hidden;
    const model = tooltipModel(state);
    // The content of a row is nothing to keep for another item: wait for its details. With no item it stays for the grace.
    if (!model && shownRow && state.hover) tip.hidden = true;
    if (model) {
      tip.classList.remove("is-row");
      rule.hidden = true;
      shownRow = null;
      // The block shows its own name and size on the map: the tooltip would only repeat them. It shows only the keys line.
      if (hovered >= 0 && !model.place && placed.some((l) => l.slot === hovered && l.full)) {
        tip.dataset.label = "full";
        tip.classList.add("is-keys-only");
        shown = null;
        title.hidden = true;
        size.hidden = true;
        tip.style.maxWidth = `${tooltipWidth(bounds)}px`;
        tip.hidden = !fillHint(state);
      } else {
        delete tip.dataset.label;
        tip.classList.remove("is-keys-only");
        title.hidden = false;
        if (model.title !== shown?.title || model.size !== shown.size || model.place?.name !== shown.place?.name || model.place?.size !== shown.place?.size) fill(model, bounds);
        fillHint(state);
        tip.hidden = false;
      }
    }
    if (tip.hidden) return;
    const pointer = state.hover?.source === "map" ? state.hover.pointer : null;
    if (!pointer) return;
    if (wasHidden) side = { right: true, below: true };
    const box = { width: tip.offsetWidth, height: tip.offsetHeight };
    const place = placeTooltip(pointer, box, bounds, side, placed, hovered);
    side = { right: place.right, below: place.below };
    tip.style.transform = `translate(${Math.round(place.left)}px, ${Math.round(place.top)}px)`;
  };

  const step = (event: TipEvent) => {
    const next = tipStep(phase, event);
    phase = next.phase;
    if (next.timer !== "keep") {
      clearTimeout(timer);
      timer = undefined;
    }
    if (next.timer === "delay" || next.timer === "grace") {
      timer = setTimeout(() => step("timer"), next.timer === "delay" ? delayMs : TIP_GRACE_MS);
    }
    render(store.get());
  };

  store.subscribe((state, prev) => {
    if (state.menu || state.commandsOpen || state.matchesOpen || state.sheet !== prev.sheet || state.layout !== prev.layout) {
      if (phase !== "hidden") step("hide");
      return;
    }
    if (changed(state, prev, "labels") && phase !== "hidden") render(state);
    if (state.selection !== prev.selection && phase !== "hidden") render(state);
    if (state.hover === prev.hover && state.hoverInfo === prev.hoverInfo) return;
    step(tipHover(state, touch) ? "item" : "leave");
  });
  hint?.onChange(() => {
    if (phase !== "hidden") render(store.get());
  });
  const hide = () => {
    if (phase !== "hidden") step("hide");
  };
  // Only a scroll that moves the map hides it; the index scrolls to the hovered row.
  const movesMap = (target: EventTarget | null) =>
    target instanceof Document || (target instanceof Node && (!map || target.contains(map)));
  // Beside a row, any scroll moves the row away from it.
  window.addEventListener("scroll", (event) => (movesMap(event.target) || shownRow !== null) && hide(), { capture: true, passive: true });
  const pointer = (event: PointerEvent) => (touch = event.pointerType === "touch");
  window.addEventListener("pointerover", pointer, { capture: true, passive: true });
  window.addEventListener("pointerdown", pointer, { capture: true, passive: true });
  window.addEventListener("keydown", (event) => {
    if (event.key === "Escape") hide();
  });
}
