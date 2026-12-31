import { canReview } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { capital, moveWords, placeState, setMove, stateWords, type PlaceState } from "../model/setstate.ts";
import { removalPending, type AppState } from "../state/app-state.ts";
import { el } from "./dom.ts";
import { WAIT_TEXT } from "./setmodel.ts";

/** The sign of a set state: dense hatch, light hatch, dashed square, an empty box; a hatched corner for set places inside. */
export function signClass(state: { sign: PlaceState["sign"]; inside: unknown }): string {
  return `set-sign is-${state.sign}${state.inside ? " has-inside" : ""}`;
}

/** Rows have a sign slot while review is on, also before the set is known: the slot never comes later and moves the names. */
export function setShown(state: AppState): boolean {
  return canReview(state.status) && !state.reviewError;
}

/** Paints a sign for the place at its `data-path`; with `data-name` the title also says what a click does. */
export function paintSign(sign: HTMLElement, state: AppState): void {
  const path = sign.dataset.path;
  if (path === undefined) return;
  const place = placeState(state.deleteSet, path);
  sign.className = `${signClass(place)}${sign.dataset.name !== undefined ? " is-toggle" : ""}`;
  const words = capital(stateWords(place));
  const name = sign.dataset.name;
  if (name !== undefined) {
    const waiting = removalPending(state);
    sign.setAttribute("aria-disabled", String(waiting));
    if (waiting) {
      sign.title = WAIT_TEXT;
      sign.setAttribute("aria-label", words + ". " + WAIT_TEXT);
      return;
    }
  }
  const does = name !== undefined ? moveWords(setMove(place), name) : null;
  // A sign inside a control of its own (the square of a menu row) leaves the hint to that control.
  sign.title = sign.dataset.bare !== undefined ? "" : does ? `${words}. Click: ${does} (M)` : words;
  sign.setAttribute("aria-label", words);
}

/**
 * A sign of one place. With `controller` and `id` a click on it is the set
 * toggle of that place (the row under it does not get the click).
 */
export function placeSign(state: AppState, path: string, toggle?: { controller: Controller; id: number; name: string; scanId: number | null }): HTMLElement {
  const sign = el("span", { class: "set-sign", attrs: { "data-path": path, role: "img" } });
  if (toggle) {
    sign.dataset.name = toggle.name;
    sign.addEventListener("click", (event) => {
      event.stopPropagation();
      event.preventDefault();
      if (sign.getAttribute("aria-disabled") === "true") return toggle.controller.notify(WAIT_TEXT);
      void toggle.controller.set.toggle(toggle.id, toggle.scanId);
    });
    sign.addEventListener("dblclick", (event) => event.stopPropagation());
  }
  paintSign(sign, state);
  return sign;
}

/** Paints again every sign under a root, after a change of the set. */
export function repaintSigns(root: ParentNode, state: AppState): void {
  for (const sign of root.querySelectorAll<HTMLElement>(".set-sign[data-path]")) paintSign(sign, state);
}
