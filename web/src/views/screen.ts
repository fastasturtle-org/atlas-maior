import type { Controller } from "../app/controller.ts";
import type { AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";

export interface ScreenModel {
  title: string;
  detail: string;
  busy: boolean;
  /** The one action of the screen, if any. */
  action: "retry" | null;
}

/**
 * The full-page screen before the page has a status: no token, no
 * connection. A scan without a tree stands in the map frame (titleblock.ts).
 */
export function screenModel(state: AppState): ScreenModel | null {
  switch (state.phase) {
    case "ready":
    case "waiting":
      return null;
    case "no-token":
      return {
        title: "Open Atlas Maior from its own link",
        detail: "Use the current link from the terminal. In the desktop app, close this window and open the folder again.",
        busy: false,
        action: null,
      };
    case "connecting":
      return {
        title: state.error ? "No connection" : "Connecting…",
        detail: state.error ? `${state.error} Is Atlas Maior still running?` : "",
        busy: state.error === null,
        action: state.error ? "retry" : null,
      };
  }
}

export function mountScreen(screen: HTMLElement, store: Store<AppState>, controller: Controller): void {
  const title = el("h1", { class: "screen-title", attrs: { id: "screen-title" } });
  const detail = el("p", { class: "screen-detail", attrs: { id: "screen-detail" } });
  const action = el("button", { class: "button is-primary", text: "Try again", attrs: { type: "button" } });
  action.addEventListener("click", () => void controller.poll());
  const card = el("div", { class: "screen-card" }, title, detail, action);
  screen.replaceChildren(card);
  screen.setAttribute("aria-labelledby", title.id);
  screen.setAttribute("aria-describedby", detail.id);

  const render = (state: AppState) => {
    const model = screenModel(state);
    screen.hidden = model === null;
    if (!model) return;
    setText(title, model.title);
    setText(detail, model.detail);
    detail.hidden = model.detail === "";
    card.setAttribute("aria-busy", String(model.busy));
    action.hidden = model.action === null;
    if (state.phase === "no-token") action.remove();
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "phase", "error")) render(state);
  });
  render(store.get());
}
