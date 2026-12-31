import { canReview, type ColourMode } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { AGE_LABELS, AGE_UNKNOWN } from "../colors/palette.ts";
import { formatFigure, plural } from "../format/format.ts";
import { setMapView } from "../model/setsheet.ts";
import type { AppState, SetMapView } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { capital, SET_WORDS } from "../model/setstate.ts";
import { signClass } from "./setsign.ts";
import { el } from "./dom.ts";

function percent(f: number): string {
  if (f <= 0) return "–";
  if (f < 0.001) return "<0.1\u2009%";
  return `${(f * 100).toFixed(1)}\u2009%`;
}

/** Only Age has a colour key. Unknown ages share the last swatch, hidden when absent. */
export function ageRows({ current, sheetBreakdown, keyFocus, palette }: AppState) {
  const bytes = AGE_LABELS.map(() => 0);
  if (current && sheetBreakdown?.id === current.id && sheetBreakdown.scanId === current.scanId) {
    for (const { age, allocated } of sheetBreakdown.ages) {
      const cls = age >= 0 && age < AGE_UNKNOWN ? age : AGE_UNKNOWN;
      bytes[cls] += allocated;
    }
  }
  const total = bytes.reduce((sum, size) => sum + size, 0);
  return AGE_LABELS.map((name, cls) => ({
    cls,
    name,
    color: palette.age(cls).fill,
    share: total ? percent(bytes[cls] / total) : "",
    pressed: keyFocus === cls,
  })).filter(({ cls }) => cls !== AGE_UNKNOWN || bytes[cls] > 0);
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
  let modeSheet: AppState["sheet"] | undefined;
  const renderMode = (state: AppState) => {
    const onSet = state.sheet === "set";
    if (modeSheet !== state.sheet) {
      modeSheet = state.sheet;
      parts.mode.replaceChildren(...Object.values(onSet ? viewButtons : allButtons));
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

  const renderClasses = (state: AppState) => {
    const rows = state.colour === "age" && state.sheet === "disk" ? ageRows(state) : [];
    const active = parts.classes.contains(document.activeElement) ? (document.activeElement as HTMLElement).dataset.class : null;
    parts.classes.replaceChildren(...rows.map((r) => {
      const hint = r.name + (r.share && r.share !== "–" ? " · " + r.share : "");
      const b = el("button", {
        class: "key-row", title: hint,
        attrs: { type: "button", "data-class": String(r.cls), "aria-label": hint, "aria-pressed": String(r.pressed) },
      }, el("span", { class: "swatch" }));
      b.style.setProperty("--item", r.color);
      if (r.cls === AGE_UNKNOWN) b.append(el("span", { class: "key-name", text: r.name }));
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
