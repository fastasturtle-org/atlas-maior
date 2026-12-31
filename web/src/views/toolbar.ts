import { canReview } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { hostName, isScanning, type AppState } from "../state/app-state.ts";
import { hostWaiting } from "../model/hosts.ts";
import { hasPausedMarks } from "../model/setstate.ts";
import { nativePath } from "../model/platform.ts";
import { changed, type Store } from "../state/store.ts";
import { ariaShortcut, shortcutLabel, type Action } from "./keys.ts";
import { findOff } from "./livemap.ts";
import { displayName, safeText } from "../format/names.ts";
import { formatFigure, plural } from "../format/format.ts";
import { setText } from "./dom.ts";

/** The top row: map controls, Rescan, Find; the panel button in the drawer layout and the overflow menu of a phone (Rescan is in it there). */
export interface ToolbarButtons {
  up?: HTMLButtonElement;
  root?: HTMLButtonElement;
  review?: HTMLButtonElement;
  rescan: HTMLButtonElement;
  commands: HTMLButtonElement;
  panel: HTMLButtonElement;
  /** The overflow menu of a phone: Rescan and the toggles. */
  more: HTMLButtonElement;
}

export interface ToolbarModel {
  canGoUp: boolean;
  /** Rescan of the overflow menu; while a scan runs it is Stop. */
  canRescan: boolean;
  /** The Rescan button of the top row: off while a scan runs, as the command; Stop is in the edition line. */
  rescanButton: boolean;
  /** No Rescan at all (button, menu, command, key) while a host tree shows its connection sheet. */
  showsRescan: boolean;
  rescanLabel: string;
  stopsScan: boolean;
  panelLabel: string;
  panelPressed: boolean;
}

export function toolbarModel(state: AppState): ToolbarModel {
  const scanning = isScanning(state);
  const ready = state.phase === "ready";
  const shows = !hostWaiting(state);
  return {
    canGoUp: ready && (state.current?.ancestors.length ?? 0) > 0,
    canRescan: shows && state.status !== null,
    rescanButton: shows && state.status !== null && !scanning,
    showsRescan: shows,
    rescanLabel: scanning ? "Stop" : "Rescan",
    stopsScan: scanning,
    panelLabel: state.panelOpen ? "Hide the side panel" : "Show the side panel",
    panelPressed: state.panelOpen,
  };
}

/** Writes the action name and its shortcut into the hint and the accessible properties of a button. */
export function describeButton(button: HTMLElement, label: string, action: Action, mac: boolean): void {
  button.title = `${label} (${shortcutLabel(action, mac)})`;
  button.setAttribute("aria-label", label);
  button.setAttribute("aria-keyshortcuts", ariaShortcut(action, mac));
}

export function mountToolbar(
  buttons: ToolbarButtons,
  store: Store<AppState>,
  controller: Controller,
  mac: boolean,
): void {
  buttons.up?.addEventListener("click", () => void controller.goToParent());
  buttons.root?.addEventListener("click", () => {
    const root = store.get().current?.ancestors[0];
    if (root) void controller.navigateTo(root.id);
  });
  buttons.review?.addEventListener("click", () => controller.showSheet("set"));
  buttons.rescan.addEventListener("click", () => void controller.rescan());
  buttons.commands.addEventListener("click", () => controller.setCommandsOpen(true));
  buttons.panel.addEventListener("click", () => controller.togglePanel());
  // A press on the button while its menu is open closes the menu (outside press) and must not open it again.
  let moreWasOpen = false;
  buttons.more.addEventListener("pointerdown", () => (moreWasOpen = store.get().menu?.kind === "more"));
  buttons.more.addEventListener("click", () => {
    if (moreWasOpen) return void (moreWasOpen = false);
    const box = buttons.more.getBoundingClientRect();
    controller.openMoreMenu(box.right, box.bottom + 4);
  });
  buttons.more.title = "More";
  buttons.more.setAttribute("aria-label", "More");
  describeButton(buttons.rescan, "Rescan", "rescan", mac);
  describeButton(buttons.commands, "Find an item or a command", "commands", mac);
  const commandsKey = buttons.commands.querySelector("kbd");
  if (commandsKey) commandsKey.textContent = shortcutLabel("commands", mac);

  const render = (state: AppState) => {
    const model = toolbarModel(state);
    if (buttons.root) {
      const path = state.phase === "no-token" ? "" : nativePath(state.status?.rootPath ?? "", state.status);
      const host = hostName(state);
      const text = safeText(host ? `${host}:${path}` : path);
      buttons.root.hidden = !path;
      buttons.root.disabled = !model.canGoUp || state.sheet !== "disk";
      buttons.root.title = buttons.root.disabled ? `Scanned folder · ${text}` : `Return to scanned folder · ${text}`;
      setText(buttons.root.querySelector("bdi")!, text);
    }
    if (buttons.review) {
      const set = state.deleteSet;
      buttons.review.hidden = state.sheet !== "disk" || state.phase !== "ready" || !canReview(state.status) || !set?.places;
      if (!buttons.review.hidden && set) {
        const deleteLabel = buttons.review.querySelector<HTMLElement>(".review-label span");
        const paused = hasPausedMarks(set);
        if (deleteLabel) deleteLabel.hidden = !state.status?.deleteEnabled || paused;
        const sum = paused ? "Paused" : formatFigure(set.allocated);
        const label = paused ? "Review paused marks in To delete" : `Review ${plural(set.places, "marked item", "marked items")} · ${sum} in To delete`;
        buttons.review.title = label;
        buttons.review.setAttribute("aria-label", label);
        setText(buttons.review.querySelector("b")!, sum);
      }
    }
    if (buttons.up) {
      const parent = state.current?.ancestors.at(-1);
      buttons.up.hidden = !model.canGoUp || state.sheet !== "disk";
      const label = parent ? `Open parent folder · ${displayName(parent.name, state.current!.ancestors.length === 1)}` : "Open parent folder";
      buttons.up.title = label;
      buttons.up.setAttribute("aria-label", label);
    }
    // Find keeps its box while it rests, so nothing in the top row moves.
    buttons.commands.disabled = findOff(state);
    buttons.rescan.disabled = !model.rescanButton;
    buttons.rescan.hidden = !model.showsRescan;
    describeButton(buttons.panel, model.panelLabel, "panel", mac);
    buttons.panel.setAttribute("aria-pressed", String(model.panelPressed));
    buttons.more.setAttribute("aria-expanded", String(state.menu?.kind === "more"));
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "phase", "current", "sheet", "status", "deleteSet", "panelOpen", "menu", "layout", "live", "tree", "remote")) render(state);
  });
  render(store.get());
}
