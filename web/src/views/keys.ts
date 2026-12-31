import type { Controller } from "../app/controller.ts";
import { hasTree, removalPending, type AppState } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { modalOpen } from "./modal.ts";
import { safeText } from "../format/names.ts";
import { hostWaiting } from "../model/hosts.ts";
import { keyTarget } from "../model/keytarget.ts";
import { driveReviewTarget } from "../model/drivereview.ts";
import { shortcutKey } from "./layoutkey.ts";
import { deleteCandidate } from "./placemodel.ts";
import { setTarget, WAIT_DELETE_TEXT } from "./setmodel.ts";

export type Action =
  | "commands"
  | "up"
  | "open"
  | "reveal"
  | "rescan"
  | "copy"
  | "panel"
  | "theme"
  | "labels"
  | "colour"
  | "widen"
  | "narrow"
  | "set"
  | "undo"
  | "deeper"
  | "home"
  | "sheet1"
  | "sheet2"
  | "delete";
export type KeyAction = Action | "escape" | null;

interface Shortcut {
  /** `KeyboardEvent.key`, lower case for letters; letters and digits are compared by `shortcutKey`. */
  key: string;
  mod?: boolean;
  shift?: boolean;
  alt?: boolean;
}

export const SHORTCUTS: Record<Action, Shortcut> = {
  commands: { key: "k", mod: true },
  up: { key: "Backspace" },
  open: { key: "Enter" },
  reveal: { key: "r" },
  rescan: { key: "r", shift: true },
  copy: { key: "c" },
  panel: { key: "p" },
  theme: { key: "t" },
  labels: { key: "l" },
  colour: { key: "a" },
  widen: { key: "ArrowUp" },
  narrow: { key: "ArrowDown" },
  set: { key: "m" },
  undo: { key: "z", mod: true },
  deeper: { key: "ArrowRight" },
  home: { key: "h" },
  sheet1: { key: "1" },
  sheet2: { key: "2" },
  delete: { key: "Backspace", mod: true },
};

type KeyInput = Pick<KeyboardEvent, "key" | "code" | "altKey" | "metaKey" | "ctrlKey" | "shiftKey">;

function matches(event: KeyInput, shortcut: Shortcut, mac: boolean): boolean {
  if (shortcutKey(event) !== shortcut.key) return false;
  const mod = mac ? event.metaKey : event.ctrlKey;
  const otherMod = mac ? event.ctrlKey : event.metaKey;
  return (
    mod === !!shortcut.mod && !otherMod && event.shiftKey === !!shortcut.shift && event.altKey === !!shortcut.alt
  );
}

export function keyAction(event: KeyInput, mac = false): KeyAction {
  if (event.key === "Escape") return "escape";
  if (event.key === "ArrowUp" && event.altKey && !event.metaKey && !event.ctrlKey) return "up";
  if (event.key === "ArrowLeft" && !event.altKey && !event.metaKey && !event.ctrlKey && !event.shiftKey) return "up";
  for (const [action, shortcut] of Object.entries(SHORTCUTS) as [Action, Shortcut][]) {
    if (matches(event, shortcut, mac)) return action;
  }
  return null;
}

const MAC_KEYS: Record<string, string> = { Backspace: "⌫", Enter: "↩", ArrowUp: "↑", ArrowDown: "↓", ArrowRight: "→" };
const PC_KEYS: Record<string, string> = { ArrowUp: "Up", ArrowDown: "Down", ArrowRight: "Right" };

/** The shortcut as the platform writes it: "⌘K" and "⇧R" on a Mac, "Ctrl+K" and "Shift+R" elsewhere. */
export function shortcutLabel(action: Action, mac: boolean): string {
  const s = SHORTCUTS[action];
  const key = s.key.length === 1 ? s.key.toUpperCase() : s.key;
  if (mac) return `${s.alt ? "⌥" : ""}${s.shift ? "⇧" : ""}${s.mod ? "⌘" : ""}${MAC_KEYS[key] ?? key}`;
  return [s.mod && "Ctrl", s.alt && "Alt", s.shift && "Shift", PC_KEYS[key] ?? key].filter(Boolean).join("+");
}

/** The value of `aria-keyshortcuts` for an action. */
export function ariaShortcut(action: Action, mac: boolean): string {
  const s = SHORTCUTS[action];
  const key = s.key.length === 1 ? s.key.toUpperCase() : s.key;
  return [s.mod && (mac ? "Meta" : "Control"), s.alt && "Alt", s.shift && "Shift", key].filter(Boolean).join("+");
}

export function isMac(nav: Pick<Navigator, "platform" | "userAgent"> = navigator): boolean {
  return /mac|iphone|ipad/i.test(nav.platform || nav.userAgent);
}

/** Runs an action of the shortcut table or the command list. */
export function runAction(action: Action, store: Store<AppState>, controller: Controller, toggleTheme: () => void): void {
  if (store.get().driveReview) return;
  switch (action) {
    case "commands":
      controller.setCommandsOpen(!store.get().commandsOpen);
      break;
    case "up":
      void controller.goUp();
      break;
    case "open":
      void controller.openSelection();
      break;
    case "reveal":
      void controller.reveal();
      break;
    case "rescan":
      if (!hostWaiting(store.get())) void controller.rescan();
      break;
    case "copy":
      void controller.copyPath();
      break;
    case "panel":
      controller.togglePanel();
      break;
    case "theme":
      toggleTheme();
      break;
    case "labels":
      controller.toggleLabels();
      break;
    case "colour":
      controller.toggleColour();
      break;
    case "widen":
      controller.widen();
      break;
    case "narrow":
      controller.narrow();
      break;
    case "set":
      void controller.set.toggle(setTarget(store.get()));
      break;
    case "undo":
      void controller.set.undo();
      break;
    case "deeper":
      void controller.deeper();
      break;
    case "home":
      controller.showHome();
      break;
    case "sheet1":
      controller.showSheet("disk");
      break;
    case "sheet2":
      controller.showSheet("set");
      break;
    case "delete": {
      const target = deleteCandidate(store.get());
      if (target && removalPending(store.get())) return controller.notify(WAIT_DELETE_TEXT);
      if (target) void controller.itemDelete.start(target.id);
      break;
    }
  }
}

/**
 * Backspace with a selection, or Delete, asks for a delete the page does not
 * do on a plain key: it says the key that starts it. Null: the key keeps its
 * own action (Backspace goes up).
 */
export function deleteHint(state: AppState, key: string, mac: boolean): string | null {
  if (key !== "Backspace" && key !== "Delete") return null;
  if (key === "Backspace" && state.selection === null) return null;
  const target = deleteCandidate(state);
  if (target && removalPending(state)) return WAIT_DELETE_TEXT;
  return target ? `To delete ${safeText(target.name)}, press ${shortcutLabel("delete", mac)}` : null;
}

/** The focus lets Up and Down go to the map: nothing focused, the page, or a control of the map, the path line or the chain. */
export function mapKeyFocus(origin: Element | null): boolean {
  if (!origin || origin === document.body || origin === document.documentElement) return true;
  // Lists, fields, splitters and modal surfaces own their arrows. A toolbar
  // button can retain focus after a pointer click without owning Up or Down.
  return !!origin.closest?.("#map, #path, .topbar, .rail, .place, .status, .sheet-switch") &&
    !origin.closest?.("input, textarea, select, [contenteditable], [role=listbox], [role=menu], [role=dialog], [role=separator]");
}

/** The surface accepts focus programmatically, without introducing another tab stop. */
export function mapFocusTarget(doc: Document): HTMLElement | null {
  return doc.querySelector<HTMLElement>("#map > .map-surface[tabindex]");
}

// Map keys should not turn a pointer click into keyboard focus on the
// last button. Lists and fields retain their local keyboard navigation.
function focusAfterMapKey(origin: Element | null): void {
  if (origin?.closest?.("button") && mapKeyFocus(origin)) {
    mapFocusTarget(origin.ownerDocument)?.focus({ preventScroll: true });
  }
}

function plainKey(event: KeyInput): boolean {
  return !event.altKey && !event.metaKey && !event.ctrlKey && !event.shiftKey;
}

export type EscapeStep = "commands" | "host" | "menu" | "matches" | "whatis" | "panel" | "selection" | "none";

/**
 * What Escape does first: the top layer goes before what lies under it. An
 * open drawer (or a bottom sheet above the peek) closes before the
 * selection is cleared; the docked panel is part of the page and stays.
 */
export function escapeStep(
  state: Pick<AppState, "commandsOpen" | "menu" | "matchesOpen" | "whatIsOpen" | "panelOpen" | "shell"> & Partial<Pick<AppState, "hostDialog">>,
  inField: boolean,
  menuPending = false,
): EscapeStep {
  if (state.commandsOpen) return "commands";
  if (state.hostDialog) return "host";
  if (state.menu) return "menu";
  if (state.matchesOpen) return "matches";
  if (state.whatIsOpen) return "whatis";
  if (menuPending) return "menu";
  if (state.panelOpen && (state.shell === "drawer" || state.shell === "sheet")) return "panel";
  return inField ? "none" : "selection";
}

export function bindKeys(
  target: Window,
  store: Store<AppState>,
  controller: Controller,
  toggleTheme: () => void,
  mac: boolean,
): void {
  target.addEventListener("keydown", (event) => {
    if (store.get().phase === "no-token" || store.get().driveReview) return;
    const action = keyAction(event, mac);
    const plainDelete = event.key === "Delete" && plainKey(event);
    if (controller.menuPending && action !== "escape" && !["Alt", "Control", "Meta", "Shift"].includes(event.key)) {
      controller.closeMenu();
    }
    if (action === null && !plainDelete) return;
    const origin = event.target as Element | null;
    const inField = !!origin?.closest?.("input, textarea, select, [contenteditable]");
    const state = store.get();
    // Tab can reach a different machine before Enter switches to it. Never send
    // a map action (including Undo) to the source behind that focused button.
    if (origin?.closest?.(".rail-source:not(.is-current)") &&
        action !== "escape" && action !== "commands" && action !== "home" && action !== "theme") return;
    if (state.homeOpen && !modalOpen() && !state.hostDialog) {
      // Enter and Space activate the focused link or button. No edit, delete
      // or navigation shortcut may reach the map under this page.
      if (inField || action === "open" || !action) return;
      event.preventDefault();
      if (state.switchingRoot) return;
      if (action === "escape") controller.showSheet(state.sheet);
      else if (action === "theme" || action === "sheet1" || (action === "sheet2" && hasTree(state))) {
        runAction(action, store, controller, toggleTheme);
      }
      return;
    }
    if (action === "escape") {
      switch (escapeStep(store.get(), inField, controller.menuPending)) {
        case "commands":
          controller.setCommandsOpen(false);
          break;
        case "host":
          controller.hosts.closeDialog();
          break;
        case "menu":
          controller.closeMenu();
          break;
        case "matches":
          controller.rules.closeMatches();
          break;
        case "whatis":
          controller.setWhatIsOpen(false);
          break;
        case "panel":
          controller.setPanelOpen(false);
          break;
        case "selection":
          focusAfterMapKey(origin);
          if (store.get().keyFocus !== null) controller.setKeyFocus(null);
          controller.select(null);
          break;
      }
      return;
    }
    if (action === "commands") {
      event.preventDefault();
      // The box would sit under the overlay, inert.
      if (!modalOpen()) runAction(action, store, controller, toggleTheme);
      return;
    }
    // Plain keys belong to text fields, buttons and menus that have focus.
    if (inField || store.get().commandsOpen || store.get().menu || store.get().matchesOpen || store.get().hostDialog) return;
    if (action === "open" && origin?.closest?.("button, a, [role=option]")) return;
    // An arrow that a focused control used (the panel edge) is not a map key.
    if (event.key.startsWith("Arrow") && event.defaultPrevented) return;
    // Up and Down move the selection only while the focus is on the map, the path line, the chain or the page.
    if ((action === "widen" || action === "narrow") && !mapKeyFocus(origin)) return;
    const hint = action === "up" || plainDelete ? deleteHint(store.get(), event.key, mac) : null;
    if (hint !== null) {
      event.preventDefault();
      controller.notify(hint);
      return;
    }
    if (action === null) return;
    event.preventDefault();
    if (action === "set" && event.repeat) return;
    focusAfterMapKey(origin);
    // M and Mod+Backspace act on the selection, else on the item under the pointer, else on the shown folder (keyTarget).
    if (action === "set" || action === "delete") {
      const target = keyTarget(store.get());
      // A block of small items, or a block whose details are on the way: the key does nothing.
      if (!target) return;
      if (action === "set" && target.from === "selection" && driveReviewTarget(store.get())) {
        // Only the explicit button inside the review may submit the mark.
        controller.set.reviewDriveFolder(target.id);
        return;
      }
      if (target.from === "pointer") {
        if (action === "set") controller.markKeyTarget();
        else void controller.deleteKeyTarget();
        return;
      }
    }
    runAction(action, store, controller, toggleTheme);
  });
}
