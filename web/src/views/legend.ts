import { canReview, Kind, type Breakdown, type ColourMode } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { AGE_LABELS, AGE_UNKNOWN, GROUP_KEYS, GROUP_LABELS, type GroupKey, type Palette } from "../colors/palette.ts";
import { formatFigure, plural } from "../format/format.ts";
import type { TreemapLayout } from "../model/layout.ts";
import { setMapView } from "../model/setsheet.ts";
import { colourModes, type AppState, type SetMapView } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { capital, SET_WORDS } from "../model/setstate.ts";
import { signClass } from "./setsign.ts";
import { el } from "./dom.ts";

/** One class of the key: its swatch and its share of the bytes of the shown folder. */
export interface KeyRow {
  /** Class index in the colouring of the mode: a GROUP_KEYS index, or an age class (AGE_UNKNOWN for no date). */
  cls: number;
  name: string;
  color: string;
  /** Percent with one decimal, "<0.1", or "–" when the class is absent. */
  share: string;
  fraction: number;
  pressed: boolean;
  /** By rule: what the level means, after the name on its line; empty in the other modes. */
  meaning: string;
}

function percent(f: number): string {
  if (f <= 0) return "–";
  if (f < 0.001) return "<0.1\u2009%";
  return `${(f * 100).toFixed(1)}\u2009%`;
}

/** Area of the "small items" blocks against the map. */
export function smallItemsShare(layout: TreemapLayout | null): number {
  if (!layout || layout.width <= 0 || layout.height <= 0) return 0;
  let area = 0;
  for (let i = 0; i < layout.count; i++) if (layout.kind[i] === Kind.Other) area += layout.w[i]! * layout.h[i]!;
  return area / (layout.width * layout.height);
}

/** One class of a mode with its bytes: the base of the key and of the summary bar. */
export interface ClassBytes {
  cls: number;
  name: string;
  color: string;
  bytes: number;
  /** By rule: what the level means; empty otherwise. */
  meaning: string;
}

/** The age classes from recent to older, then no date. */
export const AGE_ORDER: readonly number[] = [0, 1, 2, 3, 4, 5, AGE_UNKNOWN];

/**
 * The classes of a mode in their key order, with bytes from a breakdown
 * (all zero without one). Types: largest on a typical disk first. Ages:
 * the oldest first.
 */
export function classBytes(breakdown: Breakdown | null, palette: Palette, mode: ColourMode): ClassBytes[] {
  if (mode === "age") {
    const bytes = new Map<number, number>();
    for (const a of breakdown?.ages ?? []) {
      const cls = a.age >= 0 && a.age < AGE_UNKNOWN ? a.age : AGE_UNKNOWN;
      bytes.set(cls, (bytes.get(cls) ?? 0) + a.allocated);
    }
    return AGE_ORDER.map((cls) => ({ cls, name: AGE_LABELS[cls]!, color: palette.age(cls).fill, bytes: bytes.get(cls) ?? 0, meaning: "" }));
  }
  const bytes = new Map<GroupKey, number>();
  for (const g of breakdown?.groups ?? []) {
    const key = palette.keyOf(g.group);
    bytes.set(key, (bytes.get(key) ?? 0) + g.allocated);
  }
  return GROUP_KEYS.map((key, cls) => ({ cls, name: GROUP_LABELS[key], color: palette.key(key), bytes: bytes.get(key) ?? 0, meaning: "" }));
}

/** The classes of the active mode with shares by bytes of the shown folder from the breakdown. */
export function keyRows(state: AppState, mode: ColourMode = state.colour): KeyRow[] {
  const { palette, sheetBreakdown, current } = state;
  const breakdown = sheetBreakdown && sheetBreakdown.id === current?.id &&
    sheetBreakdown.scanId === current.scanId ? sheetBreakdown : null;
  const classes = classBytes(breakdown, palette, mode);
  const total = classes.reduce((sum, c) => sum + c.bytes, 0);
  return classes.map((c) => {
    const fraction = total > 0 ? c.bytes / total : 0;
    return {
      cls: c.cls,
      name: c.name,
      color: c.color,
      // No breakdown yet, or a folder with no scanned bytes (empty, or not scanned): blank, not a column of "–".
      share: breakdown === null || total <= 0 ? "" : percent(fraction),
      fraction,
      pressed: state.keyFocus === c.cls,
      meaning: c.meaning,
    };
  });
}

export interface ScaleSquare {
  bytes: number;
  side: number;
  label: string;
}

/**
 * True-scale squares: the map has no frames, so one pixel of area stands for
 * the same bytes everywhere. Three squares a decade apart, the largest at
 * most `maxSide` pixels wide.
 */
export function scaleSquares(bytesPerPx: number, maxSide = 72): ScaleSquare[] {
  if (!(bytesPerPx > 0)) return [];
  const decade = 10 ** Math.floor(Math.log10(bytesPerPx * maxSide * maxSide));
  let top = decade;
  for (const k of [5, 2, 1]) {
    if (Math.sqrt((k * decade) / bytesPerPx) <= maxSide) {
      top = k * decade;
      break;
    }
  }
  while (Math.sqrt(top / bytesPerPx) > maxSide) top /= 10;
  return [top, top / 10, top / 100].map((b) => ({
    bytes: b,
    side: Math.sqrt(b / bytesPerPx),
    label: formatFigure(b).replace(/\.0+(?= )/, ""),
  }));
}

/** The bytes of one square pixel of the shown map: of the shown folder on sheet I, of the root of the map on sheet II. */
export function bytesPerPixel(state: AppState): number {
  const { layout, current } = state;
  if (!layout || layout.width <= 0 || layout.height <= 0) return 0;
  const area = layout.width * layout.height * state.camera.zoom ** 2;
  if (current && layout.rootId === current.id && !layout.set) return current.allocated / area;
  if (state.sheet !== "set") return 0;
  return (layout.values.get(layout.rootId) ?? 0) / area;
}

/** The line under the map of only the set: the places too small to draw, with their size; null when every place is drawn. */
export function hiddenPlacesNote(state: Pick<AppState, "sheet" | "layout">): string | null {
  const info = state.sheet === "set" ? state.layout?.set : null;
  if (!info || info.hidden <= 0) return null;
  return `${plural(info.hidden, "more item", "more items")}, ${formatFigure(info.hiddenAllocated)}`;
}

export interface KeyElements {
  /** The Place / Age switch. */
  mode: HTMLElement;
  classes: HTMLElement;
  signs: HTMLElement;
  scale: HTMLElement;
  /** The header holds the colour controls. On phones the key fits under the path instead. */
  band?: HTMLElement;
  /** The Names switch (key L). */
  names?: HTMLButtonElement;
  footer?: HTMLElement;
}

/** The rows of the classes: the band has three; a class column fills from the top. */
export const BAND_ROWS = 3;

/**
 * The classes to show when only `keep` of them fit: the smallest by bytes
 * (never the one in focus) go into one "more" row at the end.
 */
export function joinSmallest(rows: readonly KeyRow[], keep: number): { shown: KeyRow[]; joined: KeyRow[] } {
  if (keep >= rows.length) return { shown: [...rows], joined: [] };
  const order = rows
    .map((r, i) => ({ r, i }))
    .sort((a, b) => Number(b.r.pressed) - Number(a.r.pressed) || b.r.fraction - a.r.fraction || a.i - b.i);
  const kept = new Set(order.slice(0, Math.max(0, keep - 1)).map((x) => x.i));
  return { shown: rows.filter((_, i) => kept.has(i)), joined: rows.filter((_, i) => !kept.has(i)) };
}

/** What the band of sheet II shows: the map of the view, and whether the view can change (only with review on). */
export function setBandModel(state: AppState): { view: SetMapView; onlyOffered: boolean } {
  return { view: setMapView(state), onlyOffered: canReview(state.status) && !state.reviewError };
}

export function mountLegend(parts: KeyElements, store: Store<AppState>, controller: Controller): void {
  parts.classes.addEventListener("click", (event) => {
    const row = (event.target as Element).closest<HTMLElement>("button[data-class]");
    if (row) controller.setKeyFocus(Number(row.dataset.class));
  });

  const modeButton = (mode: ColourMode, text: string, title: string) => {
    const button = el("button", {
      class: "mode-option",
      text,
      title,
      attrs: { type: "button", "data-mode": mode, "aria-pressed": "false" },
    });
    button.addEventListener("click", () => controller.setColour(mode));
    return button;
  };
  const allButtons: Record<ColourMode, HTMLElement> = {
    place: modeButton("place", "Place", "Colour the map by place (A)"),
    age: modeButton("age", "Age", "Colour the map by the age of the last change (A)"),
  };
  // Sheet II holds "On the disk | Only the set" in the same place; the colour mode stays as sheet I has it.
  const viewButton = (view: SetMapView, text: string, title: string) => {
    const button = el("button", { class: "mode-option", text, title, attrs: { type: "button", "data-view": view, "aria-pressed": "false" } });
    button.addEventListener("click", () => controller.setSetView(view));
    return button;
  };
  const viewButtons: Record<SetMapView, HTMLButtonElement> = {
    disk: viewButton("disk", "On the disk", "The marked items on the map of the whole disk"),
    only: viewButton("only", "Only the marked", "A map of only the marked items, without excluded items"),
  };
  let offered = "";
  const renderMode = (state: AppState) => {
    const onSet = state.sheet === "set";
    const modes = onSet ? ["disk", "only"] : colourModes(state.status);
    if (`${state.sheet}:${modes.join()}` !== offered) {
      offered = `${state.sheet}:${modes.join()}`;
      parts.mode.replaceChildren(...(onSet ? Object.values(viewButtons) : colourModes(state.status).map((m) => allButtons[m])));
      parts.mode.setAttribute("aria-label", onSet ? "Map of the marked items" : "Colour of the map");
    }
    if (onSet) {
      const { view, onlyOffered } = setBandModel(state);
      for (const b of Object.values(viewButtons)) b.setAttribute("aria-pressed", String(b.dataset.view === view));
      viewButtons.only.disabled = !onlyOffered;
      return;
    }
    for (const b of Object.values(allButtons)) b.setAttribute("aria-pressed", String(b.dataset.mode === state.colour));
  };

  const names = parts.names;
  names?.addEventListener("click", () => controller.toggleLabels());
  const renderNames = (state: AppState) => {
    if (!names) return;
    const ready = state.phase === "ready";
    names.disabled = !ready;
    names.setAttribute("aria-pressed", String(ready && state.labels));
    names.title = `${state.labels ? "Hide" : "Show"} the names on the map (L)`;
    names.setAttribute("aria-keyshortcuts", "L");
  };

  const swatch = (color: string, extra = "") => {
    const s = el("span", { class: `swatch${extra}` });
    s.style.setProperty("--item", color);
    return s;
  };

  const renderClasses = (state: AppState) => {
    const rows = state.colour === "age" && state.sheet === "disk" ? keyRows(state).filter((r) => r.cls !== AGE_UNKNOWN || r.fraction > 0) : [];
    const active = parts.classes.contains(document.activeElement) ? (document.activeElement as HTMLElement).dataset.class : null;
    parts.classes.replaceChildren(...rows.map((r) => {
      const hint = r.name + (r.share && r.share !== "–" ? " · " + r.share : "");
      const b = el("button", {
        class: "key-row", title: hint,
        attrs: { type: "button", "data-class": String(r.cls), "aria-label": hint, "aria-pressed": String(r.pressed) },
      }, swatch(r.color), el("span", { class: "key-name", text: r.name }), el("span", { class: "key-share", text: r.share }));
      return el("li", { class: r.share === "–" ? "is-absent" : "" }, b);
    }));
    parts.classes.classList.toggle("has-focus", state.keyFocus !== null);
    if (active) parts.classes.querySelector<HTMLElement>(`[data-class="${active}"]`)?.focus({ preventScroll: true });
  };

  // The set signs, only with review on: dense hatch, light hatch, dashed square. Sheet II: the signs of its map.
  const renderSigns = (state: AppState) => {
    const sign = (state: "in" | "through" | "kept" | "none", title: string, text = capital(SET_WORDS[state]), extra = "") =>
      el("li", { title }, el("span", { class: `${signClass({ sign: state, inside: null })}${extra}`, attrs: { "aria-hidden": "true" } }), el("span", { text }));
    const onSet = state.sheet === "set";
    // The signs follow the map that is drawn, so they change once, with it.
    const view: SetMapView = state.layout?.set ? "only" : "disk";
    const hidden = hiddenPlacesNote(state);
    const signs = !canReview(state.status) || state.reviewError || (!onSet && !state.deleteSet?.present)
      ? []
      : onSet && view === "only"
        ? [
            el("li", { class: "key-note", text: "Only the marked items, without excluded items" }),
            ...(hidden ? [el("li", { class: "key-note is-hidden-places", title: "Marked items too small to draw on this map", text: hidden })] : []),
          ]
        : onSet
          ? [
              sign("in", "Hatched items are marked to delete"),
              sign("kept", "Excluded: not deleted with its folder"),
              sign("none", "All other files and folders, faded", `${capital(SET_WORDS.none)} (faded)`, " is-veiled"),
            ]
          : [
              sign("in", "Hatched items are marked to delete"),
              sign("through", "An item inside a marked folder goes with that folder", "Marked with its folder"),
              sign("kept", "Excluded: not deleted with its folder"),
            ];
    parts.signs.replaceChildren(...signs);
    parts.signs.hidden = signs.length === 0;
  };

  const renderScale = (state: AppState) => {
    const bpp = bytesPerPixel(state);
    const squares = scaleSquares(bpp, 40);
    if (squares.length === 0) {
      parts.scale.replaceChildren();
      return;
    }
    const box = el("div", { class: "scale-squares" });
    for (const [i, s] of squares.entries()) {
      const sq = el("span", { class: `scale-square is-${i}` });
      sq.style.setProperty("--side", `${s.side}px`);
      box.append(el("span", { class: "scale-item" }, sq, el("span", { class: "scale-label", text: s.label })));
    }
    parts.scale.title = `Each square pixel is ${formatFigure(bpp)} at this zoom`;
    parts.scale.replaceChildren(box);
  };

  // Sheet II has no classes: its map keeps the colours of sheet I, and the band names the signs of the set.
  const renderSheet = (state: AppState) => {
    const parent = state.shell === "sheet" ? parts.footer : parts.band;
    if (parent && parts.classes.parentElement !== parent) parent.append(parts.classes);
    parts.classes.hidden = state.sheet === "set";
  };

  const render = (state: AppState) => {
    renderMode(state);
    renderNames(state);
    renderClasses(state);
    renderScale(state);
    renderSigns(state);
    renderSheet(state);
  };
  render(store.get());
  store.subscribe((state, prev) => {
    if (changed(state, prev, "shell", "layout", "current", "phase", "sheet", "palette", "colour", "keyFocus", "labels", "sheetBreakdown", "setView", "deleteSet", "reviewError") ||
        canReview(state.status) !== canReview(prev.status)) render(state);
    else if (state.camera.zoom !== prev.camera.zoom) renderScale(state);
  });
}
