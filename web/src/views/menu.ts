import type { Controller } from "../app/controller.ts";
import { removalPending, type AppState, type ContextMenu } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { mountChainMenu } from "./chainmenu.ts";
import { el } from "./dom.ts";
import { icon, type IconName } from "./icons.ts";
import { shortcutLabel, type Action } from "./keys.ts";
import { toolbarModel } from "./toolbar.ts";
import { hostMoves } from "../model/hosts.ts";
import { revealLabel } from "../model/platform.ts";
import { safeText } from "../format/names.ts";

export interface MenuItem {
  label: string;
  icon: IconName | null;
  /** Shown in the shortcut column. */
  shortcut: Action | null;
  disabled?: boolean;
  detail?: string;
  run: () => void;
}

/** What the overflow menu of the top bar needs besides the controller. */
export interface MoreContext {
  state: AppState;
  toggleTheme: () => void;
}

/** The overflow menu of a phone: Rescan and the toggles, which have no button there. */
export function moreItems(context: MoreContext, controller: Controller): MenuItem[] {
  const { state, toggleTheme } = context;
  const model = toolbarModel(state);
  const done = (run: () => void) => () => {
    controller.closeMenu();
    run();
  };
  const scan: MenuItem[] = !model.showsRescan
    ? []
    : model.stopsScan
      ? [{ label: "Stop the scan", icon: "stop", shortcut: null, run: done(() => void controller.cancelScan()) }]
      : [{ label: model.rescanLabel, icon: "rescan", shortcut: "rescan", disabled: !model.canRescan, run: done(() => void controller.rescan()) }];
  return [
    ...scan,
    { label: "Show Home", icon: "home", shortcut: "home", run: done(() => controller.showHome()) },
    {
      label: state.labels ? "Hide the names on the map" : "Show the names on the map",
      icon: "labels",
      shortcut: "labels",
      run: done(() => controller.toggleLabels()),
    },
    state.palette.scheme === "dark"
      ? { label: "Day theme", icon: "sun", shortcut: "theme", run: done(toggleTheme) }
      : { label: "Night theme", icon: "moon", shortcut: "theme", run: done(toggleTheme) },
    ...(state.status?.lastScanSaved
      ? [{ label: "Forget the last scan", icon: "rescan" as const, shortcut: null, run: done(() => void controller.forgetLastScan()) }]
      : []),
    { label: model.panelLabel, icon: "panel", shortcut: "panel", run: done(() => controller.togglePanel()) },
    ...hostMoves(state).map(
      (move): MenuItem => ({
        label: safeText(move.label),
        disabled: move.disabled,
        detail: move.detail ? safeText(move.detail) : undefined,
        icon: move.kind === "back" ? "back" : move.kind === "close" ? "close" : "host",
        shortcut: null,
        run: done(() => controller.hosts.run(move)),
      }),
    ),
  ];
}

export function menuItems(menu: Exclude<ContextMenu, { kind: "chain" }>, controller: Controller, more?: MoreContext): MenuItem[] {
  if (menu.kind === "more") return more ? moreItems(more, controller) : [];
  if (menu.kind === "group") return [
    {
      label: menu.folder === more?.state.current?.id ? "List items in this folder" : "Open containing folder",
      icon: "open", shortcut: null, run: () => controller.showGroupFolder(menu.folder),
    },
    { label: "Copy folder path", icon: "copy", shortcut: null, run: () => void controller.copyPath(menu.folder) },
  ];
  const items: MenuItem[] = [];
  if (menu.isDir) {
    items.push({
      label: "Open",
      icon: "open",
      shortcut: "open",
      run: () => {
        controller.closeMenu();
        void controller.navigateTo(menu.id);
      },
    });
  }
  if (controller.canReveal) {
    items.push({ label: revealLabel(more?.state.status), icon: "reveal", shortcut: "reveal", run: () => void controller.reveal(menu.id) });
  }
  items.push({ label: "Copy path", icon: "copy", shortcut: "copy", run: () => void controller.copyPath(menu.id) });
  return items;
}

/** Keeps a floating box inside the window. */
export function placeInside(
  at: { x: number; y: number },
  box: { width: number; height: number },
  view: { width: number; height: number },
  margin = 4,
): { left: number; top: number } {
  const left = Math.max(margin, Math.min(at.x, view.width - box.width - margin));
  const top = Math.max(margin, Math.min(at.y, view.height - box.height - margin));
  return { left, top };
}

export function mountMenu(
  box: HTMLElement,
  store: Store<AppState>,
  controller: Controller,
  mac: boolean,
  toggleTheme: () => void = () => {},
): void {
  let opener: Element | null = null;
  const chain = mountChainMenu(box, store, controller, mac);
  const close = () => {
    if (store.get().menu || controller.menuPending) controller.closeMenu();
  };
  // Dismissing a context menu consumes the whole pointer gesture, including
  // the click the browser dispatches after pointerup. A new press starts clean.
  let dismissing = false;
  document.addEventListener("pointerdown", (event) => {
    dismissing = false;
    const menu = store.get().menu;
    if (!box.isConnected || box.contains(event.target as Node)) return;
    // Nothing was visible to dismiss. Keep this press for the new target.
    if (!menu) return close();
    if (menu.kind !== "more" && event.button === 0 && !(mac && event.ctrlKey)) {
      dismissing = true;
      event.stopImmediatePropagation();
      event.preventDefault();
    }
    close();
  }, true);
  document.addEventListener("pointercancel", () => { dismissing = false; }, true);
  document.addEventListener("click", (event) => {
    if (!dismissing || event.detail === 0) return;
    dismissing = false;
    event.preventDefault();
    event.stopImmediatePropagation();
  }, true);
  window.addEventListener("blur", () => { dismissing = false; close(); });
  window.addEventListener("resize", close);
  box.addEventListener("keydown", (event) => {
    const buttons = [...box.querySelectorAll<HTMLButtonElement>("button:not(:disabled)")];
    const at = buttons.indexOf(document.activeElement as HTMLButtonElement);
    const move = { ArrowDown: 1, ArrowUp: buttons.length - 1 }[event.key];
    if (move !== undefined) {
      event.preventDefault();
      buttons[(at + move) % buttons.length]?.focus();
    } else if (event.key === "Home" || event.key === "End") {
      event.preventDefault();
      buttons[event.key === "Home" ? 0 : buttons.length - 1]?.focus();
    } else if (event.key === "Tab") {
      event.preventDefault();
      close();
    }
  });

  store.subscribe((state, prev) => {
    if (
      state.menu?.kind === "chain" &&
      state.menu === prev.menu &&
      (state.deleteSet !== prev.deleteSet ||
        state.status?.deleteEnabled !== prev.status?.deleteEnabled ||
        state.selection !== prev.selection ||
        removalPending(state) !== removalPending(prev))
    ) {
      chain.repaint(state);
    }
    if (state.menu === prev.menu && !(state.menu?.kind === "more" &&
        (state.hosts !== prev.hosts || state.status?.sshSources !== prev.status?.sshSources ||
          state.status?.sshBundleMissing !== prev.status?.sshBundleMissing))) return;
    const menu = state.menu;
    if (!menu) {
      // Asked before the rows go: a removed row takes the key with it.
      const had = box.contains(document.activeElement);
      box.hidden = true;
      box.replaceChildren();
      if (opener instanceof HTMLElement && had) opener.focus();
      return;
    }
    if (menu.kind === "chain") {
      if (prev.menu?.kind === "chain" && prev.menu.key === menu.key) return chain.update(menu);
      if (!prev.menu) opener = document.activeElement;
      return chain.open(menu);
    }
    box.classList.remove("is-chain");
    box.classList.toggle("is-more", menu.kind === "more");
    if (!prev.menu) opener = document.activeElement;
    const buttons = menuItems(menu, controller, { state, toggleTheme }).map((item) => {
      const button = el(
        "button",
        { class: "menu-item", attrs: { type: "button", role: "menuitem" } },
        el("span", { class: "menu-icon" }, item.icon ? icon(item.icon) : null),
        el("span", { class: "menu-label", text: item.label }),
        item.detail && el("span", { class: "menu-detail", text: item.detail }),
        el("kbd", { class: "menu-key", text: item.shortcut ? shortcutLabel(item.shortcut, mac) : "" }),
      );
      button.disabled = item.disabled ?? false;
      button.addEventListener("click", () => {
        if (box.contains(button) && store.get().menu === menu) item.run();
      });
      return button;
    });
    const heading = menu.kind === "group" ? [el("div", { class: "menu-group-title", text: "Small items" })] : [];
    box.replaceChildren(...heading, ...buttons);
    box.hidden = false;
    const place = placeInside(
      { x: menu.x, y: menu.y },
      { width: box.offsetWidth, height: box.offsetHeight },
      { width: window.innerWidth, height: window.innerHeight },
    );
    box.style.transform = `translate(${Math.round(place.left)}px, ${Math.round(place.top)}px)`;
    buttons.find((b) => !b.disabled)?.focus({ preventScroll: true });
  });
}
