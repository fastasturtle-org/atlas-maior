import type { Controller } from "../app/controller.ts";
import { canReview, Kind } from "../api/types.ts";
import { displayedScan, hostName, removalPending, type AppState } from "../state/app-state.ts";
import { deleteNowHint } from "../model/hosts.ts";
import { changed, type Store } from "../state/store.ts";
import { cutHash, safeText } from "../format/names.ts";
import { driveReviewTarget } from "../model/drivereview.ts";
import { canReveal, nativePath, revealLabel, scannerSystem } from "../model/platform.ts";
import { formatFigure, formatShare } from "../format/format.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";
import { modalOpen } from "./modal.ts";
import { ariaShortcut, shortcutLabel } from "./keys.ts";
import { deleteModel, deleteTarget, knownSize, placeModel, selectionPending, shownPlace, STALE_MS, type PlaceModel } from "./placemodel.ts";
import { markReason, markRefusal, setToggleModel, WAIT_DELETE_TEXT } from "./setmodel.ts";
import { placeHoldLeft, releasePlace } from "./placehold.ts";
import { signClass } from "./setsign.ts";
import { cutNames, keepNamesCut } from "./midcut.ts";

/** Text of an empty slot: a no-break space gives the row its line height. */
const NO_TEXT = " ";

/** The name of an item from what the page has already: its row in the index, or its label on the map. */
function knownName(state: AppState, id: number): string | null {
  const row = state.children?.items.find((c) => c.id === id);
  if (row) return row.kind === Kind.Dir ? `${safeText(row.name)}/` : safeText(row.name);
  const label = state.layout?.labels.get(id);
  return label === undefined ? null : safeText(label);
}

/**
 * The place block at the top of the right column: the name (the selection,
 * else the shown folder) with its size, one line of facts, the dates, the
 * rule line (mounted by the "What is this" view) and one row of actions:
 * the set toggle, Reveal and a quiet "Delete now…" (of the selection, else of
 * the shown folder). The dates take two lines, one for each date, in every state.
 */
export function mountPlace(box: HTMLElement, store: Store<AppState>, controller: Controller, mac: boolean): void {
  const heading = el("div", { class: "folio-head" });
  const name = el("h2", { class: "place-name" });
  const size = el("span", { class: "place-size" });
  const facts = el("p", { class: "place-facts" });
  const dates = el("p", { class: "place-dates" });
  const addMount = el("button", {
    class: "button is-text scan-mount", attrs: { type: "button" },
    title: "Scan this folder and include it on the current map. Added folders are read-only.",
  }, icon("map"), "Scan & add to map");
  const rule = el("section", { class: "whatis", attrs: { id: "whatis", "aria-label": "What is this" } });
  rule.hidden = true;
  const signBox = el("span", { class: "set-sign", attrs: { "aria-hidden": "true" } });
  const setLabel = el("span", { class: "label", text: "Mark to delete" });
  const setToggle = el(
    "button",
    { class: "button set-toggle is-text", attrs: { type: "button", "aria-pressed": "false" } },
    signBox,
    setLabel,
    el("kbd", { text: shortcutLabel("set", mac) }),
  );
  const revealWord = el("span", { class: "label" });
  const reveal = el(
    "button",
    { class: "button place-reveal", attrs: { type: "button", "aria-keyshortcuts": ariaShortcut("reveal", mac) } },
    icon("reveal"),
    revealWord,
  );
  const remove = el(
    "button",
    { class: "link-button delete-now", attrs: { type: "button" } },
    icon("delete"),
    el("span", { class: "label", text: "Delete now…" }),
  );
  const deleteText = el("p", { class: "delete-state", attrs: { role: "status", "aria-live": "polite" } });
  const reason = el("span");
  const lock = el("span", { class: "place-lock", attrs: { hidden: "", role: "status" } }, icon("lock"), reason);
  const review = el("button", {
    class: "button is-text review-drive", text: "Mark anyway…",
    attrs: { type: "button", hidden: "", "aria-haspopup": "dialog", "aria-controls": "drive-review-root" },
  });
  const actions = el("div", { class: "place-actions" }, setToggle, lock, review, reveal);
  const row = el("div", { class: "place-row" }, actions, deleteText, remove);
  // Reveal gives up its word only when the row would overflow (as with "Marked to delete" and "Delete now…" in a narrow column).
  const fitReveal = () => {
    row.classList.remove("is-tight");
    if (actions.scrollWidth > actions.clientWidth + 1 || reason.scrollHeight > reason.clientHeight + 1) row.classList.add("is-tight");
  };
  if (typeof ResizeObserver !== "undefined") new ResizeObserver(fitReveal).observe(row);
  const group = el("button", { class: "link-button folio-parent", attrs: { type: "button" } });
  group.hidden = true;
  group.addEventListener("click", () => controller.widen());
  box.replaceChildren(heading, el("header", { class: "place-head" }, name, size), facts, dates, rule, row, group);

  let shown: PlaceModel | null = null;
  review.addEventListener("click", () => {
    if (shown && !modalOpen() && !review.closest("[hidden], [inert]")) controller.set.reviewDriveFolder(shown.id);
  });
  reveal.addEventListener("click", () => shown && void controller.reveal(shown.id));
  remove.addEventListener("click", () => {
    const target = deleteTarget(store.get());
    if (target) void controller.itemDelete.start(target.id);
    else if (remove.getAttribute("aria-disabled") === "true") controller.notify(WAIT_DELETE_TEXT);
  });
  setToggle.addEventListener("click", () => {
    const id = shownPlace(store.get())?.id;
    if (id !== undefined) void controller.set.toggle(id);
  });
  addMount.addEventListener("click", () => {
    const node = shownPlace(store.get());
    if (shown?.mountScanId != null && node?.notEntered && node.id === shown.id && node.scanId === shown.mountScanId) {
      void controller.scanMount(shown.id, shown.mountScanId);
    }
  });
  const enableMount = (state: AppState) => {
    addMount.disabled = state.status?.state === "scanning" || removalPending(state) || state.pendingMarks > 0 ||
      state.switchingRoot || displayedScan(state) !== shown?.mountScanId;
  };

  const actionState = (button: HTMLButtonElement, key: "set" | "delete", waits: boolean) => {
    const off = button.disabled || waits;
    button.setAttribute("aria-disabled", String(off));
    if (off) button.removeAttribute("aria-keyshortcuts");
    else button.setAttribute("aria-keyshortcuts", ariaShortcut(key, mac));
  };
  const renderSet = (state: AppState) => {
    if (selectionPending(state)) {
      lock.hidden = true;
      review.hidden = true;
      return;
    }
    const info = shownPlace(state);
    const model = setToggleModel(state, info);
    const blocked = state.selection !== null && canReview(state.status) && !model.show && info?.protected;
    lock.hidden = !blocked;
    setText(reason, blocked ? markReason(blocked) : "");
    const reviewTarget = driveReviewTarget(state);
    lock.title = reviewTarget ? `Review ${safeText(nativePath(reviewTarget.path, state.status))} before marking (M)`
      : blocked && info ? markRefusal(nativePath(info.path, state.status), blocked) : "";
    lock.setAttribute("aria-label", lock.title);
    review.hidden = !blocked || !reviewTarget;
    setToggle.hidden = !model.show;
    setToggle.title = model.title;
    setToggle.setAttribute("aria-pressed", String(model.pressed));
    // Off while a delete runs: it stays in view, and a press gives the notice why.
    actionState(setToggle, "set", model.off);
    setText(setLabel, model.label);
    signBox.className = signClass(model);
  };

  // The line of a delete takes the place of the toggle and Reveal in the same row, so the block keeps its height.
  const renderDelete = (state: AppState) => {
    const model = deleteModel(state);
    if (!selectionPending(state)) {
      const waits = model.waiting;
      remove.hidden = !model.canDelete && !waits;
      actionState(remove, "delete", waits);
      remove.title = waits ? WAIT_DELETE_TEXT : shown ? deleteNowHint(shown.name, hostName(state), shortcutLabel("delete", mac)) : "";
    }
    const line = model.line;
    deleteText.hidden = line === null;
    actions.hidden = line !== null;
    if (!line) {
      deleteText.classList.remove("is-error");
      deleteText.replaceChildren();
      deleteText.title = "";
      return;
    }
    deleteText.classList.toggle("is-error", line.tone === "error");
    deleteText.title = [`${line.before}${line.name ?? ""}${line.after}`, ...line.details].join("\n");
    deleteText.replaceChildren(line.before, line.name ? el("span", { class: "name", text: line.name }) : "", line.after);
  };

  // While the details of a new selection load, the block keeps what it shows; after STALE_MS the name and
  // the size of the new item come from the index or the map and the other old figures go quiet.
  let everShown = false;
  let staleTimer: ReturnType<typeof setTimeout> | undefined;
  const showStale = () => {
    const state = store.get();
    if (!selectionPending(state)) return;
    box.classList.add("is-stale");
    const bytes = knownSize(state, state.selection!);
    // A size that is not known yet is no size: never the figure of the item before.
    setText(size, bytes !== null ? formatFigure(bytes) : NO_TEXT);
    setText(name, knownName(state, state.selection!) ?? NO_TEXT);
  };
  const render = (state: AppState) => {
    const aggregate = state.aggregate;
    row.hidden = !!aggregate;
    group.hidden = !aggregate?.parent || aggregate.parent.id === state.current?.id;
    if (aggregate) {
      clearTimeout(staleTimer);
      const { slot, layout, parent } = aggregate;
      box.hidden = false;
      shown = null;
      box.classList.remove("is-stale");
      box.classList.add("is-selected");
      setText(heading, "Selected group");
      setText(name, "Small items");
      name.dataset.cut = name.textContent ?? "";
      name.title = "";
      setText(size, formatShare(layout.w[slot]! * layout.h[slot]!, layout.width * layout.height).replace("%", " %"));
      setText(facts, "Share of the map at this scale");
      facts.title = "";
      dates.classList.remove("is-cross", "is-blank");
      dates.title = "";
      dates.replaceChildren(parent ? `Folder total · ${formatFigure(parent.allocated)}` : "");
      setText(group, parent ? `Select ${cutHash(safeText(parent.name))}` : "");
      return;
    }
    const model = placeModel(state, Date.now());
    if (model === null && selectionPending(state) && everShown) {
      if (box.classList.contains("is-stale")) showStale();
      else {
        clearTimeout(staleTimer);
        staleTimer = setTimeout(showStale, STALE_MS);
      }
      return;
    }
    clearTimeout(staleTimer);
    box.classList.remove("is-stale");
    shown = model;
    box.hidden = model === null;
    box.classList.toggle("is-selected", state.selection !== null);
    if (!model) return;
    everShown = true;
    setText(heading, state.selection === null ? "Overview" : model.isDir ? "Selected folder" : "Selected file");
    const fullName = model.name === "/" ? "Disk root" : nativePath(model.name, state.status);
    name.dataset.cut = fullName;
    setText(name, cutHash(fullName));
    name.title = safeText(nativePath(shownPlace(state)?.path ?? "", state.status));
    setText(size, model.size || NO_TEXT);
    facts.replaceChildren(...model.facts.map((f) => el("span", { text: f })));
    facts.title = model.facts.join(" · ");
    if (model.mountScanId != null) {
      enableMount(state);
      dates.replaceChildren(addMount);
      dates.classList.add("is-cross");
      dates.classList.remove("is-blank");
      dates.title = "";
    } else {
      const times = model.dates.map(({ key, value }) => el("span", { class: "date-line", text: `${key} ${value}` }));
      if (model.about) dates.replaceChildren(model.about);
      else if (times.length) dates.replaceChildren(...times);
      else dates.replaceChildren(NO_TEXT);
      dates.classList.remove("is-cross");
      dates.title = model.about ?? times.map((t) => t.textContent).join("\n");
      // No known date: no line, as a place without a rule has no rule line.
      dates.classList.toggle("is-blank", !model.about && !times.length);
    }
    const label = revealLabel(state.status);
    setText(revealWord, scannerSystem(state.status) === "Windows" ? label : "Reveal");
    reveal.setAttribute("aria-label", label);
    reveal.title = `${label} (${shortcutLabel("reveal", mac)})`;
    reveal.hidden = !canReveal(state.status);
    cutNames(box);
  };
  keepNamesCut(box);
  // A held block (see placehold.ts) shows the cleared selection a moment later, all parts at once,
  // unless a new selection or a new folder comes first.
  let held: ReturnType<typeof setTimeout> | undefined;
  const renderAll = () => {
    held = undefined;
    const state = store.get();
    render(state);
    renderSet(state);
    renderDelete(state);
    fitReveal();
  };
  const guard = (state: AppState) => {
    const waiting = !!state.current && !!state.status && displayedScan(state) === null;
    if (setToggle.disabled === waiting) return;
    setToggle.disabled = remove.disabled = reveal.disabled = review.disabled = waiting;
    const pending = removalPending(state);
    actionState(setToggle, "set", pending);
    actionState(remove, "delete", pending);
  };
  store.subscribe((state, prev) => {
    if (state.current !== prev.current || state.status?.scanId !== prev.status?.scanId || displayedScan(state) !== displayedScan(prev)) guard(state);
    if (shown?.mountScanId != null) enableMount(state);
    if (held !== undefined) {
      if (state.selection === null && !state.aggregate && state.current === prev.current) return;
      clearTimeout(held);
      releasePlace();
      renderAll();
      return;
    }
    const wait = !state.aggregate && state.selection === null && prev.selection !== null && state.current === prev.current ? placeHoldLeft() : 0;
    if (wait > 0) {
      held = setTimeout(renderAll, wait);
      return;
    }
    let painted = false;
    if (
      changed(state, prev, "selectionInfo", "selection", "aggregate", "current", "groups", "palette", "children", "layout") ||
      canReveal(state.status) !== canReveal(prev.status) || state.status?.system !== prev.status?.system
    ) {
      render(state);
      painted = true;
    }
    const actionsChanged = changed(state, prev, "selection", "selectionInfo", "aggregate", "current") ||
      state.status?.deleteEnabled !== prev.status?.deleteEnabled || removalPending(state) !== removalPending(prev);
    if (
      actionsChanged || state.deleteSet !== prev.deleteSet ||
      (state.selectionInfo?.canReviewOwner && changed(state, prev, "status", "tree", "remote", "phase", "error", "sheet",
        "panelOpen", "homeOpen", "switchingRoot", "menu", "hostDialog", "commandsOpen", "matchesOpen", "pendingMarks"))
    ) {
      renderSet(state);
      painted = true;
    }
    if (actionsChanged || state.deletion !== prev.deletion) {
      renderDelete(state);
      painted = true;
    }
    if (painted) fitReveal();
  });
  guard(store.get());
  render(store.get());
  renderDelete(store.get());
  renderSet(store.get());
  fitReveal();
}
