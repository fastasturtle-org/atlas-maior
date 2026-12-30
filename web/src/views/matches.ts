import type { RuleGroup, RulePlace, RuleRow } from "../api/rules.ts";
import type { Controller } from "../app/controller.ts";
import { formatFigure, plural } from "../format/format.ts";
import { displayName, safeText } from "../format/names.ts";
import { nativePath, scannerSystem } from "../model/platform.ts";
import { belowRoot, recognizedGroups } from "../model/rules.ts";
import type { AppState, MatchSection } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el } from "./dom.ts";
import { icon } from "./icons.ts";
import { createModal } from "./modal.ts";

/** This catalogue explains the map. Only opening a row changes the selection. */
export function mountMatches(root: HTMLElement, store: Store<AppState>, controller: Controller): void {
  const close = el("button", { class: "icon-button review-close", attrs: { type: "button", "aria-label": "Close" } }, icon("close"));
  const heading = el("h2", { class: "review-title", text: "Recognized items", attrs: { id: "matches-title" } });
  const scope = el("p", { class: "review-summary match-scope" });
  const body = el("div", { class: "match-body" });
  const reload = el("button", { class: "button is-quiet", text: "Reload rules", attrs: { type: "button" } });
  const manage = el("button", { class: "button is-quiet", text: "Manage rules", attrs: { type: "button", "aria-pressed": "false" } });
  const box = el("section", { class: "review matches", attrs: { role: "dialog", "aria-modal": "true", "aria-labelledby": heading.id, tabindex: "-1" } },
    el("header", { class: "review-head" }, heading, close), scope, body, el("footer", { class: "review-actions" }, reload, manage));
  root.replaceChildren(box);
  const modal = createModal(root, box, () => document.querySelector(".map-surface"));
  let settings = false;
  const dismiss = () => controller.rules.closeMatches();
  close.addEventListener("click", dismiss);
  root.addEventListener("click", (event) => { if (event.target === root) dismiss(); });
  reload.addEventListener("click", () => void controller.rules.reload());

  const row = (item: RulePlace, folder: string) => {
    const status = store.get().status;
    const system = scannerSystem(status, item.path);
    // The scope already shows the full path. Show the real name in the row
    // even when the folder itself was recognized.
    const path = displayName(belowRoot(item.path, folder), item.path === folder);
    const at = path.endsWith("/") ? 0 : path.lastIndexOf("/") + 1;
    const suffix = item.isDir && !path.endsWith("/") ? "/" : "";
    const label = item.entity?.name ?? item.rule.title;
    const go = el("button", {
      class: "match-go", title: safeText(nativePath(item.path, status)), attrs: { type: "button", "data-key": `item-${item.id}` },
    },
      el("span", { class: "match-path" },
        el("span", { class: "match-parent", text: nativePath(path.slice(0, at), { system }) }),
        el("bdi", { text: nativePath(path.slice(at) + suffix, { system }) })),
      el("span", { class: "match-size", text: formatFigure(item.allocated) }),
      el("span", { class: "match-reason", text: safeText(label), title: item.rule.explain }),
    );
    go.addEventListener("click", () => void controller.rules.goTo(item));
    return el("li", {}, go);
  };

  const changing = new Map<string, boolean>();
  const toggle = (rule: RuleRow) => {
    const check = el("input", { attrs: { type: "checkbox", "data-key": `rule-${rule.id}` } });
    check.checked = changing.get(rule.id) ?? !rule.off;
    // A native disabled control drops keyboard focus before the refreshed row can reclaim it.
    if (changing.has(rule.id)) check.setAttribute("aria-disabled", "true");
    check.addEventListener("click", (e) => {
      if (changing.has(rule.id)) e.preventDefault();
    });
    check.addEventListener("change", async () => {
      changing.set(rule.id, check.checked);
      check.setAttribute("aria-disabled", "true");
      try {
        await controller.rules.setOff(rule.id, !check.checked);
      } finally {
        changing.delete(rule.id);
        if (settings) render(store.get());
      }
    });
    return el("li", {}, el("label", { class: "match-toggle" }, check, el("span", {},
      el("b", { text: safeText(rule.title) }), el("span", { class: "match-reason", text: rule.explain }))));
  };

  const groupSection = (group: RuleGroup, section: MatchSection | undefined, folder: string) => {
    const header = el("h3", { class: "match-heading" },
      el("span", { text: safeText(group.title) }),
      el("span", { text: settings ? safeText(group.file) : plural(group.places, "item", "items") }));
    const list = el("ul", { class: "match-list" });
    if (settings) list.append(...group.rules.map(toggle));
    else list.append(...(section?.items ?? []).map((p) => row(p, folder)));
    const part = el("section", { class: "match-group" }, header, list);
    if (!settings && section && section.total > section.items.length) {
      const more = el("button", { class: "link-button match-more", text: section.loading ? "Loading…" : "Show more",
        attrs: { type: "button", "data-key": `more-${group.id}` } });
      more.dataset.start = String(section.items.length);
      if (section.loading) more.setAttribute("aria-disabled", "true");
      else more.addEventListener("click", () => void controller.rules.more(group.id));
      part.append(more);
    }
    return part;
  };

  const render = (state: AppState) => {
    const view = state.rules;
    root.hidden = !state.matchesOpen || !view;
    if (root.hidden || !view) return;
    const folder = view.folder?.path ?? "";
    heading.textContent = settings ? "Recognition rules" : "Recognized items";
    manage.textContent = settings ? "Show matches" : "Manage rules";
    manage.setAttribute("aria-pressed", String(settings));
    scope.textContent = settings ? "Choose which descriptions appear on the map." : safeText(nativePath(folder, state.status));
    scope.title = scope.textContent;
    const problems = [...view.errors, ...(view.settingsError ? [view.settingsError] : [])];
    const groups = settings ? view.groups : recognizedGroups(view).filter((g) => g.places > 0);
    const sections = new Map(state.matchSections.map((s) => [s.group, s]));
    const focused = body.contains(document.activeElement) ? (document.activeElement as HTMLElement).dataset : null;
    const active = focused?.key;
    const added = active?.startsWith("more-") ? sections.get(active.slice(5))?.items[Number(focused?.start)] : undefined;
    const top = body.scrollTop;
    body.replaceChildren(...problems.map((e) => el("p", { class: "match-error", attrs: { role: "status" } },
      el("b", { text: safeText(e.line > 0 ? `${e.file}, line ${e.line}` : e.file) }), " · ", safeText(e.message))));
    if (!settings && !view.current) body.append(el("p", { text: "Identifying items…" }));
    else if (!groups.length) body.append(el("p", { text: settings ? "No rules loaded." : "No recognized items in this folder." }));
    else body.append(...groups.map((g) => groupSection(g, sections.get(g.id), folder)));
    body.scrollTop = top;
    if (active) {
      const key = added ? `item-${added.id}` : active;
      const target = Array.from(body.querySelectorAll<HTMLElement>("[data-key]")).find((e) => e.dataset.key === key);
      (target ?? box).focus({ preventScroll: true });
      if (added) target?.scrollIntoView({ block: "nearest" });
    }
  };

  manage.addEventListener("click", () => {
    settings = !settings;
    body.scrollTop = 0;
    render(store.get());
  });
  store.subscribe((state, prev) => {
    if (!changed(state, prev, "matchesOpen", "rules", "matchSections")) return;
    const opened = state.matchesOpen && !prev.matchesOpen;
    if (opened) {
      settings = false;
      body.scrollTop = 0;
      modal.open();
    }
    render(state);
    if (opened) close.focus();
    if (!state.matchesOpen && prev.matchesOpen) modal.close();
  });
  render(store.get());
}
