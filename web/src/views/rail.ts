import { canReview } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { formatFigure, plural } from "../format/format.ts";
import { hasTree, type AppState, type Sheet } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import type { Scheme } from "../theme/inputs.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";
import { ariaShortcut, shortcutLabel, type Action } from "./keys.ts";
import { deleteOutcome, outcomeText, reviewUnavailable } from "./setmodel.ts";

/**
 * One tab of the rail. A tab is quiet when its sheet has nothing to show:
 * "empty" (an empty set) or "off" (delete is off on this server).
 */
export interface RailTab {
  sheet: Sheet;
  /** The Roman number. */
  no: string;
  /** The short name, at most 6 letters a line. */
  name: readonly string[];
  /** The size of what the sheet shows, "empty", "off", or nothing while it is not known. */
  sum: string;
  /** The hatch sign of the set before the number. */
  sign: boolean;
  open: boolean;
  quiet: "empty" | "off" | null;
  title: string;
}

const SHEETS: readonly { sheet: Sheet; no: string; name: readonly string[]; label: string; action: Action }[] = [
  { sheet: "disk", no: "I", name: ["Disk"], label: "Disk", action: "sheet1" },
  { sheet: "set", no: "II", name: ["To", "delete"], label: "To delete", action: "sheet2" },
];

function diskSum(state: AppState): string {
  const ready = state.phase === "no-token" ? null : state.status?.ready;
  return ready ? formatFigure(ready.allocated) : "";
}

/** The sum of tab II: what the set holds in the last scan, "deleting" while the delete runs, or why it holds nothing. */
function setSum(state: AppState): { sum: string; sign: boolean; quiet: RailTab["quiet"]; about: string } {
  const status = state.phase === "no-token" ? null : state.status;
  if (!status) return { sum: "", sign: false, quiet: "empty", about: "" };
  if (!canReview(status)) return { sum: "off", sign: false, quiet: "off", about: reviewUnavailable(status) };
  if (state.setDeletion?.phase === "removing") return { sum: "deleting", sign: true, quiet: null, about: "The marked items are being deleted." };
  if (state.reviewError) return { sum: "error", sign: false, quiet: null, about: state.reviewError };
  const outcome = deleteOutcome(state.setDeletion, status.rootPath, status.state === "scanning");
  if (outcome) return { sum: outcome.sum, sign: outcome.left.size > 0, quiet: null, about: outcomeText(outcome) };
  const set = state.deleteSet;
  if ((set ? set.places : status.set?.places) === 0) return { sum: "", sign: false, quiet: "empty", about: "Nothing is marked to delete." };
  if (!set) return { sum: "", sign: false, quiet: null, about: "" };
  return {
    sum: formatFigure(set.allocated),
    sign: true,
    quiet: null,
    about: `${plural(set.places, "item", "items")}, ${formatFigure(set.allocated)}.`,
  };
}

export function railModel(state: AppState, mac = false): RailTab[] {
  return SHEETS.map(({ sheet, no, name, label, action }) => {
    const key = shortcutLabel(action, mac);
    const open = !state.homeOpen && state.sheet === sheet;
    if (sheet === "disk") {
      return { sheet, no, name, sum: diskSum(state), sign: false, open, quiet: null, title: `${label} (${key})` };
    }
    const { sum, sign, quiet, about } = setSum(state);
    return { sheet, no, name, sum, sign, open, quiet, title: `${label} (${key})${about ? `\n${about}` : ""}` };
  });
}

/**
 * The theme switch: the sun and the moon side by side, the sign of the theme
 * in view in stronger ink. The title names what a click gives.
 */
export function themeSwitch(scheme: Scheme, mac = false): { on: "sun" | "moon"; checked: boolean; title: string } {
  const night = scheme === "dark";
  return { on: night ? "moon" : "sun", checked: night, title: `${night ? "Day" : "Night"} theme (${shortcutLabel("theme", mac)})` };
}

/**
 * The rail at the left edge: a tab for each sheet and the theme switch at its
 * foot. Its width never changes with its content, so the map keeps its size
 * when a sum changes or another sheet opens.
 */
export function mountRail(root: HTMLElement, store: Store<AppState>, controller: Controller, toggleTheme: () => void, mac: boolean): void {
  const home = el("button", {
    class: "rail-tab rail-home", title: `Home (${shortcutLabel("home", mac)})`,
    attrs: { type: "button", "data-sheet": "home", "aria-keyshortcuts": ariaShortcut("home", mac) },
  }, icon("home"), el("span", { class: "rail-name", text: "Home" }));
  home.addEventListener("click", () => controller.showHome());
  const tabs = SHEETS.map(({ sheet, action }) => {
    const sign = el("span", { class: "rail-sign", attrs: { "aria-hidden": "true" } });
    const no = el("span", { class: "rail-no" }, sign, el("span"));
    const name = el("span", { class: "rail-name" });
    const sum = el("span", { class: "rail-sum" });
    const button = el("button", { class: "rail-tab", attrs: { type: "button", "data-sheet": sheet, "aria-keyshortcuts": ariaShortcut(action, mac) } }, no, name, sum);
    button.addEventListener("click", () => controller.showSheet(sheet));
    return { button, sign, number: no.lastChild as HTMLElement, name, sum };
  });
  const signs = (["sun", "moon"] as const).map((name) => el("span", { class: "theme-sign", attrs: { "data-sign": name } }, icon(name)));
  const theme = el(
    "button",
    { class: "rail-theme", attrs: { id: "theme", type: "button", role: "switch", "aria-label": "Night theme", "aria-keyshortcuts": ariaShortcut("theme", mac) } },
    ...signs,
  );
  theme.addEventListener("click", toggleTheme);
  root.replaceChildren(home, el("div", { class: "rail-tabs" }, ...tabs.map((t) => t.button)), theme);

  const renderTheme = (state: AppState) => {
    const model = themeSwitch(state.palette.scheme, mac);
    theme.setAttribute("aria-checked", String(model.checked));
    theme.title = model.title;
    for (const sign of signs) sign.classList.toggle("is-on", sign.dataset.sign === model.on);
  };
  const render = (state: AppState) => {
    home.classList.toggle("is-open", state.homeOpen);
    if (state.homeOpen) home.setAttribute("aria-current", "page");
    else home.removeAttribute("aria-current");
    for (const [i, tab] of railModel(state, mac).entries()) {
      const part = tabs[i]!;
      part.button.disabled = state.switchingRoot;
      setText(part.number, tab.no);
      if (part.name.childElementCount !== tab.name.length) part.name.replaceChildren(...tab.name.map((line) => el("span", { text: line })));
      setText(part.sum, tab.sum);
      part.sign.hidden = !tab.sign;
      // Nothing can go into the set before the first map is there.
      part.button.hidden = tab.sheet === "set" && !tab.open && !hasTree(state);
      part.button.classList.toggle("is-open", tab.open);
      part.button.classList.toggle("is-quiet", tab.quiet !== null && !tab.open);
      part.button.dataset.quiet = tab.quiet ?? "";
      if (tab.open) part.button.setAttribute("aria-current", "page");
      else part.button.removeAttribute("aria-current");
      part.button.title = tab.title;
      part.button.setAttribute("aria-label", tab.title.replace("\n", ". "));
    }
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "homeOpen", "switchingRoot", "sheet", "status", "deleteSet", "reviewError", "phase", "setDeletion", "current")) render(state);
    if (state.palette.scheme !== prev.palette.scheme) renderTheme(state);
  });
  render(store.get());
  renderTheme(store.get());
}

/**
 * The sheets on a phone, which has no rail. Home is a compact house
 * beside the two numbered sheets. The set carries its sign and sum.
 */
export function mountSheetSwitch(root: HTMLElement, store: Store<AppState>, controller: Controller, mac: boolean): void {
  const parts = SHEETS.map(({ sheet, label }) => {
    const sign = el("span", { class: "rail-sign", attrs: { "aria-hidden": "true" } });
    const sum = el("span", { class: "sheet-switch-sum" });
    const button = el("button", { class: "mode-option", attrs: { type: "button", "data-sheet": sheet, "aria-pressed": "false" } }, sign, el("span", { text: label }), sum);
    button.addEventListener("click", () => controller.showSheet(sheet));
    return { button, sign, sum };
  });
  const home = el("button", {
    class: "mode-option", title: "Home", attrs: { type: "button", "data-sheet": "home", "aria-label": "Home" },
  }, icon("home"));
  home.addEventListener("click", () => controller.showHome());
  root.replaceChildren(home, ...parts.map((p) => p.button));
  const render = (state: AppState) => {
    for (const [i, tab] of railModel(state, mac).entries()) {
      const part = parts[i]!;
      part.button.setAttribute("aria-pressed", String(tab.open));
      part.button.classList.toggle("is-quiet", tab.quiet !== null && !tab.open);
      part.sign.hidden = !tab.sign;
      // Tab I has the size of the tree, which the head shows already: only the set has a sum here.
      setText(part.sum, tab.sheet === "set" ? tab.sum : "");
      part.sum.hidden = part.sum.textContent === "";
      part.button.title = tab.title;
    }
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "homeOpen", "sheet", "status", "deleteSet", "reviewError", "phase", "setDeletion")) render(state);
  });
  render(store.get());
}
