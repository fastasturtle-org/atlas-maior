import type { Controller } from "../app/controller.ts";
import { formatFigure, formatShare } from "../format/format.ts";
import { placeMenu, type ChainRow } from "../model/chain.ts";
import type { AppState, ContextMenu } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { el } from "./dom.ts";
import { icon, type IconName } from "./icons.ts";
import type { NodeInfo } from "../api/types.ts";
import { childPath } from "../model/setstate.ts";
import { nativePath, revealLabel } from "../model/platform.ts";
import { needsCaption } from "../model/entity.ts";
import { chainReviewFolder } from "../model/drivereview.ts";
import { keyAction, shortcutLabel } from "./keys.ts";
import { shortcutKey } from "./layoutkey.ts";
import { liveSign, paintRowSigns, rowActions, rowShortcut, rowSigns, signAct, signArrow, signHints, type RowActions, type RowSigns } from "./rowsigns.ts";
import { revealRow } from "./listscroll.ts";
import { placeSign, repaintSigns, setShown } from "./setsign.ts";
import { cutNames, cutSpan } from "./midcut.ts";

type ChainMenu = Extract<ContextMenu, { kind: "chain" }>;

/** The texts of a row: the name (a folder ends with "/", the scan root "/" stays "/"), its size and its share of the shown folder, as the index writes it. */
export function chainRowText(row: ChainRow, whole: number): { name: string; size: string; share: string } {
  return {
    name: row.isDir && !row.name.endsWith("/") ? `${row.name}/` : row.name,
    size: row.size === null ? "" : formatFigure(row.size),
    share: (row.current ? "100%" : row.size === null ? "" : formatShare(row.size, whole)).replace("%", "\u2009%"),
  };
}

/** The width of the share bar of a row, 0 to 1: its share of the shown folder; the shown folder's own row is full. */
export function chainBarShare(row: ChainRow, whole: number): number {
  if (row.current) return 1;
  if (row.size === null || whole <= 0) return 0;
  return Math.min(1, Math.max(0, row.size / whole));
}

/** The two actions of a row of the folder menu: the mark toggle and Delete now (see `rowActions`). */
export function chainRowActions(state: AppState, row: ChainRow, path: string | null, mac = false): RowActions {
  return rowActions(state, path, row.deletable, mac, row.protected ?? null);
}

/** The absolute paths of the rows: the shown folder, then each row below it by name. */
export function chainRowPaths(current: Pick<NodeInfo, "path"> | null, rows: readonly ChainRow[]): (string | null)[] {
  let path = current?.path ?? null;
  return rows.map((row, i) => {
    if (i > 0 && path !== null) path = childPath(path, row.name);
    return row.current ? (current?.path ?? null) : path;
  });
}

/** The point of a block on the page, for a chain menu opened without a pointer; the middle of the map without a block. */
function blockPoint(state: AppState, slot: number): { x: number; y: number } {
  const surface = document.querySelector<HTMLElement>(".map-surface");
  const box = surface?.getBoundingClientRect() ?? { left: 0, top: 0, width: window.innerWidth, height: window.innerHeight };
  const layout = state.layout;
  if (!layout || slot <= 0 || slot >= layout.count || layout.width <= 0 || layout.height <= 0) {
    return { x: box.left + box.width / 2, y: box.top + box.height / 3 };
  }
  const sx = box.width / layout.width;
  const sy = box.height / layout.height;
  return {
    x: box.left + (layout.x[slot]! + Math.min(layout.w[slot]! / 2, 16)) * sx,
    y: box.top + (layout.y[slot]! + Math.min(layout.h[slot]! / 2, 16)) * sy,
  };
}

/**
 * The menu of the folders above an item, in the box of the context menu:
 * one row per folder from the shown one down to the item (a flat list, each
 * with a quiet bar for its share), then the labelled actions of the item:
 * Mark and Delete now (with delete on), Reveal and Copy path. A click on a
 * row selects it, a double click or Enter enters it. With delete on, each
 * row ends in its two signs, as in the index: the mark square and Delete
 * now, always there where the row has the action, with a hint on hover and
 * focus. The row under the pointer or the key is outlined on the map. Sizes
 * fill in place when they come.
 */
export function mountChainMenu(box: HTMLElement, store: Store<AppState>, controller: Controller, mac = false) {
  let rows: HTMLElement[] = [];
  let paths: (string | null)[] = [];
  let cells: { size: HTMLElement; share: HTMLElement; signs: RowSigns | null }[] = [];
  let itemActs: { index: number; mark: HTMLButtonElement; markLabel: HTMLElement; remove: HTMLButtonElement; rule: HTMLElement } | null = null;
  let pointer: { x: number; y: number } | null = null;
  const hints = signHints(box);

  const enabled = () => [...box.querySelectorAll<HTMLElement>("[role=menuitem]:not([aria-disabled=true]):not([hidden])")];

  const fillRow = (i: number, row: ChainRow, whole: number) => {
    const text = chainRowText(row, whole);
    cells[i]!.size.textContent = text.size;
    cells[i]!.share.textContent = text.share;
    rows[i]!.style.setProperty("--share", chainBarShare(row, whole).toFixed(4));
  };

  /** The signs of each row, the labelled actions of the item and the selected row, after a change of the rows, the set or the selection. */
  const paintRows = (state: AppState, menu: ChainMenu) => {
    menu.rows.forEach((row, i) => {
      const c = cells[i];
      if (!c) return;
      if (c.signs) paintRowSigns(c.signs, chainRowActions(state, row, paths[i] ?? null, mac));
      rows[i]!.classList.toggle("is-selected", !row.current && state.selection === row.id);
    });
    if (itemActs) {
      const { index } = itemActs;
      const acts = chainRowActions(state, menu.rows[index]!, paths[index] ?? null, mac);
      const review = acts.set === null && !!chainReviewFolder(state);
      itemActs.mark.hidden = acts.set === null && !review;
      itemActs.mark.toggleAttribute("data-owner-review", review);
      if (review) itemActs.markLabel.textContent = "Mark anyway…";
      else if (acts.set) itemActs.markLabel.textContent = acts.set.label;
      itemActs.remove.hidden = acts.remove === null;
      // Off while a delete runs: in view, and a press says why.
      for (const [button, action] of [[itemActs.mark, acts.set], [itemActs.remove, acts.remove]] as const) {
        button.setAttribute("aria-disabled", String(!!action?.off));
        button.title = action?.off ? action.hint : "";
      }
      itemActs.rule.hidden = itemActs.mark.hidden && itemActs.remove.hidden;
    }
    hints.refresh();
  };

  const open = (menu: ChainMenu) => {
    const whole = menu.rows[0]?.size ?? 0;
    const item = menu.itemId;
    const index = menu.rows.findIndex((row) => row.id === item);
    if (index < 0) return;
    rows = [];
    cells = [];
    pointer = Number.isFinite(menu.x) ? { x: menu.x, y: menu.y } : null;
    hints.hide();
    const list = el("div", { class: "chain-rows", attrs: { role: "none" } });
    const state = store.get();
    // The map on To delete starts at the scan root, even if Disk shows a subfolder.
    const start = menu.rows[0]?.id === state.current?.id ? state.current : state.status && { path: state.status.rootPath };
    paths = setShown(state) ? chainRowPaths(start, menu.rows) : [];
    list.classList.toggle("has-signs", paths.length > 0);
    menu.rows.forEach((row, i) => {
      const text = chainRowText(row, whole);
      const name = nativePath(text.name, state.status);
      const alias = row.isDir && row.entity && needsCaption(row.name) ? row.entity : null;
      const size = el("span", { class: "chain-size" });
      const share = el("span", { class: "chain-share" });
      const copy = el("button", {
        class: "chain-copy", title: "Copy this path (C)",
        attrs: { type: "button", tabindex: "-1", "aria-label": `Copy path of ${name}`, "aria-keyshortcuts": "C" },
      }, icon("copy"));
      copy.addEventListener("click", (event) => {
        event.stopPropagation();
        if (box.contains(copy)) void controller.copyPath(row.id);
      });
      const signs = paths.length > 0 ? rowSigns(state, paths[i] ?? null) : null;
      const line = el(
        "div",
        {
          class: `chain-row${row.current ? " is-current" : ""}${row.item ? " is-item" : ""}`,
          attrs: { role: "menuitem", tabindex: "-1", "data-row": String(i), "data-id": String(row.id) },
        },
        el("span", { class: "chain-name" }, cutSpan("span", "chain-label", alias ?? name), ...(row.entity && !alias ? [el("span", { class: "chain-entity", text: row.entity })] : [])),
        size,
        el("span", { class: "chain-tail" }, share, copy),
        ...(signs ? [signs.box] : []),
      );
      line.title = `${row.entity ? `${name} · ${row.entity}` : name}\nClick to select, double click to open`;
      rows.push(line);
      cells.push({ size, share, signs });
      fillRow(i, row, whole);
      list.append(line);
    });
    const action = (label: string, name: IconName | HTMLElement, run: () => void, key = "") => {
      const text = el("span", { class: "menu-label", text: label });
      const b = el(
        "button",
        { class: "menu-item", attrs: { type: "button", role: "menuitem" } },
        el("span", { class: "menu-icon" }, typeof name === "string" ? icon(name) : name),
        text,
        el("kbd", { class: "menu-key", text: key }),
      );
      b.addEventListener("click", () => {
        if (!box.contains(b) || b.closest("[hidden], [inert]")) return;
        if (b.getAttribute("aria-disabled") === "true") controller.notify(b.title);
        else run();
      });
      return { b, text };
    };
    itemActs = null;
    const labelled: HTMLElement[] = [];
    if (paths.length > 0) {
      const sign = placeSign(state, paths[index] ?? "");
      sign.dataset.bare = "";
      sign.title = "";
      sign.setAttribute("aria-hidden", "true");
      const mark = action("Mark to delete", sign, () => {
        if (mark.b.hasAttribute("data-owner-review")) controller.reviewChainFolder(menu.key);
        else void controller.toggleChainRowSet(index);
      }, shortcutLabel("set", mac));
      const remove = action("Delete now…", "delete", () => void controller.deleteChainRow(index), shortcutLabel("delete", mac));
      mark.b.classList.add("item-mark");
      remove.b.classList.add("item-delete");
      const rule = el("div", { class: "menu-rule", attrs: { role: "separator" } });
      itemActs = { index, mark: mark.b, markLabel: mark.text, remove: remove.b, rule };
      labelled.push(mark.b, remove.b, rule);
    }
    box.replaceChildren(
      list,
      el("div", { class: "menu-rule", attrs: { role: "separator" } }),
      ...labelled,
      ...(controller.canReveal ? [action(revealLabel(state.status), "reveal", () => void controller.reveal(item)).b] : []),
      action("Copy path", "copy", () => void controller.copyPath(item)).b,
    );
    box.classList.add("is-chain");
    box.classList.remove("is-nav", "is-keys");
    box.hidden = false;
    cutNames(list);
    list.scrollTop = list.scrollHeight;
    const at = pointer ?? blockPoint(store.get(), menu.rows[index]!.slot);
    update(menu);
    const place = placeMenu(at, { width: box.offsetWidth, height: box.offsetHeight }, { width: window.innerWidth, height: window.innerHeight });
    box.style.transform = `translate(${Math.round(place.left)}px, ${Math.round(place.top)}px)`;
    rows[index]!.focus({ preventScroll: true });
    revealRow(rows[index]!, list);
  };

  const update = (menu: ChainMenu) => {
    const whole = menu.rows[0]?.size ?? 0;
    menu.rows.forEach((row, i) => {
      if (!rows[i]) return;
      fillRow(i, row, whole);
      rows[i]!.classList.toggle("is-hot", i === menu.hot);
    });
    paintRows(store.get(), menu);
  };

  const rowOf = (target: EventTarget | null) => {
    const row = (target as Element | null)?.closest?.<HTMLElement>("[data-row]");
    return row && box.contains(row) ? Number(row.dataset.row) : -1;
  };
  const chainOpen = () => store.get().menu?.kind === "chain";

  box.addEventListener("click", (event) => {
    if (!chainOpen()) return;
    const i = rowOf(event.target);
    if (i < 0) return;
    const act = signAct(event.target, controller);
    if (act === "waiting") return;
    if (act === "delete") void controller.deleteChainRow(i);
    else if (act === "set") void controller.toggleChainRowSet(i);
    else if (event.detail <= 1) controller.selectChainRow(i);
  });
  // A double click enters a folder and selects no text.
  box.addEventListener("mousedown", (event) => {
    if (chainOpen() && event.detail > 1 && rowOf(event.target) >= 0) event.preventDefault();
  });
  box.addEventListener("dblclick", (event) => {
    if (!chainOpen() || signAct(event.target) || (event.target as Element).closest?.(".chain-copy")) return;
    const i = rowOf(event.target);
    if (i >= 0) void controller.chooseChainRow(i);
  });
  // Showing the menu under a stationary pointer fires pointerover. Only movement changes focus.
  box.addEventListener("pointermove", (event) => {
    if (!chainOpen() || event.pointerType === "touch") return;
    if (pointer && Math.abs(event.clientX - pointer.x) < 1 && Math.abs(event.clientY - pointer.y) < 1) return;
    pointer = { x: event.clientX, y: event.clientY };
    const target = event.target as Element;
    const item = target.closest?.<HTMLElement>("[role=menuitem]:not([aria-disabled=true])");
    if (!item || !box.contains(item)) return;
    box.classList.add("is-nav");
    box.classList.remove("is-keys");
    if (!item.contains(document.activeElement)) item.focus({ preventScroll: true });
  });
  box.addEventListener("focusin", (event) => {
    if (!chainOpen()) return;
    // One marked row: the focus on an action (Reveal, Copy path) leaves no folder row marked.
    controller.setChainHot(rowOf(event.target));
  });
  box.addEventListener("keydown", (event) => {
    if (!chainOpen()) return;
    const i = rowOf(event.target);
    if (itemActs && (event.target === itemActs.mark || event.target === itemActs.remove)) {
      const action = keyAction(event, mac);
      const button = action === "set" ? itemActs.mark : action === "delete" ? itemActs.remove : null;
      if (button && button === event.target) {
        event.preventDefault();
        event.stopPropagation();
        if (!event.repeat) button.click();
        return;
      }
    }
    const onRow = i >= 0 && event.target === rows[i];
    const c = i >= 0 ? cells[i] : undefined;
    if (onRow && shortcutKey(event) === "c" && !event.altKey && !event.shiftKey && !window.getSelection()?.toString()) {
      const menu = store.get().menu;
      const row = menu?.kind === "chain" ? menu.rows[i] : undefined;
      if (row) {
        event.preventDefault();
        event.stopPropagation();
        if (!event.repeat) void controller.copyPath(row.id);
        return;
      }
    }
    if (onRow && (event.key === "Enter" || event.key === " ")) {
      event.preventDefault();
      if (event.key === "Enter") void controller.chooseChainRow(i);
      else controller.selectChainRow(i);
      return;
    }
    if (itemActs?.index === i && itemActs.mark.hasAttribute("data-owner-review") && keyAction(event, mac) === "set") {
      event.preventDefault();
      event.stopPropagation();
      if (!event.repeat && liveSign(itemActs.mark) && !(event.target as Element).closest("[hidden], [inert]")) itemActs.mark.click();
      return;
    }
    if (c?.signs && rowShortcut(event, c.signs, controller, mac,
      () => void controller.toggleChainRowSet(i), () => void controller.deleteChainRow(i))) return;
    if (c && (event.key === "ArrowRight" || event.key === "ArrowLeft")) {
      event.preventDefault();
      if (c.signs) signArrow(event.key, rows[i]!, c.signs, document.activeElement);
      return;
    }
    const items = enabled();
    const at = items.findIndex((b) => b.contains(document.activeElement));
    let next = -1;
    if (["ArrowDown", "ArrowUp", "Home", "End"].includes(event.key)) box.classList.add("is-nav", "is-keys");
    if (event.key === "ArrowDown") next = at < 0 ? 0 : Math.min(items.length - 1, at + 1);
    else if (event.key === "ArrowUp") next = at < 0 ? items.length - 1 : Math.max(0, at - 1);
    else if (event.key === "Home") next = 0;
    else if (event.key === "End") next = items.length - 1;
    else return;
    event.preventDefault();
    event.stopImmediatePropagation();
    items[next]?.focus();
    items[next]?.scrollIntoView({ block: "nearest" });
  });

  /** A change of the set or of the selection while the menu is open: the signs, the actions and the marks of its rows follow. */
  const repaint = (state: AppState) => {
    repaintSigns(box, state);
    if (state.menu?.kind === "chain") paintRows(state, state.menu);
  };

  return { open, update, repaint };
}
