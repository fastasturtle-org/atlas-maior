import type { Controller } from "../app/controller.ts";
import { rulesOf, whatIsModel, type WhatIsModel } from "../model/rules.ts";
import type { AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el } from "./dom.ts";
import { fitPopover } from "./popoverfit.ts";
import { selectionPending, shownPlace } from "./placemodel.ts";

export function whatIsOf(state: AppState): WhatIsModel {
  const info = shownPlace(state);
  const rules = info && state.placeRules?.id === info.id ? state.placeRules.rules : rulesOf(info);
  return whatIsModel(info, rules);
}

export function mountWhatIs(box: HTMLElement, store: Store<AppState>, controller: Controller): void {
  const title = el("p", { class: "whatis-title" });
  const explain = el("p", { class: "whatis-explain" });
  const more = el("button", { class: "link-button whatis-more", text: "more", attrs: { type: "button", "aria-haspopup": "dialog" } });
  const dismiss = el("button", { class: "link-button whatis-close", text: "Close", attrs: { type: "button" } });
  const body = el("div", { class: "whatis-popover-body" });
  const popover = el(
    "div",
    { class: "whatis-popover", attrs: { role: "dialog", "aria-label": "What is this" } },
    body, dismiss,
  );
  box.replaceChildren(el("div", { class: "whatis-line" }, title, explain, more), popover);
  popover.hidden = true;
  let shown: WhatIsModel | null = null;

  const closePopover = () => {
    if (store.get().whatIsOpen) controller.setWhatIsOpen(false);
  };
  dismiss.addEventListener("click", closePopover);
  more.addEventListener("click", (event) => {
    event.stopPropagation();
    if (store.get().whatIsOpen) return closePopover();
    if (!shown) return;
    body.replaceChildren(
      el(
        "p",
        { class: "whatis-popover-title" },
        el("span", { class: "whatis-popover-name", text: shown.title }),
        shown.group ? el("span", { class: "whatis-group", text: shown.group }) : "",
        shown.draft ? el("span", { class: "draft-mark", text: "draft", title: "A draft group: its rules wait for a review" }) : "",
      ),
      el("p", { text: shown.explain }),
      shown.source ? el("p", { class: "whatis-source", text: shown.source }) : "",
    );
    controller.setWhatIsOpen(true);
  });
  document.addEventListener("click", (event) => {
    if (!popover.contains(event.target as Node)) closePopover();
  });
  // Esc closes it in the one order of the page (escapeStep); the key goes back to "more".
  const showPopover = (open: boolean) => {
    const had = popover.contains(document.activeElement);
    popover.hidden = !open;
    if (open) {
      fitPopover(popover, box);
      dismiss.focus({ preventScroll: true });
    }
    more.setAttribute("aria-expanded", String(open));
    if (had && !open) more.focus();
  };
  const render = (state: AppState) => {
    box.hidden = !!state.aggregate || state.status?.rules == null;
    // While the details of a new selection load, the line keeps what it shows, as the place block does.
    if (box.hidden || selectionPending(state)) return;
    const model = whatIsOf(state);
    shown = model;
    closePopover();
    const hasRule = model.kind === "rule";
    box.classList.toggle("is-empty", !hasRule);
    box.classList.toggle("is-blank", !model.title && !model.explain);
    title.replaceChildren(el("span", { class: "whatis-name", text: model.title }));
    title.title = model.title;
    explain.textContent = model.explain;
    explain.title = model.explain;
    more.hidden = !hasRule || !model.explain;
  };

  store.subscribe((state, prev) => {
    if (state.whatIsOpen !== prev.whatIsOpen) showPopover(state.whatIsOpen);
    if (
      changed(state, prev, "selection", "selectionInfo", "aggregate", "current", "placeRules", "rules", "palette") ||
      state.status?.rules?.revision !== prev.status?.rules?.revision ||
      (state.status?.rules == null) !== (prev.status?.rules == null)
    ) {
      render(state);
    }
  });
  render(store.get());
}
