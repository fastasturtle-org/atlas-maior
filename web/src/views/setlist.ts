import { canReview } from "../api/types.ts";
import type { MemberProgress, SetMember } from "../api/set.ts";
import type { Controller } from "../app/controller.ts";
import { formatCount, formatFigure, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import type { TreemapLayout } from "../model/layout.ts";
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
import { mapReference, NO_REFERENCE } from "./sheetframe.ts";
import { cutNames, cutSpan, keepNamesCut } from "./midcut.ts";

export type SetSort = "place" | "reason" | "size";

export interface SetListRow {
  entry: number;
  id: number | null;
  /** The absolute path, for the sign. */
  path: string;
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
  sort: SetSort;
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
  const layout: TreemapLayout | null = state.layout?.rootId === ROOT_ID && !staleSetMap(state) ? visibleMap(state) : null;
  const work = new Map(runs ? (state.setDeletion?.progress?.members ?? []).map((p) => [p.path, WORK_WORDS[p.state]]) : []);
  const outcome = deleteOutcome(state.setDeletion, root, isScanning(state), state.status);
  const rows = (set?.members ?? []).map((m): SetListRow & { segments: string[] } => {
    const rel = parts(below(m.path, root));
    const paused = m.pausedId !== undefined;
    const gone = m.id === null && !paused;
    return {
      entry: m.entry,
      id: m.pausedId ?? m.id,
      path: m.path,
      segments: rel,
      folder: "",
      name: safeText(rel.at(-1) ?? m.path) + (m.isDir ? separator : ""),
      reason: paused ? "Paused" : m.rule && !m.rule.untitled ? safeText(m.rule.title) : m.isDir ? "Folder" : "File",
      size: paused ? "–" : gone ? "gone" : formatFigure(m.allocated),
      bytes: gone ? 0 : m.allocated,
      ref: m.id === null ? NO_REFERENCE : mapReference(layout, m.id, state.viewport, rel),
      gone,
      work: work.get(m.path) ?? null,
      left: outcome?.left.get(m.path) ?? null,
      warnings: rowWarnings(m),
      kept: m.kept.map((k) => {
        const kr = parts(below(k.path, m.path));
        return {
          entry: k.entry,
          ...(paused ? { paused: true } : {}),
          id: k.id,
          path: k.path,
          folder: folder(kr.slice(0, -1)),
          name: safeText(kr.at(-1) ?? k.path),
          size: k.id === null ? "gone" : formatFigure(k.allocated),
          gone: k.id === null,
          warning: k.unsure ? `${safeText(k.unsure)}.` : k.changed ? `${safeText(k.changed)}.` : null,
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
    sort,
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

  const itemLine = (item: SetListRow | SetListRow["kept"][number], model: SetListModel, state: AppState) => {
    const excluded = !("reason" in item);
    const { id, path, entry } = item;
    const scan = state.deleteSet?.scanId;
    const revision = state.deleteSet?.revision;
    const current = () => {
      const now = store.get();
      return scan != null && now.phase === "ready" && now.sheet === "set" &&
        now.status?.scanId === scan && now.deleteSet?.scanId === scan && now.deleteSet.revision === revision &&
        (!now.current || displayedScan(now) === scan);
    };
    const native = nativePath(path, state.status);
    const shown = safeText(native);
    const destination = excluded ? "Show excluded item on Disk" : "Show on Disk";
    const jumpTitle = id === null ? `Not in the last scan · ${shown}` : `${destination} · ${shown}`;
    const jump = el(
      "button",
      { class: "set-list-place set-list-open", title: jumpTitle, attrs: { type: "button", "aria-label": jumpTitle, "aria-keyshortcuts": "C" } },
      excluded && el("span", { class: "set-list-label", text: "excluded" }),
      cutSpan("span", "set-list-folder", item.folder),
      cutSpan("span", "set-list-name", item.name),
      !excluded && el("span", { class: "set-list-leader" }),
    );
    jump.disabled = id === null || !current();
    jump.dataset.control = "show-" + entry;
    const label = excluded ? `Include ${shown} in To delete again` : `Unmark ${shown}`;
    const edit = el("button", {
      class: "set-list-remove", text: excluded ? "Include" : "Unmark", title: label,
      attrs: { type: "button", "aria-label": label },
    });
    edit.disabled = !model.canEdit || !current() || (excluded && !!item.paused);
    edit.dataset.control = "edit-" + entry;
    edit.addEventListener("click", (event) => {
      event.stopPropagation();
      if (!current()) return;
      if (excluded) void controller.set.unkeepEntry(entry, revision);
      else void controller.set.removeEntries([entry], revision);
    });
    const kind = excluded ? "set-list-kept" : "set-list-main";
    const line: HTMLElement = el(
      excluded ? "li" : "span",
      { class: kind + (item.gone ? " is-gone" : "") + (id !== null && id === state.selection ? " is-selected" : "") },
      placeSign(state, path),
      jump,
      !excluded && el("span", { class: "set-list-reason", text: item.reason }),
      el("span", { class: "set-list-size", text: item.size }),
      el("span", { class: "set-list-ref" },
        !excluded && el("span", { class: "set-list-cell", text: item.work ?? item.ref }),
        (excluded || !item.work) && edit,
      ),
      excluded && item.warning ? el("p", { class: "set-list-warning", text: item.warning }) : null,
    );
    // The parent and its exclusions have separate hit areas, even when a child is unavailable.
    line.addEventListener("click", (event) => {
      event.stopPropagation();
      if (id !== null && current()) void controller.goToPlace(id, path);
    });
    if (id !== null) {
      line.addEventListener("mouseenter", () => { if (current()) controller.hoverList(id, true); });
      line.addEventListener("mouseleave", () => controller.clearHover());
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
      if (event.repeat || id === null || !current()) return;
      if (copy) void controller.copyText(native, "Path copied.");
      if (mark && !edit.disabled) edit.click();
    });
    return line;
  };

  const rowOf = (row: SetListRow, model: SetListModel, state: AppState) => el(
    "li",
    { class: `set-list-row${row.left ? " is-left" : ""}` },
    itemLine(row, model, state),
    row.left ? el("p", { class: "set-list-left", text: row.left }) : null,
    ...row.warnings.map((w) => el("p", { class: "set-list-warning", text: w })),
    row.kept.length ? el("ul", { class: "set-list-kepts" }, ...row.kept.map((k) => itemLine(k, model, state))) : null,
  );

  const groupOf = (group: SetListGroup, model: SetListModel, state: AppState) => {
    const rows = group.rows.map((r) => rowOf(r, model, state));
    if (group.head === null) return rows;
    const label = `Unmark ${group.count} in ${group.head}`;
    const drop = el("button", { class: "set-list-remove", text: "Unmark", title: label, attrs: { type: "button", "aria-label": label } });
    drop.disabled = !model.canEdit;
    const revision = state.deleteSet?.revision;
    drop.dataset.control = "group-" + group.rows[0]!.entry;
    drop.addEventListener("click", () => {
      if (list.contains(drop)) void controller.set.removeEntries(group.rows.map((r) => r.entry), revision);
    });
    drop.addEventListener("keydown", (event) => {
      if (["m", "c", "Backspace", "Delete"].includes(shortcutKey(event))) event.stopPropagation();
    });
    const head = el(
      "li",
      { class: "set-list-group" },
      el("span", { class: "set-list-place" }, cutSpan("span", "set-list-group-name", group.head), el("span", { class: "set-list-count", text: group.count })),
      el("span", { class: "set-list-size", text: group.size }),
      el("span", { class: "set-list-ref" }, drop),
    );
    return [head, ...rows];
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
    list.replaceChildren(...model.groups.flatMap((g) => groupOf(g, model, state)));
    cutNames(list);
    if (focus) {
      const next = Array.from(list.querySelectorAll<HTMLButtonElement>("button")).find((b) => !b.disabled && b.dataset.control === focus);
      (next ?? headButtons[0])?.focus({ preventScroll: true });
    }
    renderOutcome(model.outcome, state.setDeletion, isScanning(state));
    phase.hidden = model.phase === null;
    if (model.phase) {
      phase.classList.toggle("is-error", model.phase.tone === "error");
      phase.replaceChildren(
        el("p", { text: model.phase.text }),
        model.phase.lines.length > 0
          ? el(
              "ul",
              { class: "set-list-result" },
              ...model.phase.lines.map((line) => el("li", { class: line.tone === "error" ? "is-error" : "" }, el("span", { class: "set-list-name", text: line.path }), ` ${line.text}`)),
            )
          : "",
      );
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
    if (
      changed(state, prev, "sheet", "phase", "deleteSet", "setDeletion", "deletion", "selection", "viewport") ||
      removalPending(state) !== removalPending(prev) || staleSetMap(state) !== staleSetMap(prev) ||
      (state.sheet === "set" && (changed(state, prev, "layout", "camera", "current") || displayedScan(state) !== displayedScan(prev))) ||
      state.status?.state !== prev.status?.state || state.status?.scanId !== prev.status?.scanId ||
      canReview(state.status) !== canReview(prev.status) || state.status?.deleteEnabled !== prev.status?.deleteEnabled
    ) {
      render(state);
    } else if (state.sheet === "set" && canDeleteSet(state) !== canDeleteSet(prev)) {
      remove.disabled = !canDeleteSet(state);
    }
  });
  render(store.get());
}
