import { canReview } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { safeText } from "../format/names.ts";
import { nativePath } from "../model/platform.ts";
import { staleSetMap } from "../model/setsheet.ts";
import { canDeleteSet, displayedScan, hostName, isScanning, removalPending, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";
import { shortcutKey } from "./layoutkey.ts";
import { cutNames, cutSpan, keepNamesCut } from "./midcut.ts";
import { setListModel, setListReferences, type SetListGroup, type SetListModel, type SetListRow, type SetSort } from "./setlistmodel.ts";
import { causeLine, type DeleteOutcome } from "./setmodel.ts";
import { placeSign } from "./setsign.ts";

/** The note in two lines: the state, then what to do; a server option never breaks at its hyphens. */
function noteParts(text: string): (string | HTMLElement)[] {
  const cut = text.indexOf(". ");
  const head = cut < 0 ? text : text.slice(0, cut + 1);
  const rest = cut < 0 ? "" : text.slice(cut + 2);
  return [
    el("span", { class: "set-list-note-head", text: head }),
    ...(rest ? [el("span", { class: "set-list-note-rest" }, ...rest.split(/(--[a-z-]+)/).map((part) => (part.startsWith("--") ? el("span", { class: "nowrap", text: part }) : part)))] : []),
  ];
}

const HEADS: { sort: SetSort | null; text: string; cls: string }[] = [
  { sort: "place", text: "Item", cls: "is-place" },
  { sort: "reason", text: "Kind", cls: "is-reason" },
  { sort: "size", text: "Size", cls: "is-size" },
  { sort: null, text: "Map", cls: "is-ref" },
];

type KeptRow = SetListRow["kept"][number];

// A refreshed list can retain almost every entry. Only compare the text and actions
// that own DOM. Map references, selection and button state are updated independently.
function sameRow(a: SetListRow, b: SetListRow): boolean {
  const sameItem = (x: SetListRow | KeptRow, y: SetListRow | KeptRow) =>
    x.entry === y.entry && x.id === y.id && x.path === y.path && x.folder === y.folder &&
    x.name === y.name && x.size === y.size && x.gone === y.gone;
  return sameItem(a, b) && a.pausedId === b.pausedId && a.reason === b.reason && a.left === b.left && a.work === b.work &&
    a.warnings.length === b.warnings.length && a.warnings.every((w, i) => w === b.warnings[i]) &&
    a.kept.length === b.kept.length && a.kept.every((k, i) => {
      const other = b.kept[i]!;
      return sameItem(k, other) && k.warning === other.warning && k.paused === other.paused;
    });
}

/** Leave unchanged rows attached so keyboard focus, scroll and pointer targets survive. */
function updateList(list: HTMLOListElement, nodes: HTMLElement[]): void {
  const added = nodes.filter((node) => !node.parentNode);
  if (added.length === nodes.length) {
    list.replaceChildren(...nodes);
    cutNames(list);
    return;
  }
  const retained = new Set<Element>(nodes);
  for (const old of [...list.children]) if (!retained.has(old)) old.remove();
  let next = list.firstElementChild;
  for (const node of nodes) {
    if (node === next) next = next.nextElementSibling;
    else list.insertBefore(node, next);
  }
  if (added.length) cutNames(added);
}

/**
 * The right column of sheet II: the list of the set with sortable heads, the
 * warnings above it, and a foot with Clear and either Delete or Undo. The page does not ask itself before a delete: the server asks in
 * one system dialog.
 */
export function mountSetList(root: HTMLElement, store: Store<AppState>, controller: Controller): void {
  let sort: SetSort = "place";
  const heads = el("div", { class: "set-list-heads", attrs: { role: "row" } });
  const headButtons = HEADS.map((h) => {
    const b = el("button", { class: `set-list-head ${h.cls}`, text: h.text, attrs: { type: "button", role: "columnheader" } });
    if (h.sort) {
      b.addEventListener("click", () => {
        if (sort === h.sort) return;
        sort = h.sort!;
        render(store.get());
      });
    } else b.disabled = true;
    return b;
  });
  heads.append(...headButtons);
  const note = el("p", { class: "set-list-note", attrs: { role: "status", hidden: "" } });
  const warnings = el("div", { class: "set-list-warnings", attrs: { role: "status" } });
  const list = el("ol", { class: "set-list", attrs: { "aria-label": "Marked items" } });
  const outcome = el("div", { class: "set-list-outcome", attrs: { role: "status", "aria-live": "polite", hidden: "" } });
  const scroller = el("div", { class: "set-list-body" }, outcome, note, warnings, list);
  const phase = el("div", { class: "set-list-phase", attrs: { role: "status", "aria-live": "polite" } });
  const clear = el("button", { class: "button is-quiet is-text set-list-clear", text: "Unmark all", attrs: { type: "button" } });
  const removeLabel = el("span", { class: "label" });
  const remove = el("button", { class: "button is-text set-list-delete", attrs: { type: "button" } }, icon("delete"), removeLabel);
  const undo = el("button", { class: "button is-text set-list-undo", text: "Undo last change", attrs: { type: "button" } });
  const foot = el("footer", { class: "set-list-foot" }, clear);
  const machine = el("bdi");
  const folder = el("bdi", { attrs: { dir: "ltr" } });
  const target = el("div", { class: "set-source" }, icon(store.get().tree ? "host" : "drive"), machine, folder);
  const box = el("div", { class: "set-list-box" }, target, heads, scroller, phase, foot);
  root.replaceChildren(box);
  keepNamesCut(list);
  keepNamesCut(target, false);

  clear.addEventListener("click", () => void controller.set.clear());
  undo.addEventListener("click", () => void controller.set.undo());
  remove.addEventListener("click", () => void controller.set.deleteAll());

  let shown = store.get().deleteSet;
  let source = store.get().status;
  let hovered: { line: HTMLElement; id: number } | null = null;
  const byId = new Map<number, HTMLElement>();

  const ready = (s: AppState) => shown?.scanId != null && s.deleteSet === shown &&
    s.phase === "ready" && s.sheet === "set" && s.status?.scanId === shown.scanId &&
    (!s.current || displayedScan(s) === shown.scanId);
  const current = (control: HTMLElement) => list.contains(control) && ready(store.get());

  const itemLine = (item: SetListRow | KeptRow, state: AppState, cell?: HTMLElement) => {
    const excluded = !("reason" in item);
    const { path, entry } = item;
    const id = excluded ? item.id : item.pausedId ?? item.id;
    const native = nativePath(path, state.status);
    const display = safeText(native);
    const destination = excluded ? "Show excluded item on Disk" : "Show on Disk";
    const jumpTitle = id === null ? `Not in the last scan · ${display}` : `${destination} · ${display}`;
    const jump = el(
      "button",
      { class: "set-list-place set-list-open", title: jumpTitle, attrs: { type: "button", "aria-label": jumpTitle, "aria-keyshortcuts": "C" } },
      excluded && el("span", { class: "set-list-label", text: "excluded" }),
      cutSpan("span", "set-list-folder", item.folder),
      cutSpan("span", "set-list-name", item.name),
      !excluded && el("span", { class: "set-list-leader" }),
    );
    jump.dataset.control = "show-" + entry;
    const label = excluded ? `Include ${display} in To delete again` : `Unmark ${display}`;
    const edit = el("button", {
      class: "set-list-remove", text: excluded ? "Include" : "Unmark", title: label,
      attrs: { type: "button", "aria-label": label },
    });
    edit.dataset.control = "edit-" + entry;
    edit.addEventListener("click", (event) => {
      event.stopPropagation();
      if (!current(edit) || edit.disabled || !shown) return;
      if (excluded) void controller.set.unkeepEntry(entry, shown.revision);
      else void controller.set.removeEntries([entry], shown.revision);
    });
    const kind = excluded ? "set-list-kept" : "set-list-main";
    const line: HTMLElement = el(
      excluded ? "li" : "span",
      { class: kind + (item.gone ? " is-gone" : "") },
      placeSign(state, path),
      jump,
      !excluded && el("span", { class: "set-list-reason", text: item.reason }),
      el("span", { class: "set-list-size", text: item.size }),
      el("span", { class: "set-list-ref" },
        cell,
        (excluded || !item.work) && edit,
      ),
      excluded && item.warning ? el("p", { class: "set-list-warning", text: item.warning }) : null,
    );
    // The parent and its exclusions have separate hit areas, even when a child is unavailable.
    line.addEventListener("click", (event) => {
      event.stopPropagation();
      if (id !== null && current(jump)) void controller.goToPlace(id, path);
    });
    if (id !== null) {
      line.addEventListener("mouseenter", () => {
        if (!current(jump)) return;
        hovered = { line, id };
        controller.hoverList(id, true);
      });
      line.addEventListener("mouseleave", () => {
        if (hovered?.line !== line) return;
        hovered = null;
        const { hover } = store.get();
        if (!hover || (hover.source === "list" && hover.row && hover.id === id)) controller.clearHover();
      });
    }
    line.addEventListener("keydown", (event) => {
      if (event.key === "Enter" || event.key === " ") {
        event.stopPropagation();
        if (event.repeat) event.preventDefault();
        return;
      }
      const key = shortcutKey(event);
      const copy = key === "c" && !event.altKey && !event.shiftKey && !window.getSelection()?.toString();
      const mark = key === "m" && !event.altKey && !event.shiftKey && !event.ctrlKey && !event.metaKey;
      if (!copy && !mark && event.key !== "Backspace" && event.key !== "Delete") return;
      event.stopPropagation();
      event.preventDefault();
      if (event.repeat || id === null || !current(jump)) return;
      if (copy) void controller.copyText(native, "Path copied.");
      if (mark && !edit.disabled) edit.click();
    });
    return { line, jump, edit, id, paused: excluded && item.paused };
  };

  const makeRow = (row: SetListRow, state: AppState) => {
    const cell = el("span", { class: "set-list-cell", text: row.work ?? row.ref });
    const main = itemLine(row, state, cell);
    const kept = row.kept.map((k) => itemLine(k, state));
    const element = el(
      "li",
      { class: `set-list-row${row.left ? " is-left" : ""}` },
      main.line,
      row.left ? el("p", { class: "set-list-left", text: row.left }) : null,
      ...row.warnings.map((w) => el("p", { class: "set-list-warning", text: w })),
      kept.length ? el("ul", { class: "set-list-kepts" }, ...kept.map((k) => k.line)) : null,
    );
    return { row, element, cell, lines: [main, ...kept] };
  };

  const makeHead = (group: SetListGroup) => {
    const label = `Unmark ${group.count} in ${group.head}`;
    const drop = el("button", { class: "set-list-remove", text: "Unmark", title: label, attrs: { type: "button", "aria-label": label } });
    drop.dataset.control = "group-" + group.rows[0]!.entry;
    const entries = group.rows.map((r) => r.entry);
    drop.addEventListener("click", () => {
      if (current(drop) && !drop.disabled && shown) void controller.set.removeEntries(entries, shown.revision);
    });
    drop.addEventListener("keydown", (event) => {
      if (["m", "c", "Backspace", "Delete"].includes(shortcutKey(event))) event.stopPropagation();
    });
    const element = el(
      "li",
      { class: "set-list-group" },
      el("span", { class: "set-list-place" }, cutSpan("span", "set-list-group-name", group.head!), el("span", { class: "set-list-count", text: group.count })),
      el("span", { class: "set-list-size", text: group.size }),
      el("span", { class: "set-list-ref" }, drop),
    );
    return { element, drop, entries, head: group.head, size: group.size };
  };

  const rows = new Map<number, ReturnType<typeof makeRow>>();
  const groups = new Map<number, ReturnType<typeof makeHead>>();

  // Keep the entire list in tab order. On a zoom only nearby grid cells need
  // painting. A row approaching the viewport always reads the latest camera.
  const nearby = new Set<number>();
  const updateReferences = (state: AppState) => {
    const reference = setListReferences(state);
    for (const entry of nearby) {
      const mounted = rows.get(entry);
      if (mounted && !mounted.row.work) setText(mounted.cell, reference(mounted.row.id, mounted.row.segments));
    }
  };
  const observer = typeof IntersectionObserver === "undefined" ? null : new IntersectionObserver((changes) => {
    let entered = false;
    for (const { target, isIntersecting } of changes) {
      const entry = Number((target as HTMLElement).dataset.entry);
      if (rows.get(entry)?.element !== target) continue;
      if (isIntersecting) {
        nearby.add(entry);
        entered = true;
      } else nearby.delete(entry);
    }
    const state = store.get();
    if (entered && state.sheet === "set" && state.deleteSet === shown) updateReferences(state);
  }, { root: scroller, rootMargin: "200px 0px" });

  const renderRows = (model: SetListModel, state: AppState) => {
    if (shown?.scanId !== state.deleteSet?.scanId ||
        source?.system !== state.status?.system || source?.rootPath !== state.status?.rootPath) {
      observer?.disconnect();
      nearby.clear();
      rows.clear();
      groups.clear();
    }
    shown = state.deleteSet;
    source = state.status;
    const canJump = ready(state);
    const canEdit = canJump && model.canEdit;
    const entries = new Set<number>();
    const heads = new Set<number>();
    const nodes: HTMLElement[] = [];
    byId.clear();
    for (const group of model.groups) {
      if (group.head !== null) {
        const key = group.rows[0]!.entry;
        heads.add(key);
        let head = groups.get(key);
        if (!head || head.head !== group.head || head.size !== group.size ||
            head.entries.length !== group.rows.length || head.entries.some((e, i) => e !== group.rows[i]!.entry)) {
          head = makeHead(group);
          groups.set(key, head);
        }
        head.drop.disabled = !canEdit;
        nodes.push(head.element);
      }
      for (const row of group.rows) {
        entries.add(row.entry);
        let mounted = rows.get(row.entry);
        if (!mounted || !sameRow(mounted.row, row)) {
          if (mounted) observer?.unobserve(mounted.element);
          mounted = makeRow(row, state);
          rows.set(row.entry, mounted);
          mounted.element.dataset.entry = String(row.entry);
          nearby.add(row.entry);
          observer?.observe(mounted.element);
        } else if (nearby.has(row.entry)) {
          setText(mounted.cell, row.work ?? row.ref);
        }
        for (const { id, line, jump, edit, paused } of mounted.lines) {
          if (id !== null) byId.set(id, line);
          line.classList.toggle("is-selected", id !== null && id === state.selection);
          jump.disabled = id === null || !canJump;
          edit.disabled = !canEdit || !!paused;
        }
        nodes.push(mounted.element);
      }
    }
    for (const [entry, mounted] of rows) if (!entries.has(entry)) {
      observer?.unobserve(mounted.element);
      nearby.delete(entry);
      rows.delete(entry);
    }
    for (const key of groups.keys()) if (!heads.has(key)) groups.delete(key);
    updateList(list, nodes);
  };

  const render = (state: AppState) => {
    root.hidden = state.sheet !== "set";
    if (state.sheet !== "set") return;
    box.inert = !!state.current && displayedScan(state) === null;
    const model = setListModel(state, sort);
    const host = hostName(state);
    target.hidden = !host && !state.hosts.length;
    if (!target.hidden) {
      const name = safeText(host ?? "This computer");
      const path = safeText(nativePath(state.status?.rootPath ?? "", state.status));
      if (machine.dataset.cut !== name || folder.dataset.cut !== path) {
        machine.dataset.cut = name;
        folder.dataset.cut = path;
        target.title = [name, path].join(" · ");
        cutNames(target, false);
      }
    }
    box.classList.toggle("is-off", model.off || model.empty);
    const words = model.note;
    note.hidden = words === null;
    if (words !== null && note.dataset.text !== words) {
      note.dataset.text = words;
      note.replaceChildren(...noteParts(words));
    }
    for (const [i, h] of HEADS.entries()) {
      const b = headButtons[i]!;
      b.setAttribute("aria-sort", h.sort === sort ? (sort === "place" || sort === "reason" ? "ascending" : "descending") : "none");
      b.classList.toggle("is-sorted", h.sort === sort);
    }
    warnings.hidden = model.warnings.length === 0;
    warnings.replaceChildren(...model.warnings.map((text) => el("p", { class: "set-list-warning", text })));
    const active = document.activeElement;
    const focus = active instanceof HTMLElement && list.contains(active) ? active.dataset.control : null;
    renderRows(model, state);
    if (focus && document.activeElement !== active) {
      const next = Array.from(list.querySelectorAll<HTMLButtonElement>("button")).find((b) => !b.disabled && b.dataset.control === focus);
      (next ?? headButtons[0])?.focus({ preventScroll: true });
    }
    if (hovered && !list.contains(hovered.line)) {
      const { id } = hovered;
      hovered = null;
      if (state.hover?.source === "list" && state.hover.row && state.hover.id === id) controller.clearHover();
    }
    renderOutcome(model.outcome, state.setDeletion, isScanning(state));
    phase.hidden = model.phase === null;
    if (model.phase) {
      phase.classList.toggle("is-error", model.phase.tone === "error");
      setText(phase, model.phase.text);
    }
    setText(removeLabel, model.deleteText);
    remove.setAttribute("aria-label", target.hidden ? model.deleteText : model.deleteText + " · " + target.title);
    clear.disabled = !model.canEdit || model.empty;
    const action = state.status?.deleteEnabled ? remove : undo;
    if (foot.lastElementChild !== action) foot.replaceChildren(clear, action);
    undo.disabled = !model.canEdit;
    remove.disabled = !model.canDelete;
    foot.hidden = model.off || model.empty;
  };

  /** The result block: the sum, what is left, why (with examples on demand), what comes next. */
  // Drawn again only for another result, so an open list of examples stays open.
  let shownFor: unknown = undefined;
  let shownScanning = false;
  const renderOutcome = (o: DeleteOutcome | null, of: AppState["setDeletion"], scanning: boolean) => {
    outcome.hidden = o === null;
    if (of === shownFor && scanning === shownScanning) return;
    shownFor = of;
    shownScanning = scanning;
    if (!o) return outcome.replaceChildren();
    outcome.classList.toggle("is-error", o.tone === "error");
    const causes = o.causes.map((c) =>
      el(
        "div",
        { class: "set-list-cause" },
        el("p", { text: causeLine(c, o.sampled, o.errors, o.causes.length === 1) }),
        c.examples.length > 0
          ? el("details", { class: "set-list-examples" }, el("summary", { text: c.examples.length === 1 ? "Example" : `${c.examples.length} examples` }), el("ul", {}, ...c.examples.map((path) => el("li", { text: path }))))
          : null,
      ),
    );
    outcome.replaceChildren(
      el("p", { class: "set-list-outcome-head", text: o.head }),
      ...(o.part ? [el("p", { text: o.part })] : []),
      ...o.counts.map((text) => el("p", { class: "set-list-outcome-count", text })),
      ...(causes.length > 1 ? [el("p", { text: "Why:" })] : []),
      ...causes,
      ...(o.todo ? [el("p", { class: "set-list-outcome-note", text: o.todo })] : []),
      ...o.notes.map((text) => el("p", { class: "set-list-outcome-note", text })),
      ...(o.examples.length > 0
        ? [el("details", { class: "set-list-examples" }, el("summary", { text: "Examples" }), el("ul", {}, ...o.examples.map((line) => el("li", { text: line }))))]
        : []),
    );
  };

  store.subscribe((state, prev) => {
    if (state.sheet !== "set") {
      if (prev.sheet === "set") {
        root.hidden = true;
        hovered = null;
      }
      return;
    }
    if (
      changed(state, prev, "sheet", "phase", "deleteSet", "reviewError", "setDeletion", "current", "hosts") ||
      removalPending(state) !== removalPending(prev) || displayedScan(state) !== displayedScan(prev) ||
      state.status?.state !== prev.status?.state || state.status?.scanId !== prev.status?.scanId ||
      state.status?.rootPath !== prev.status?.rootPath || state.status?.system !== prev.status?.system ||
      (!state.deleteSet && state.status?.set?.places !== prev.status?.set?.places) ||
      canReview(state.status) !== canReview(prev.status) || state.status?.deleteEnabled !== prev.status?.deleteEnabled
    ) return render(state);
    if (state.selection !== prev.selection) {
      if (prev.selection !== null) byId.get(prev.selection)?.classList.remove("is-selected");
      if (state.selection !== null) byId.get(state.selection)?.classList.add("is-selected");
    }
    if (changed(state, prev, "layout", "camera", "zoomNames", "viewport") || staleSetMap(state) !== staleSetMap(prev))
      updateReferences(state);
    if (canDeleteSet(state) !== canDeleteSet(prev)) remove.disabled = !canDeleteSet(state);
  });
  render(store.get());
}
