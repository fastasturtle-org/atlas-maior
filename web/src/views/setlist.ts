import { canReview } from "../api/types.ts";
import type { MemberProgress, SetMember } from "../api/set.ts";
import type { Controller } from "../app/controller.ts";
import { formatCount, formatFigure, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { visibleMap } from "../model/camera.ts";
import { nativePath } from "../model/platform.ts";
import { shortcutKey } from "./layoutkey.ts";
import { ROOT_ID, staleSetMap } from "../model/setsheet.ts";
import { hasPausedMarks } from "../model/setstate.ts";
import { canDeleteSet, displayedScan, hostName, isScanning, removalPending, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";
import { causeLine, changeWarning, deleteOutcome, EMPTY_SET_TEXT, PAUSED_MARKS_TEXT, REVIEW_ONLY_TEXT, reviewPhase, reviewUnavailable, LARGE_BYTES, MANY_FILES, type DeleteOutcome, type ReviewPhase } from "./setmodel.ts";
import { placeSign } from "./setsign.ts";
import { mapReference, NO_REFERENCE, sheetGrid } from "./sheetframe.ts";
import { cutNames, cutSpan, keepNamesCut } from "./midcut.ts";

export type SetSort = "place" | "reason" | "size";

export interface SetListRow {
  entry: number;
  id: number | null;
  /** A paused mark can open its replacement but has no marked block. */
  pausedId?: number;
  /** The absolute path, for the sign. */
  path: string;
  /** Segments below the scan root, for a block represented by its containing folder. */
  segments: string[];
  /** The folders inside the group (quiet) and the name (strong). */
  folder: string;
  name: string;
  reason: string;
  size: string;
  bytes: number;
  /** The grid cell of the block on the map, or of the block that holds a small place; a dash for a gone place. */
  ref: string;
  gone: boolean;
  /** The state of the item while a delete of the marks runs: waiting, deleting, deleted… */
  work: string | null;
  /** After a delete: why the item is still in the list ("left from the last delete: …"). */
  left: string | null;
  warnings: string[];
  kept: { entry: number; id: number | null; path: string; folder: string; name: string; size: string; gone: boolean; warning: string | null; paused?: boolean }[];
}

export interface SetListGroup {
  /** Null for the one list sorted by size. */
  head: string | null;
  count: string;
  size: string;
  bytes: number;
  rows: SetListRow[];
}

export interface SetListModel {
  off: boolean;
  empty: boolean;
  groups: SetListGroup[];
  warnings: string[];
  canEdit: boolean;
  canDelete: boolean;
  /** "Delete 28 items · 7.12 GB…" */
  deleteText: string;
  /** The dialog, the progress, a cancel or a refusal, at the foot; null with a result. */
  phase: ReviewPhase | null;
  /** The result of the last delete, at the top, until the marks change. */
  outcome: DeleteOutcome | null;
}

function below(path: string, root: string): string {
  const prefix = root.endsWith("/") ? root : `${root}/`;
  return root && path.startsWith(prefix) ? path.slice(prefix.length) : path;
}

function parts(path: string): string[] {
  return path.split("/").filter((s) => s.length > 0);
}

/** The folders that all paths share at their start. */
function common(lists: readonly string[][]): string[] {
  if (lists.length === 0) return [];
  const out: string[] = [];
  for (let i = 0; ; i++) {
    const s = lists[0]![i];
    if (s === undefined || lists.some((l) => l[i] !== s)) return out;
    out.push(s);
  }
}

const WORK_WORDS: Record<MemberProgress["state"], string> = {
  waiting: "waiting",
  removing: "deleting",
  removed: "deleted",
  skipped: "skipped",
  failed: "failed",
  not_reached: "not reached",
};

function rowWarnings(m: SetMember): string[] {
  if (m.pausedId !== undefined) return [safeText(m.changed ?? PAUSED_MARKS_TEXT)];
  const gone = m.id === null;
  const out: string[] = [];
  if (gone) return out;
  if (m.ownerReviewed) out.push("Owned by another user or group.");
  if (m.kept.some((k) => k.unsure)) out.push("An excluded item here cannot be checked safely, so this folder is skipped.");
  else if (m.kept.some((k) => k.changed)) out.push("An excluded item changed on disk, so this folder is skipped.");
  else if (m.changed) out.push(changeWarning(m.changed));
  if (m.kept.some((k) => k.id === null)) out.push("An excluded item is not in the last scan: all the rest of this folder will be deleted.");
  if (m.allocated >= LARGE_BYTES) out.push("Over 10 GB.");
  if (m.files >= MANY_FILES) out.push(`Over 100,000 files: ${formatCount(m.files)}.`);
  return out;
}

function references(state: AppState) {
  const layout = state.layout?.rootId === ROOT_ID && !staleSetMap(state) ? visibleMap(state) : null;
  const { viewport } = state;
  const grid = sheetGrid(viewport.width, viewport.height);
  return (id: number | null, segments: string[]) =>
    id === null ? NO_REFERENCE : mapReference(layout, id, viewport, segments, grid);
}

/**
 * The list of the set on sheet II. By place: groups by the folder right under
 * the scan root, with the inner folders all their rows share, largest group
 * first, rows largest first. By kind: groups by the rule title or file kind. By size: one
 * list. Gone places come last in their group.
 */
export function setListModel(state: AppState, sort: SetSort): SetListModel {
  const set = state.deleteSet;
  const root = state.status?.rootPath ?? "";
  const separator = nativePath("/", state.status);
  const folder = (names: string[]) => names.length ? safeText(names.join(separator)) + separator : "";
  const off = state.status !== null && !canReview(state.status);
  const runs = removalPending(state);
  const reference = references(state);
  const work = new Map(runs ? (state.setDeletion?.progress?.members ?? []).map((p) => [p.path, WORK_WORDS[p.state]]) : []);
  const outcome = deleteOutcome(state.setDeletion, root, isScanning(state), state.status);
  const rows = (set?.members ?? []).map((m): SetListRow => {
    const rel = parts(below(m.path, root));
    const paused = m.pausedId !== undefined;
    const gone = m.id === null && !paused;
    return {
      entry: m.entry,
      id: m.id,
      ...(paused ? { pausedId: m.pausedId } : {}),
      path: m.path,
      segments: rel,
      folder: "",
      name: safeText(rel.at(-1) ?? m.path) + (m.isDir ? separator : ""),
      reason: paused ? "Paused" : m.rule && !m.rule.untitled ? safeText(m.rule.title) : m.isDir ? "Folder" : "File",
      size: paused ? "–" : gone ? "gone" : formatFigure(m.allocated),
      bytes: gone ? 0 : m.allocated,
      ref: reference(m.id, rel),
      gone,
      work: work.get(m.path) ?? null,
      left: outcome?.left.get(m.path) ?? null,
      warnings: rowWarnings(m),
      kept: m.kept.map((k) => {
        const kr = parts(below(k.path, m.path));
        const warning = k.unsure || k.changed;
        return {
          entry: k.entry,
          ...(paused ? { paused: true } : {}),
          id: k.id,
          path: k.path,
          folder: folder(kr.slice(0, -1)),
          name: safeText(kr.at(-1) ?? k.path),
          size: k.id === null ? "gone" : formatFigure(k.allocated),
          gone: k.id === null,
          warning: warning ? changeWarning(warning) : null,
        };
      }),
    };
  });
  const bySize = (a: { bytes: number; gone: boolean }, b: { bytes: number; gone: boolean }) => Number(a.gone) - Number(b.gone) || b.bytes - a.bytes;
  const groupOf = (head: string | null, list: typeof rows): SetListGroup => {
    const bytes = list.reduce((sum, r) => sum + r.bytes, 0);
    return { head, count: plural(list.length, "item", "items"), size: formatFigure(bytes), bytes, rows: list.sort(bySize) };
  };
  let groups: SetListGroup[];
  if (sort === "size") {
    for (const r of rows) r.folder = folder(r.segments.slice(0, -1));
    groups = rows.length ? [groupOf(null, rows)] : [];
  } else {
    const by = new Map<string, typeof rows>();
    for (const r of rows) {
      const key = sort === "reason" ? r.reason : r.segments.length > 1 ? r.segments[0]! : "";
      const list = by.get(key);
      if (list) list.push(r);
      else by.set(key, [r]);
    }
    groups = [...by].map(([key, list]) => {
      if (sort === "reason") {
        for (const r of list) r.folder = folder(r.segments.slice(0, -1));
        return groupOf(key, list);
      }
      const shared = common(list.map((r) => r.segments.slice(0, -1)));
      for (const r of list) {
        const inner = r.segments.slice(shared.length, -1);
        r.folder = folder(inner);
      }
      return groupOf(folder(shared.length ? shared : [parts(root).at(-1) ?? ""]), list);
    });
  }
  if (sort !== "size") groups.sort((a, b) => b.bytes - a.bytes || (a.head ?? "").localeCompare(b.head ?? ""));
  const present = set?.present ?? 0;
  const paused = hasPausedMarks(set);
  return {
    off,
    empty: !off && (set?.places ?? 0) === 0,
    groups,
    warnings: [...(paused ? [PAUSED_MARKS_TEXT] : []), ...(set?.warnings ?? []).map(safeText)],
    canEdit: !off && !runs,
    canDelete: canDeleteSet(state),
    deleteText: `Delete ${plural(present, "item", "items")} · ${formatFigure(set?.allocated ?? 0)}…`,
    phase: state.setDeletion && !outcome ? reviewPhase(state.setDeletion, root, hostName(state)) : null,
    outcome,
  };
}

/** Why sheet II has no place to show: delete off, or an empty set; its one home is the column of the list. */
export function setSheetNote(state: Pick<AppState, "sheet" | "phase" | "status" | "deleteSet">): string | null {
  if (state.sheet !== "set" || state.phase !== "ready" || !state.status) return null;
  if (!canReview(state.status)) return reviewUnavailable(state.status);
  const places = state.deleteSet ? state.deleteSet.places : state.status.set?.places;
  if (!state.status.deleteEnabled) return places === 0 ? `${REVIEW_ONLY_TEXT} Press M to mark an item.` : REVIEW_ONLY_TEXT;
  return places === 0 ? EMPTY_SET_TEXT : null;
}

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
  const note = el("p", { class: "set-list-note", attrs: { hidden: "" } });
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
  const box = el("div", { class: "set-list-box" }, heads, scroller, phase, foot);
  root.replaceChildren(box);
  keepNamesCut(list);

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
    const reference = references(state);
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
    box.classList.toggle("is-off", model.off || model.empty);
    const words = setSheetNote(state);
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
      changed(state, prev, "sheet", "phase", "deleteSet", "setDeletion", "current") ||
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
