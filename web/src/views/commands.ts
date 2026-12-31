import { canReview, Kind, type ColourMode } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { SearchSession } from "../app/search.ts";
import { formatFigure } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { canReveal, revealLabel } from "../model/platform.ts";
import { mapIndex } from "../model/mapindex.ts";
import { hasPausedMarks } from "../model/setstate.ts";
import { staleSetMap } from "../model/setsheet.ts";
import type { MapLabel } from "../render/labels.ts";
import { deeperTarget } from "../model/chain.ts";
import { narrowTarget, widenTarget } from "../model/trail.ts";
import { canDeleteSet, colourModes, isScanning, marksPending, removalPending, type AppState } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { el } from "./dom.ts";
import { foundCommands } from "./found.ts";
import { icon, type IconName } from "./icons.ts";
import { mapFocusTarget, runAction, shortcutLabel, type Action } from "./keys.ts";
import { hostMoves, hostWaiting, type HostMove } from "../model/hosts.ts";
import { deleteCandidate, shownPlace } from "./placemodel.ts";
import { AFTER_DELETE, setMoveWords, WAIT_DELETE_TEXT, WAIT_TEXT } from "./setmodel.ts";

export interface Command {
  id: string;
  label: string;
  /** Second column: a size for children, empty for actions. */
  detail: string;
  icon: IconName;
  shortcut: Action | null;
  section: "Actions" | "Go to" | "On this map" | "On this disk";
  disabled?: boolean;
  /** Pressing a waiting command only explains why it cannot run yet. */
  waiting?: boolean;
  run: () => void;
  /** The cells of the row, when it is not icon, label, detail and key. */
  cells?: () => Node[];
}

const MAX_CHILDREN = 60;

/** Whether "open" does something: a file directly in the shown folder opens the shown folder, which is already open. */
export function canOpenSelection(state: AppState): boolean {
  const { selection, selectionInfo, current } = state;
  if (selection === null) return false;
  if (!selectionInfo || selectionInfo.id !== selection || selectionInfo.kind === Kind.Dir) return true;
  const holder = selectionInfo.ancestors.at(-1);
  return holder !== undefined && holder.id !== current?.id;
}

/** Whether "go deeper" has a folder to enter: not when the selection is in a block that the shown folder holds directly. */
export function canGoDeeper(state: AppState): boolean {
  const to = deeperTarget(state);
  return to !== null && to.id !== state.current?.id;
}

const COLOUR_LABELS: Record<ColourMode, string> = {
  place: "Colour the map by place",
  age: "Colour the map by age",
};

/** The next mode with the key of the cycle, then any other mode the page offers. */
function colourCommands(
  state: AppState,
  controller: Controller,
  act: (id: Action, label: string, iconName: IconName, enabled: boolean) => Command | null,
  ready: boolean,
): (Command | null)[] {
  if (!ready) return [];
  const modes = colourModes(state.status);
  const at = modes.indexOf(state.colour);
  const next = modes[(at + 1) % modes.length]!;
  const others = modes.filter((m) => m !== state.colour && m !== next);
  return [
    act("colour", COLOUR_LABELS[next], "map", true),
    ...others.map((mode): Command => ({
      id: `colour:${mode}`,
      label: COLOUR_LABELS[mode],
      detail: "",
      icon: "map",
      shortcut: null,
      section: "Actions",
      run: () => controller.setColour(mode),
    })),
  ];
}

export function commandList(state: AppState, controller: Controller, toggleTheme: () => void, store: Store<AppState>): Command[] {
  const ready = state.phase === "ready";
  const act = (id: Action, label: string, iconName: IconName, enabled: boolean): Command | null =>
    enabled
      ? { id, label, detail: "", icon: iconName, shortcut: id, section: "Actions", run: () => runAction(id, store, controller, toggleTheme) }
      : null;
  const selected = state.selectionInfo ? safeText(state.selectionInfo.name) : undefined;
  const actions = [
    act("up", "Go up one level", "up", ready && (state.current?.ancestors.length ?? 0) > 0),
    act("open", selected ? `Open ${selected}` : "Open the selected folder", "open", ready && canOpenSelection(state)),
    act(
      "reveal",
      revealLabel(state.status, selected),
      "reveal",
      ready && state.selection !== null && canReveal(state.status),
    ),
    act("copy", "Copy path", "copy", ready && state.current !== null && !state.aggregate),
    act("rescan", "Rescan", "rescan", state.status !== null && !isScanning(state) && !hostWaiting(state)),
    isScanning(state)
      ? {
          id: "stop-scan",
          label: "Stop the scan",
          detail: "",
          icon: "stop" as const,
          shortcut: null,
          section: "Actions" as const,
          run: () => void controller.cancelScan(),
        }
      : null,
    state.status?.lastScanSaved
      ? {
          id: "forget-scan",
          label: "Forget the last scan",
          detail: "",
          icon: "rescan" as const,
          shortcut: null,
          section: "Actions" as const,
          run: () => void controller.forgetLastScan(),
        }
      : null,
    ready && state.sheet === "disk"
      ? {
          id: "folder-contents",
          label: state.folderContents ? "Show names on the map" : "Browse all items in this folder",
          detail: "",
          icon: "panel" as const,
          shortcut: null,
          section: "Actions" as const,
          run: () => {
            store.update({ folderContents: !state.folderContents });
            controller.setPanelOpen(true);
          },
        }
      : null,
    act("panel", state.panelOpen ? "Hide the side panel" : "Show the side panel", "panel", true),
    act("widen", "Select the folder above", "up", ready && widenTarget(state) !== null),
    act("narrow", "Back toward the item", "down", ready && narrowTarget(state) !== null),
    act("deeper", "Go one level deeper towards the selection", "chevron", ready && canGoDeeper(state)),
    act("home", "Show Home", "home", true),
    act("sheet1", "Show the disk map", "map", ready && state.sheet !== "disk"),
    act("sheet2", "Show the To delete list", "set", ready && state.sheet !== "set"),
    ready && state.selection !== null
      ? {
          id: "chain",
          label: "Show the folders above the selection",
          detail: "",
          icon: "more" as const,
          shortcut: null,
          section: "Actions" as const,
          run: () => void controller.openChainMenu(state.selection!, Number.NaN, Number.NaN),
        }
      : null,
    ...setCommands(state, controller, act),
    ...ruleCommands(state, controller),
    ...hostCommands(state, controller),
    act("labels", state.labels ? "Hide the names on the map" : "Show the names on the map", "labels", ready),
    ...colourCommands(state, controller, act, ready),
    act("theme", state.palette.scheme === "dark" ? "Day theme" : "Night theme", state.palette.scheme === "dark" ? "sun" : "moon", true),
  ].filter((c): c is Command => c !== null);
  const children: Command[] = (state.children?.items ?? []).map((item) => ({
    id: `child:${item.id}`,
    label: item.kind === Kind.Dir ? `${safeText(item.name)}/` : safeText(item.name),
    detail: formatFigure(item.allocated),
    icon: item.kind === Kind.Dir ? "open" : "file",
    shortcut: null,
    section: "Go to",
    run: () => {
      if (item.kind === Kind.Dir) void controller.navigateTo(item.id);
      else controller.select(item.id);
    },
  }));
  return [...actions, ...children];
}

/** The delete set: the toggle of the selection in its words, the delete of the place now, Undo, Clear and the delete of the set. */
function setCommands(
  state: AppState,
  controller: Controller,
  act: (id: Action, label: string, iconName: IconName, enabled: boolean) => Command | null,
): (Command | null)[] {
  const words = setMoveWords(state, shownPlace(state));
  const set = state.deleteSet;
  const on = canReview(state.status) && set !== null;
  const runs = removalPending(state);
  const stale = staleSetMap(state);
  // While a delete runs the commands stay in the list, off: the second column says so and a run only says why.
  const later = (c: Command | null, text = WAIT_TEXT): Command | null =>
    c && runs ? { ...c, waiting: true, shortcut: null, detail: AFTER_DELETE, run: () => controller.notify(text) } : c;
  const action = (id: string, label: string, run: () => void, iconName: IconName = "set"): Command => ({ id, label, detail: "", icon: iconName, shortcut: null, section: "Actions", run });
  const target = deleteCandidate(state);
  return [
    later(act("set", words ?? "", "set", words !== null && !stale)),
    later(act("delete", target ? `Delete ${safeText(target.name)} now…` : "", "delete", target !== null && !stale), WAIT_DELETE_TEXT),
    later(act("undo", "Undo the last change of the marks", "set", on)),
    on && set.places > 0 ? later(action("clear-set", "Unmark all", () => void controller.set.clear())) : null,
    on && state.status?.deleteEnabled && set.present > 0 && !isScanning(state) && !hasPausedMarks(set)
      ? later(state.sheet === "set"
        ? { ...action("delete-set", "Delete the marked items…", () => void controller.set.deleteAll(), "delete"),
            ...(marksPending(state) ? { disabled: true, detail: "Updating review…" } : {}) }
        : action("delete-set", "Review marked items before deleting…", () => controller.showSheet("set")), WAIT_DELETE_TEXT)
      : null,
  ];
}

const HOST_ICONS: Record<HostMove["kind"], IconName> = { open: "host", back: "back", close: "close", go: "host" };

/** Open an SSH host, back to this computer, close the host of the page, go to another open host. */
function hostCommands(state: AppState, controller: Controller): Command[] {
  return hostMoves(state).map((move) => ({
    id: move.kind === "go" ? `host:${move.id}` : `host-${move.kind}`,
    label: safeText(move.label),
    detail: safeText(move.detail),
    disabled: move.disabled,
    icon: HOST_ICONS[move.kind],
    shortcut: null,
    section: "Actions",
    run: () => controller.hosts.run(move),
  }));
}

function ruleCommands(state: AppState, controller: Controller): (Command | null)[] {
  if (!state.status?.rules) return [];
  const action = (id: string, label: string, run: () => void, iconName: IconName = "set"): Command => ({
    id,
    label,
    detail: "",
    icon: iconName,
    shortcut: null,
    section: "Actions",
    run,
  });
  return [
    action("recognized", "Show recognized items", () => controller.rules.openMatches(), "search"),
    action("reload-rules", "Reload rules", () => void controller.rules.reload(), "rescan"),
  ];
}

/**
 * Commands whose label has every word of the query; labels that start with
 * the query come first. An empty query lists the actions only.
 */
export function filterCommands(commands: readonly Command[], query: string): Command[] {
  const q = query.trim().toLowerCase();
  if (!q) return commands.filter((c) => c.section === "Actions");
  const words = q.split(/\s+/);
  const hits = commands.filter((c) => {
    const label = c.label.toLowerCase();
    return words.every((w) => label.includes(w));
  });
  const starts = (c: Command) => (c.label.toLowerCase().startsWith(q) ? 0 : 1);
  const ranked = hits
    .map((c, i) => ({ c, i }))
    .sort((a, b) => starts(a.c) - starts(b.c) || a.i - b.i)
    .map((x) => x.c);
  let children = 0;
  const kept = ranked.filter((c) => c.section === "Actions" || ++children <= MAX_CHILDREN);
  // One block per section, in the order of the best hit of each.
  const sections = [...new Set(kept.map((c) => c.section))];
  return sections.flatMap((section) => kept.filter((c) => c.section === section));
}

/** The server searches disk names. These local hits cover the aliases printed on this map. */
export function captionCommands(state: AppState, labels: readonly MapLabel[], controller: Controller): Command[] {
  const { current, layout } = state;
  if (!layout || state.sheet !== "disk" || layout.rootId !== current?.id || layout.scanId !== current.scanId) return [];
  return mapIndex(layout, labels)
    .filter((e) => e.isDir && e.name !== layout.labels.get(e.id))
    .map((e) => ({
      id: `caption:${layout.scanId}:${e.id}`,
      section: "On this map",
      label: e.name,
      detail: formatFigure(e.allocated),
      icon: "open",
      shortcut: null,
      run: () => controller.select(e.id),
    }));
}

export function mountCommands(
  root: HTMLElement,
  store: Store<AppState>,
  controller: Controller,
  toggleTheme: () => void,
  mac: boolean,
  labels?: () => readonly MapLabel[],
): void {
  const input = el("input", {
    class: "commands-input",
    attrs: {
      type: "text",
      placeholder: "Type a command or a name",
      role: "combobox",
      "aria-expanded": "true",
      "aria-controls": "commands-list",
      "aria-autocomplete": "list",
      autocomplete: "off",
      spellcheck: "false",
    },
  });
  const list = el("ul", { class: "commands-list", attrs: { id: "commands-list", role: "listbox", "aria-label": "Commands" } });
  const empty = el("p", { class: "commands-empty", text: "Nothing matches." });
  const box = el(
    "div",
    { class: "commands", attrs: { role: "dialog", "aria-modal": "true", "aria-label": "Commands" } },
    el("div", { class: "commands-field" }, icon("search"), input, el("kbd", { class: "commands-esc", text: "Esc" })),
    list,
    empty,
  );
  root.replaceChildren(box);
  let shown: Command[] = [];
  let active = 0;
  let opener: Element | null = null;
  let openFirstResult = false;
  const search = new SearchSession(
    (query, signal) => controller.searchNames(query, signal),
    (view) => {
      renderList(true);
      if (!openFirstResult || view.phase === "waiting" || view.phase === "slow") return;
      openFirstResult = false;
      // Enter while typing can only open a fresh disk result, never a command
      // that happened to appear while the server was answering.
      if (view.phase === "done" && store.get().commandsOpen) run(shown.findIndex((c) => c.section === "On this disk"));
    },
  );

  const close = () => controller.setCommandsOpen(false);
  const run = (i: number) => {
    const command = shown[i];
    if (!command || command.disabled) return;
    if (command.section !== "Actions") opener = mapFocusTarget(root.ownerDocument) ?? opener;
    close();
    command.run();
  };
  const mark = (i: number) => {
    active = Math.max(0, Math.min(shown.length - 1, i));
    if (!shown.length) input.removeAttribute("aria-activedescendant");
    list.querySelectorAll<HTMLElement>("[role=option]").forEach((node, j) => {
      node.setAttribute("aria-selected", String(j === active));
      if (j === active) {
        input.setAttribute("aria-activedescendant", node.id);
        node.scrollIntoView({ block: "nearest" });
      }
    });
  };
  /** keep: the active row stays the same row (answers that come while the owner moves). */
  const renderList = (keep = false) => {
    const before = keep ? shown[active]?.id : undefined;
    const found = foundCommands(search.current, controller, list.clientWidth, store.get().status?.rootPath ?? null, store.get());
    const commands = commandList(store.get(), controller, toggleTheme, store);
    if (labels && input.value.trim()) commands.push(...captionCommands(store.get(), labels(), controller));
    shown = [...filterCommands(commands, input.value), ...found.rows];
    if (search.current.phase === "done" && !found.rows.length && shown.some((c) => c.section === "On this map")) {
      found.lines.length = 0;
    }
    const nodes: HTMLElement[] = [];
    let section = "";
    shown.forEach((command, i) => {
      if (command.section !== section) {
        section = command.section;
        nodes.push(el("li", { class: "commands-section", text: section, attrs: { role: "presentation" } }));
      }
      const option = el(
        "li",
        { class: "commands-item", attrs: { role: "option", id: `command-${i}`, "data-index": String(i), "aria-selected": "false" } },
        el("span", { class: `menu-icon${command.icon === "delete" ? " is-delete" : ""}` }, icon(command.icon)),
        el("span", { class: "menu-label", text: command.label }),
        el("span", { class: "commands-detail", text: command.detail }),
        el("kbd", { class: "menu-key", text: command.shortcut ? shortcutLabel(command.shortcut, mac) : "" }),
      );
      if (command.disabled || command.waiting) option.setAttribute("aria-disabled", "true");
      if (command.cells) {
        option.classList.add("commands-found");
        option.replaceChildren(...command.cells());
      }
      nodes.push(option);
    });
    list.replaceChildren(...nodes, ...found.lines);
    found.fit(list);
    empty.hidden = shown.length > 0 || found.lines.length > 0 || search.current.phase === "waiting" || search.current.phase === "failed";
    const kept = before === undefined ? -1 : shown.findIndex((c) => c.id === before);
    mark(Math.max(0, kept));
  };

  input.addEventListener("input", () => {
    openFirstResult = false;
    search.setQuery(input.value);
    renderList();
  });
  input.addEventListener("keydown", (event) => {
    if (event.isComposing) return;
    if (event.key === "ArrowDown" || event.key === "ArrowUp") {
      event.preventDefault();
      openFirstResult = false;
      mark(active + (event.key === "ArrowDown" ? 1 : -1));
    } else if (event.key === "Enter") {
      event.preventDefault();
      const { phase } = search.current;
      if ((phase === "waiting" || phase === "slow") && (!shown[active] || shown[active].section === "On this disk")) {
        openFirstResult = true;
        return;
      }
      run(active);
    } else if (event.key === "Tab") {
      event.preventDefault();
    }
  });
  list.addEventListener("click", (event) => {
    openFirstResult = false;
    const option = (event.target as Element).closest<HTMLElement>("[data-index]");
    if (option) run(Number(option.dataset.index));
  });
  list.addEventListener("mousemove", (event) => {
    const option = (event.target as Element).closest<HTMLElement>("[data-index]");
    if (option && Number(option.dataset.index) !== active) mark(Number(option.dataset.index));
  });
  root.addEventListener("pointerdown", (event) => {
    if (!box.contains(event.target as Node)) close();
  });

  store.subscribe((state, prev) => {
    // Saving a preview can finish after the map and its commands are already visible.
    if (state.commandsOpen && prev.commandsOpen &&
        (state.deleteSet !== prev.deleteSet || canDeleteSet(state) !== canDeleteSet(prev) || removalPending(state) !== removalPending(prev) ||
         staleSetMap(state) !== staleSetMap(prev) || state.selection !== prev.selection || state.hosts !== prev.hosts ||
         state.layout !== prev.layout || state.status?.lastScanSaved !== prev.status?.lastScanSaved ||
         state.status?.sshSources !== prev.status?.sshSources || state.status?.sshBundleMissing !== prev.status?.sshBundleMissing)) renderList(true);
    if (state.commandsOpen === prev.commandsOpen) return;
    root.hidden = !state.commandsOpen;
    openFirstResult = false;
    search.reset();
    if (state.commandsOpen) {
      opener = document.activeElement;
      if (opener?.id === "commands" && !opener.matches(":focus-visible")) opener = mapFocusTarget(root.ownerDocument) ?? opener;
      input.value = "";
      renderList();
      input.focus();
    } else if (opener instanceof HTMLElement && opener.isConnected) {
      opener.focus({ preventScroll: true });
    }
  });
  root.hidden = true;
}
