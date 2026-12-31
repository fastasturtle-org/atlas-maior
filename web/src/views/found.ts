import { itemPath } from "../api/search.ts";
import { Kind } from "../api/types.ts";
import { safeText } from "../format/names.ts";
import type { Controller } from "../app/controller.ts";
import type { SearchView } from "../app/search.ts";
import { pathLabels, searchSection, shownFolder, type PathLabel, type SearchRow } from "../model/search.ts";
import type { Command } from "./commands.ts";
import { el } from "./dom.ts";
import { icon } from "./icons.ts";
import type { AppState } from "../state/app-state.ts";
import { placeSign, setShown } from "./setsign.ts";

/** Characters of path that fit beside the size in a list of this width; a guess from the mean width of the sans. */
export function pathChars(listWidth: number): number {
  if (listWidth <= 0) return 64;
  return Math.max(16, Math.floor((listWidth - 140) / 6.4));
}

/** A fits test by the number of characters. */
export function charsFit(chars: number): (text: string) => boolean {
  return (text) => text.length <= chars;
}

/** A fits test by the real width of the text in the font of `sample`; null where the browser cannot measure. */
export function widthFit(sample: Element, width: number): ((text: string) => boolean) | null {
  if (width <= 0) return null;
  try {
    const context = document.createElement("canvas").getContext("2d");
    const font = getComputedStyle(sample).font;
    if (!context || !font) return null;
    context.font = font;
    return (text) => context.measureText(text).width <= width;
  } catch {
    return null;
  }
}

/** The path as text with a break chance after each "/" (as the path of the tooltip): a line breaks there, not inside a name. */
function setPath(node: Element, label: PathLabel): void {
  node.replaceChildren(...label.text.split(/(?<=\/)/).flatMap((piece) => [piece, document.createElement("wbr")]));
  node.classList.toggle("found-path-wrap", label.wrap);
}

/** The cells of a row of the section "On this disk": icon (the set sign while delete is on), name over folder, size. */
export function foundCells(row: SearchRow, label: PathLabel, sign: HTMLElement | null = null): Node[] {
  const isDir = row.item.kind === Kind.Dir;
  const name = el("span", { class: "found-name" });
  for (const part of row.name) {
    name.append(part.match ? el("span", { class: "found-match", text: part.text }) : part.text);
  }
  if (isDir) name.append("/");
  const path = el("span", { class: "found-path" });
  setPath(path, label);
  return [
    el("span", { class: "menu-icon" }, sign ?? icon(isDir ? "open" : "file")),
    el("span", { class: "found-main", title: safeText(itemPath(row.item)) }, name, path),
    el("span", { class: "commands-detail found-size", text: row.size }),
    el("kbd", { class: "menu-key", text: "" }),
  ];
}

/**
 * The rows of the section "On this disk", and its quiet lines: the head when
 * there is no row ("Searching…", "Nothing found"), and "and N more". `root` is
 * the scan root: folders inside it show relative to it. `fit` measures the
 * folder texts in the real list; call it after the rows are in the page.
 */
export function foundCommands(
  view: SearchView,
  controller: Controller,
  listWidth: number,
  root: string | null,
  state: AppState | null = null,
): { rows: Command[]; lines: HTMLElement[]; fit: (list: HTMLElement) => void } {
  const section = searchSection(view);
  // During the debounce the last answer remains on screen only to keep the list steady.
  const pending = view.phase !== "done";
  const entries = section.rows.map((row) => ({ name: safeText(row.item.name), folder: safeText(shownFolder(row.path, root)) }));
  const labels = pathLabels(entries, charsFit(pathChars(listWidth)));
  const rows = section.rows.map(
    (row, i): Command => ({
      id: row.key,
      label: safeText(row.item.name),
      detail: row.size,
      icon: "file",
      shortcut: null,
      section: "On this disk",
      disabled: pending,
      run: () => void controller.goToFound(row.item, view.scanId),
      cells: () => {
        const name = safeText(row.item.name) + (row.item.kind === Kind.Dir ? "/" : "");
        const sign = !pending && state && setShown(state) ? placeSign(state, itemPath(row.item), { controller, id: row.item.id, name, scanId: view.scanId }) : null;
        return foundCells(row, labels[i]!, sign);
      },
    }),
  );
  const note = section.note ?? section.more;
  const lines = note ? [el("li", { class: "commands-note", text: note, attrs: { role: "presentation" } })] : [];
  if (rows.length === 0 && lines.length > 0) {
    lines.unshift(el("li", { class: "commands-section", text: "On this disk", attrs: { role: "presentation" } }));
  }
  const fit = (list: HTMLElement) => {
    const paths = [...list.querySelectorAll<HTMLElement>(".found-path")];
    const measure = paths[0] && widthFit(paths[0], paths[0].clientWidth - 1);
    if (!measure || paths.length !== entries.length) return;
    pathLabels(entries, measure).forEach((label, i) => setPath(paths[i]!, label));
  };
  return { rows, lines, fit };
}
