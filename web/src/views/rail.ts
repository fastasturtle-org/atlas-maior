import { canReview } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { formatFigure, plural } from "../format/format.ts";
import { canSwitchSource } from "../model/hosts.ts";
import { mapSources, sourceLabel, type MapSource } from "../model/sources.ts";
import { hasPausedMarks } from "../model/setstate.ts";
import { canOpenHosts, hasTree, type AppState, type Sheet } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import type { Scheme } from "../theme/inputs.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";
import { ariaShortcut, shortcutLabel, type Action } from "./keys.ts";
import { cutNames } from "./midcut.ts";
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
  if (status.scanning?.mount && status.set) {
    return { sum: "paused", sign: status.set.places > 0, quiet: null, about: reviewUnavailable(status) };
  }
  if (!canReview(status)) return { sum: "off", sign: false, quiet: "off", about: reviewUnavailable(status) };
  if (state.setDeletion?.phase === "removing") return { sum: "deleting", sign: true, quiet: null, about: "The marked items are being deleted." };
  if (state.reviewError) return { sum: "error", sign: false, quiet: null, about: state.reviewError };
  const outcome = deleteOutcome(state.setDeletion, status.rootPath, status.state === "scanning");
  if (outcome) return { sum: outcome.sum, sign: outcome.left.size > 0, quiet: null, about: outcomeText(outcome) };
  const set = state.deleteSet;
  if ((set ? set.places : status.set?.places) === 0) return { sum: "", sign: false, quiet: "empty", about: "Nothing is marked to delete." };
  if (!set) return { sum: "", sign: false, quiet: null, about: "" };
  if (!set.present && hasPausedMarks(set)) {
    return { sum: "paused", sign: false, quiet: null, about: "Review paused marks in To delete." };
  }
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

function sourceGroup(source: MapSource, active: boolean, controller: Controller, mac: boolean) {
  const local = source.tree === null;
  const name = el("bdi", { class: "source-name" });
  const root = el("bdi", { class: "source-root", attrs: { dir: "ltr" } });
  const label = el("button", { class: "source-label", attrs: { type: "button" } },
    icon(local ? "drive" : "host"), el("span", { class: "source-kind", text: local ? "Local" : "SSH" }), name, root);
  label.addEventListener("click", () => controller.hosts.showSheet(source.tree, "disk"));
  const header = el("div", { class: "source-heading" }, label);
  const close = el("button", { class: "source-close", attrs: { type: "button" } }, icon("close"));
  if (!local && active) {
    close.addEventListener("click", () => void controller.hosts.close());
    header.append(close);
  }
  const tabs = SHEETS.map(({ sheet, action, no, name, label }) => {
    const sign = el("span", { class: "rail-sign", attrs: { "aria-hidden": "true", hidden: "" } });
    const sum = el("span", { class: "rail-sum" });
    const button = el("button", { class: "rail-tab", attrs: { type: "button", "data-source-sheet": sheet } },
      el("span", { class: "rail-no" }, sign, el("span", { text: no })),
      el("span", { class: "rail-name" }, ...name.map((word) => el("span", { text: word }))), sum);
    if (active) {
      button.dataset.sheet = sheet;
      button.setAttribute("aria-keyshortcuts", ariaShortcut(action, mac));
    }
    button.addEventListener("click", () => {
      if (active) controller.showSheet(sheet);
      else controller.hosts.showSheet(source.tree, sheet);
    });
    return { button, sign, sum, sheet, label };
  });
  const group = el("section", {
    class: "rail-source",
    attrs: { "data-source": source.tree ?? "local", role: "group" },
  }, header, ...tabs.map((tab) => tab.button));
  group.classList.toggle("is-current", active);

  function render(state: AppState, source: MapSource, multiple: boolean) {
    const title = sourceLabel(source);
    header.hidden = !multiple;
    label.title = `Show map · ${title}`;
    label.setAttribute("aria-label", label.title);
    root.hidden = !source.root;
    if (name.dataset.cut !== source.name || root.dataset.cut !== source.root) {
      name.dataset.cut = source.name;
      root.dataset.cut = source.root;
      cutNames(header, false);
    }
    group.setAttribute("aria-label", title);
    const available = canSwitchSource(state);
    label.disabled = active ? state.switchingRoot : !available;
    close.hidden = source.state === "gone";
    close.disabled = !available;
    close.title = "Close " + title;
    close.setAttribute("aria-label", close.title);
    const model = active ? railModel(state, mac) : null;
    for (const [i, part] of tabs.entries()) {
      const current = model?.[i];
      const { button, sheet } = part;
      const open = !!current?.open;
      const connecting = source.state !== "ready";
      const wait = source.state === "failed" ? "Offline" : source.state === "gone" ? "Closed" : "…";
      setText(part.sum, sheet === "disk" && connecting ? wait : current?.sum ?? "");
      part.sign.hidden = !current?.sign;
      button.disabled = active ? state.switchingRoot : !available;
      button.hidden = sheet === "set" && !open && (active ? !hasTree(state) : connecting);
      button.classList.toggle("is-open", open);
      button.classList.toggle("is-quiet", !!current?.quiet && !open);
      button.dataset.quiet = current?.quiet ?? "";
      if (open) button.setAttribute("aria-current", "page");
      else button.removeAttribute("aria-current");
      button.title = [multiple ? title : "", current?.title ?? part.label].filter(Boolean).join(" · ");
      button.setAttribute("aria-label", button.title.replace("\n", ". "));
    }
  }
  return { group, render };
}

function navigationChanged(state: AppState, prev: AppState): boolean {
  return changed(state, prev, "tree", "remote", "localRoot", "hosts", "homeOpen", "switchingRoot",
    "sheet", "status", "deleteSet", "reviewError", "phase", "setDeletion", "current") ||
    canSwitchSource(state) !== canSwitchSource(prev);
}

/** Keep the compact rail for a single scan. With SSH, each source has its own pair of sheets. */
export function mountRail(root: HTMLElement, store: Store<AppState>, controller: Controller, toggleTheme: () => void, mac: boolean): void {
  const home = el("button", {
    class: "rail-tab rail-home", title: `Home (${shortcutLabel("home", mac)})`,
    attrs: { type: "button", "data-sheet": "home", "aria-keyshortcuts": ariaShortcut("home", mac) },
  }, icon("home"), el("span", { class: "rail-name", text: "Home" }));
  home.addEventListener("click", () => controller.showHome());
  const connect = el("button", {
    class: "rail-connect", title: "Open SSH host…",
    attrs: { type: "button", "aria-label": "Open SSH host…" },
  }, icon("host"), el("span", { text: "SSH" }));
  connect.addEventListener("click", () => controller.hosts.openDialog());
  const tabs = el("div", { class: "rail-tabs" });
  let groups: ReturnType<typeof sourceGroup>[] = [];
  let previousKeys = "";
  const revealSource = () => {
    if (groups.length < 2 || !tabs.clientHeight) return;
    // Keep a keyboard user's destination in view, even on a different source.
    const focused = tabs.querySelector<HTMLElement>(":focus-visible");
    const group = focused?.closest<HTMLElement>(".rail-source") ?? focused ?? tabs.querySelector<HTMLElement>(".is-current");
    if (!group) return;
    const target = group.offsetHeight <= tabs.clientHeight ? group : focused ?? group.querySelector("[aria-current]");
    target?.scrollIntoView({ block: "nearest" });
  };
  // A connection can gain a review tab after loading. The rail itself can also
  // shrink or reappear after phone mode. Ordinary status polls must not scroll it.
  const sizes = typeof ResizeObserver === "undefined" ? null : new ResizeObserver(() => {
    cutNames(tabs, false);
    revealSource();
  });
  const signs = (["sun", "moon"] as const).map((name) => el("span", { class: "theme-sign", attrs: { "data-sign": name } }, icon(name)));
  const theme = el(
    "button",
    { class: "rail-theme", attrs: { id: "theme", type: "button", role: "switch", "aria-label": "Night theme", "aria-keyshortcuts": ariaShortcut("theme", mac) } },
    ...signs,
  );
  theme.addEventListener("click", toggleTheme);
  root.replaceChildren(home, tabs, theme);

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
    const sources = mapSources(state);
    const multiple = sources.length > 1;
    root.closest<HTMLElement>(".app")?.classList.toggle("has-sources", multiple);
    const keys = JSON.stringify([state.tree, ...sources.map((s) => s.tree)]);
    const rebuild = keys !== previousKeys;
    if (rebuild) {
      previousKeys = keys;
      groups = sources.map((source) => sourceGroup(source, source.tree === state.tree, controller, mac));
      tabs.replaceChildren(...groups.map((g) => g.group), connect);
      sizes?.disconnect();
      if (multiple) {
        sizes?.observe(tabs);
        for (const { group } of groups) sizes?.observe(group);
      }
    }
    connect.hidden = !canOpenHosts(state) || state.hosts.length >= 4;
    connect.disabled = !canSwitchSource(state);
    for (const [i, source] of sources.entries()) groups[i]!.render(state, source, multiple);
    if (rebuild) revealSource();
  };
  store.subscribe((state, prev) => {
    if (navigationChanged(state, prev)) render(state);
    if (changed(state, prev, "sheet", "homeOpen")) revealSource();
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
  const select = el("select", { class: "source-select", attrs: { "aria-label": "Map source" } });
  select.addEventListener("change", () => {
    const source = mapSources(store.get()).find((s) => (s.tree ?? "local") === select.value);
    if (source && source.tree !== store.get().tree) controller.hosts.showSheet(source.tree, store.get().sheet);
  });
  root.replaceChildren(home, select, ...parts.map((p) => p.button));
  let previous = "";
  const render = (state: AppState) => {
    const sources = mapSources(state);
    const options = sources.map((s) => ({ id: s.tree ?? "local", text: sourceLabel(s) }));
    const key = JSON.stringify(options);
    if (key !== previous) {
      previous = key;
      select.replaceChildren(...options.map(({ id, text }) => el("option", { attrs: { value: id }, text })));
    }
    select.hidden = sources.length < 2;
    select.disabled = !canSwitchSource(state);
    select.value = state.tree ?? "local";
    select.title = select.selectedOptions[0]?.text ?? "";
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
    if (navigationChanged(state, prev)) render(state);
  });
  render(store.get());
}
