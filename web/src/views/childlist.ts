import { Kind, type ChildItem } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { formatCount, formatFigure, formatShare, formatSize, plural } from "../format/format.ts";
import { displayName, nodeName, safeText } from "../format/names.ts";
import { folderReadProblem, linuxServer, NOT_SCANNED, notScannedNote, systemMount } from "../model/cross.ts";
import { nativePath } from "../model/platform.ts";
import { labelledAncestor, mapIndex } from "../model/mapindex.ts";
import { visibleMap } from "../model/camera.ts";
import type { MapLabel } from "../render/labels.ts";
import { topLevelSlot } from "../model/layout.ts";
import { displayedScan, removalPending, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { revealRow } from "./listscroll.ts";
import { childPath } from "../model/setstate.ts";
import { entityName } from "../model/entity.ts";
import { paintRowSigns, rowActions, rowShortcut, rowSigns, signAct, signArrow, signHints, signOf, type RowSigns } from "./rowsigns.ts";
import { holdPlace } from "./placehold.ts";
import { repaintSigns, setShown } from "./setsign.ts";
import { cutNames, cutSpan, keepNamesCut } from "./midcut.ts";

export interface RowModel {
  id: number;
  name: string;
  isDir: boolean;
  size: string;
  share: string;
  detail: string;
  /** A skipped or unreadable folder can have no reliable size. */
  note?: string;
}

/** A row of the list: the name, leader dots, the size and the share of the shown folder; `folder` and `linux` name a system mount point. */
export function rowModel(item: ChildItem, parentSize: number, folder = "", linux = false): RowModel {
  const isDir = item.kind === Kind.Dir;
  return {
    id: item.id,
    name: safeText(item.name),
    isDir,
    size: formatFigure(item.allocated),
    share: formatShare(item.allocated, parentSize).replace("%", "\u2009%"),
    detail: isDir ? plural(item.files, "file", "files") : `${formatSize(item.logical)} file size`,
    ...(item.notEntered ? { note: folder ? notScannedNote(childPath(folder, item.name), linux) : NOT_SCANNED } : {}),
  };
}

/** The list row to mark for the current hover: the hovered child, or the child that contains the hovered block. */
export function hoveredRowId(state: AppState): number | null {
  const hover = state.hover;
  if (!hover) return null;
  if (hover.source === "list") return hover.id;
  const layout = state.layout;
  if (!layout || hover.slot < 0) return null;
  const top = topLevelSlot(layout, hover.slot);
  if (top < 0) return null;
  const id = layout.id[top]!;
  return id >= 0 ? id : null;
}

export function moreLabel(loaded: number, total: number, pageSize: number): string | null {
  const left = total - loaded;
  if (left <= 0) return null;
  return left <= pageSize ? `Show ${formatCount(left)} more` : `Show ${formatCount(pageSize)} more of ${formatCount(left)}`;
}

/** The row to select after a navigation key in the list, or null if the key does not move. */
export function stepSelection(ids: readonly number[], current: number | null, key: string): number | null {
  if (ids.length === 0) return null;
  const at = current === null ? -1 : ids.indexOf(current);
  switch (key) {
    case "ArrowDown":
      return ids[Math.min(ids.length - 1, at + 1)]!;
    case "ArrowUp":
      return ids[Math.max(0, at - 1)]!;
    case "Home":
      return ids[0]!;
    case "End":
      return ids[ids.length - 1]!;
    default:
      return null;
  }
}

/** The row that goes one level up: the name of the parent, or null at the scan root. */
export function upRowName(state: AppState): string | null {
  const parent = state.current?.ancestors.at(-1);
  if (!parent) return null;
  return displayName(parent.name, state.current!.ancestors.length === 1);
}

/** The longest time between the two clicks of a double click: the place block holds its content so long after a click clears the selection. */
export const DOUBLE_CLICK_MS = 450;

export interface ChildListElements {
  labels?: () => readonly MapLabel[];
  surface?: HTMLElement;
  title: HTMLElement;
  summary: HTMLElement;
  list: HTMLElement;
  more: HTMLButtonElement;
}

export function mountChildList(
  parts: ChildListElements,
  store: Store<AppState>,
  controller: Controller,
  pageSize: number,
  mac = false,
): void {
  let rows = new Map<number, HTMLElement>();
  let mapped = false;
  const index = parts.list.closest<HTMLElement>(".index");
  const heading = index?.querySelector("h2");
  const back = index?.querySelector<HTMLButtonElement>(".index-back");
  back?.addEventListener("click", () => {
    store.update({ folderContents: false });
    parts.list.focus({ preventScroll: true });
  });
  let signs = new Map<number, { signs: RowSigns; path: string; item: ChildItem }>();
  const hints = signHints(parts.list);
  let up: HTMLElement | null = null;
  let marked: HTMLElement | null = null;
  let selected: HTMLElement | null = null;

  // The part of the panel that scrolls the rows: the list in the dock and the drawer, the panel column in the sheet.
  const scrollArea = (): HTMLElement => {
    const overflow = getComputedStyle(parts.list).overflowY;
    if (overflow === "auto" || overflow === "scroll") return parts.list;
    return parts.list.closest<HTMLElement>(".panel-body") ?? parts.list;
  };
  const reveal = (row: HTMLElement) => {
    if (store.get().panelOpen) revealRow(row, scrollArea());
  };

  const rowId = (event: Event): number | null => {
    const row = (event.target as Element).closest<HTMLElement>("li[data-id]");
    return row ? Number(row.dataset.id) : null;
  };
  const isDirRow = (id: number) => rows.get(id)?.dataset.dir === "1";
  const enter = (id: number) => {
    const state = store.get();
    const item = state.children?.items.find((child) => child.id === id);
    if (!item?.notEntered) return void controller.navigateTo(id);
    const scan = displayedScan(state);
    if (scan === null || !state.current || state.current.id !== state.children?.dirId) return;
    const path = childPath(state.current.path, item.name);
    if (state.status?.system !== "Windows" && !systemMount(path, linuxServer(state.status))) {
      void controller.scanMount(id, scan);
    } else controller.select(id);
  };

  parts.list.addEventListener("mouseover", (event) => {
    const hover = store.get().hover;
    // The parent link clears the previous row's hover and path.
    if (up && up.contains(event.target as Node)) return void (hover && controller.clearHover());
    const id = rowId(event);
    if (id !== null && (hover?.id !== id || !hover.row)) controller.hoverList(id, true);
  });
  parts.list.addEventListener("mouseleave", () => controller.clearHover());
  parts.list.addEventListener("click", (event) => {
    if (up && up.contains(event.target as Node)) return void (event.detail <= 1 && controller.goToParent());
    const id = rowId(event);
    if (id === null) return;
    // A sign acts on its row as in the folder menu; a square without an action is part of the row.
    const act = signAct(event.target, controller);
    if (act === "waiting") return;
    if (act === "set") void controller.set.toggle(id);
    else if (act === "delete") void controller.deleteListRow(id);
    else if (event.detail <= 1) {
      // Clicking a printed name selects the same block as a click on the map.
      // Tab and arrow navigation inside the list keep their own focus.
      if (mapped && event.detail === 1) parts.surface?.focus({ preventScroll: true });
      if (store.get().selection !== id) return controller.select(id);
      // A click on the selected row clears the selection at once; the place block waits for the time of a double click.
      holdPlace(DOUBLE_CLICK_MS);
      controller.select(null);
    }
  });
  // A double click enters a folder and selects no text; a plain drag still selects text to copy.
  parts.list.addEventListener("mousedown", (event) => {
    if (event.detail > 1 && rowId(event) !== null) event.preventDefault();
  });
  parts.list.addEventListener("dblclick", (event) => {
    if (signAct(event.target)) return;
    const id = rowId(event);
    if (id !== null && isDirRow(id)) enter(id);
  });
  parts.list.addEventListener("contextmenu", (event) => {
    const id = rowId(event);
    if (id === null) return;
    event.preventDefault();
    controller.openMenu(id, isDirRow(id), event.clientX, event.clientY);
  });
  parts.list.addEventListener("keydown", (event) => {
    const state = store.get();
    if (state.sheet !== "disk" || !state.panelOpen || (event.target as Element).closest("[hidden], [inert]")) {
      event.stopPropagation();
      return;
    }
    // The signs of the row in focus: Right and Left reach them, M marks the row and Mod+Backspace deletes it, as in the folder menu.
    const focusId = rowId(event);
    const own = focusId !== null ? signs.get(focusId) : undefined;
    if (own && focusId !== null && !event.altKey && !event.shiftKey) {
      if (rowShortcut(event, own.signs, controller, mac,
        () => void controller.set.toggle(focusId), () => void controller.deleteListRow(focusId))) return;
      if (!event.metaKey && !event.ctrlKey && signArrow(event.key, rows.get(focusId)!, own.signs, document.activeElement)) {
        event.preventDefault();
        event.stopPropagation();
        return;
      }
    }
    if (event.shiftKey || event.altKey || event.metaKey || event.ctrlKey) return;
    // Up and Down from a sign move from its row.
    if (signOf(event.target) && (event.key === "Enter" || event.key === " ")) return;
    const ids = [...rows.keys()];
    const onUp = up !== null && document.activeElement === up;
    if (onUp && (event.key === "Enter" || event.key === "ArrowUp" || event.key === "Home")) {
      event.preventDefault();
      if (event.key === "Enter") void controller.goToParent();
      return;
    }
    const current = onUp ? null : store.get().selection;
    if (up && event.key === "ArrowUp" && current !== null && ids[0] === current) {
      event.preventDefault();
      up.focus({ preventScroll: true });
      reveal(up);
      return;
    }
    if (event.key === "Enter" && current !== null && isDirRow(current)) {
      event.preventDefault();
      event.stopPropagation();
      enter(current);
      return;
    }
    const next = stepSelection(ids, current, event.key);
    if (next === null) return;
    event.preventDefault();
    controller.select(next);
    const row = rows.get(next);
    row?.focus({ preventScroll: true });
    if (row) reveal(row);
  });
  parts.more.addEventListener("click", () => void controller.loadMoreChildren());
  // The path under the map follows this row. No second popup over the list.
  keepNamesCut(parts.list, false);

  const renderRows = (state: AppState) => {
    const list = state.children;
    const parentSize = state.current?.allocated ?? 0;
    rows = new Map();
    signs = new Map();
    hints.hide();
    const fragment = document.createDocumentFragment();
    const layout = !state.folderContents && state.sheet === "disk" ? visibleMap(state) : null;
    const items = parts.labels && layout && layout.rootId === state.current?.id
      ? mapIndex(layout, parts.labels()) : [];
    mapped = items.length > 0;
    const title = mapped ? "On this map" : "In this folder";
    if (heading) setText(heading, title);
    if (back) back.hidden = !state.folderContents;
    index?.setAttribute("aria-label", title);
    parts.list.setAttribute("aria-label", title);
    parts.list.classList.toggle("is-map", mapped);
    const parent = upRowName(state);
    up = parent === null ? null : renderUpRow(parent);
    if (up) fragment.append(up);
    // With delete on each row ends in its two signs, as in the folder menu; no room for them while delete is off.
    const shown = !mapped && setShown(state) && state.current !== null;
    parts.list.classList.toggle("has-signs", shown);
    // A printed name can be a rule alias several folders down. Actions use
    // its actual id. Only the full child list can construct a child path.
    for (const item of items) {
      const row = renderRow({
        id: item.id, name: item.name, isDir: item.isDir,
        size: formatFigure(item.allocated), share: formatShare(item.allocated, parentSize).replace("%", " %"),
        detail: item.isDir ? "folder" : "file",
      }, null, true);
      row.classList.toggle("is-inner", item.inner);
      rows.set(item.id, row);
      fragment.append(row);
    }
    for (const item of mapped ? [] : list?.items ?? []) {
      const model = rowModel(item, parentSize, state.current?.path ?? "", linuxServer(state.status));
      const checkRead = model.isDir && !item.notEntered && state.status?.ready?.readErrors?.length;
      const path = (shown || checkRead) && state.current ? childPath(state.current.path, item.name) : "";
      if (checkRead) {
        const problem = folderReadProblem(state.status, path);
        if (problem) model.note = item.files ? "Partial listing" : problem;
      }
      const own = shown ? rowSigns(state, path) : null;
      const row = renderRow(model, own?.box ?? null);
      rows.set(item.id, row);
      if (own) signs.set(item.id, { signs: own, path, item });
      fragment.append(row);
    }
    parts.list.replaceChildren(fragment);
    marked = null;
    selected = null;
    paintSigns(state);
    if (!mapped) paintEntities(state);
    cutNames(parts.list, false);
  };

  /**
   * The actions of each row, from what the server says of each child. A
   * server that does not say it: a row may be deleted unless the page knows
   * otherwise (a folder the scan did not enter, or the details of the selected row).
   */
  const paintSigns = (state: AppState) => {
    const info = state.selectionInfo;
    for (const [id, own] of signs) {
      const { item } = own;
      const known = item.deletable !== undefined ? { deletable: item.deletable, reason: item.protected ?? null } : info?.id === id ? { deletable: info.deletable, reason: info.protected } : null;
      const deletable = known?.deletable ?? !item.notEntered;
      const reason = known?.reason ?? (item.notEntered ? "a mount point of another file system" : null);
      paintRowSigns(own.signs, rowActions(state, own.path, deletable, mac, reason));
    }
    hints.refresh();
  };

  /** The rule label of each place, as the folder menu shows it. */
  const paintEntities = (state: AppState) => {
    for (const [id, row] of rows) {
      const place = state.layout?.places.get(id);
      const text = place ? entityName(place) : "";
      row.setAttribute("aria-label", text ? `${row.dataset.label}, ${text}` : row.dataset.label!);
      const name = row.querySelector<HTMLElement>(".name")!;
      let label = name.querySelector<HTMLElement>(".entity");
      if (!text) {
        label?.remove();
        continue;
      }
      if (!label) {
        label = el("span", { class: "entity" });
        name.append(label);
      }
      setText(label, text);
    }
  };

  const renderHeader = (state: AppState) => {
    const node = state.current;
    // The folder name only: the full path is in the place block. Long names get smaller type, so the title stays one line.
    const title = node ? nativePath(nodeName(node), state.status) : "";
    setText(parts.title, title);
    parts.title.title = safeText(nativePath(node?.path ?? "", state.status));
    parts.title.style.setProperty("--title-chars", String(Math.max(8, [...title].length)));
    const summary = node?.notEntered
      ? notScannedNote(node.path, linuxServer(state.status))
      : node
      ? folderReadProblem(state.status, node.path) ?? `${formatSize(node.allocated)} · ${plural(node.files, "file", "files")} · ${plural(node.dirs, "folder", "folders")}`
      : "";
    setText(parts.summary, summary);
    const list = state.children;
    const label = list && !mapped ? moreLabel(list.items.length, list.total, pageSize) : null;
    parts.more.hidden = label === null;
    parts.more.disabled = list?.loading ?? false;
    if (label) setText(parts.more, label);
    parts.list.setAttribute("aria-busy", String(list?.loading ?? false));
  };

  const renderMarks = (state: AppState) => {
    const hot = mapped && state.layout && state.hover ? labelledAncestor(state.layout, state.hover.slot, rows) : hoveredRowId(state);
    const hoverRow = rows.get(hot ?? NaN) ?? null;
    if (hoverRow !== marked) {
      marked?.classList.remove("hover");
      hoverRow?.classList.add("hover");
      // A hover on the map scrolls only an index that scrolls by itself, never the whole column.
      if (!mapped && hoverRow && state.hover?.source === "map" && scrollArea() === parts.list) reveal(hoverRow);
      marked = hoverRow;
    }
    const selRow = rows.get(state.selection ?? NaN) ?? null;
    if (selRow !== selected) {
      selected?.setAttribute("aria-selected", "false");
      selRow?.setAttribute("aria-selected", "true");
      selected = selRow;
    }
  };

  // New rows replace the old ones, and the focus on an old row would go to the page. It stays in the list:
  // after a change of folder on the folder we came from (going up) or on the list itself (going down).
  const keepFocus = (state: AppState, prev: AppState, focusedId: number | null) => {
    if (state.current !== prev.current) {
      // Up may pass by folders of a chain: the row is the child that holds the folder we came from.
      const fromId = prev.current && prev.current.scanId === state.current?.scanId
        ? [prev.current, ...prev.current.ancestors].map((a) => a.id).find((id) => rows.has(id)) : undefined;
      const from = fromId !== undefined ? rows.get(fromId) : undefined;
      if (from) {
        controller.select(fromId!);
        from.focus({ preventScroll: true });
        reveal(from);
      } else {
        parts.list.focus({ preventScroll: true });
      }
      return;
    }
    const same = focusedId !== null ? rows.get(focusedId) : undefined;
    (same ?? parts.list).focus({ preventScroll: true });
  };

  store.subscribe((state, prev) => {
    if (state.current !== prev.current || state.status?.scanId !== prev.status?.scanId || displayedScan(state) !== displayedScan(prev)) {
      parts.list.inert = !!state.current && !!state.status && displayedScan(state) === null;
    }
    const signsChanged = setShown(state) !== setShown(prev);
    // The full folder list is independent of which labels fit in the viewport.
    const indexChanged = !!parts.labels && (state.folderContents !== prev.folderContents ||
      (!state.folderContents && changed(state, prev, "layout", "camera", "zoomNames", "sheet", "palette")));
    if (indexChanged || (!mapped && state.children?.items !== prev.children?.items) || state.current !== prev.current || signsChanged) {
      const active = document.activeElement;
      const inList = active instanceof HTMLElement && parts.list.contains(active);
      const focusedId = inList && active.dataset.id !== undefined ? Number(active.dataset.id) : null;
      renderRows(state);
      if (inList) keepFocus(state, prev, focusedId);
    } else {
      if (state.deleteSet !== prev.deleteSet) repaintSigns(parts.list, state);
      if (changed(state, prev, "deleteSet", "selectionInfo") || removalPending(state) !== removalPending(prev)) paintSigns(state);
      if (state.layout !== prev.layout) {
        paintEntities(state);
        cutNames(parts.list, false);
      }
    }
    if (indexChanged || changed(state, prev, "children", "current")) renderHeader(state);
    renderMarks(state);
  });
  renderRows(store.get());
  renderHeader(store.get());
}

/** What a screen reader says of a row: the whole name, then the size and the files (or the note); the rule title follows. */
export function rowLabel(model: RowModel): string {
  return `${model.isDir ? `${model.name}/` : model.name}, ${model.note ?? `${model.size} · ${model.detail}`}`;
}

/** `../  work`: one level up, as the Up button. Not an item: no id, no size, never selected. */
function renderUpRow(parent: string): HTMLElement {
  return el(
    "li",
    {
      class: "row is-up",
      attrs: { "data-up": "1", role: "option", "aria-selected": "false", "aria-label": `Up to ${parent}`, tabindex: "-1" },
    },
    el("span", { class: "name" }, el("b", { text: "../" }), el("span", { class: "up-name", text: parent })),
  );
}

function renderRow(model: RowModel, signs: HTMLElement | null, mapName = false): HTMLElement {
  const figures = model.note
    ? [el("span", { class: "note", text: model.note })]
    : [el("span", { class: "size", text: model.size }), el("span", { class: "share", text: model.share })];
  const row = el(
    "li",
    {
      class: `${model.isDir ? "row is-dir" : "row"}${model.note ? " is-not-entered" : ""}`,
      attrs: {
        "aria-label": rowLabel(model),
        "data-label": rowLabel(model),
        "data-id": String(model.id),
        "data-dir": model.isDir ? "1" : "0",
        role: "option",
        "aria-selected": "false",
        tabindex: "-1",
      },
    },
    el("span", { class: "name" }, cutSpan("b", "row-name", model.isDir && !mapName ? `${model.name}/` : model.name, false)),
    ...figures,
    signs,
  );
  return row;
}
