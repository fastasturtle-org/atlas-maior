import { Kind } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { formatSize } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { canLeaveMap, currentScan, homeState, isNewPlaces, placesNotice, switchSafe, type Place, type Places } from "../model/home.ts";
import { hostMoves } from "../model/hosts.ts";
import { nativePath } from "../model/platform.ts";
import { hasTree, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { byId, el, setText } from "./dom.ts";
import { icon, type IconName } from "./icons.ts";
import { modalOpen } from "./modal.ts";

function heading(text: string): HTMLElement {
  return el("h2", { class: "home-label", text });
}

function action(label: string | HTMLElement, sign: IconName, run: () => void): HTMLButtonElement {
  const button = el("button", { class: "home-action", attrs: { type: "button" } }, icon(sign), label);
  button.addEventListener("click", run);
  return button;
}

// A snapshot can reorder its rows. Never restore keyboard focus by the old
// index: pressing Enter after a failed open could then choose a different folder.
const focusKeys = new WeakMap<Element, string>();

// Only the shell resolves a destination. Neither the label nor a local path
// belongs in the address, even when it looks like a valid URL.
function link(generation: number, command: string, css: string, path?: string): HTMLAnchorElement {
  const a = el("a", {
    class: css,
    attrs: { "data-place-action": command, href: `/.maior/places/${generation}/${command}`, draggable: "false" },
  });
  focusKeys.set(a, JSON.stringify([command.split("/")[0], path]));
  return a;
}

function placeRow(snapshot: Places, p: Place, i: number, recent: boolean): HTMLElement {
  const path = safeText(p.path);
  const a = link(snapshot.generation, `${recent ? "recent" : "place"}/${i}`, "home-row", p.path);
  a.title = path;
  const name = safeText(p.name);
  const text = el("span", { class: "home-entry" });
  if (recent) {
    // Let long parent paths give way before the folder name.
    const split = path.endsWith(name) ? path.length - name.length : 0;
    text.append(el("bdi", { class: "home-parent", text: path.slice(0, split), attrs: { dir: "ltr" } }),
      el("bdi", { text: path.slice(split), attrs: { dir: "ltr" } }));
  } else {
    text.append(el("bdi", { text: name || path }));
    if (name && name !== path) text.append(el("bdi", { class: "home-detail", text: path, attrs: { dir: "ltr" } }));
  }
  a.append(icon(p.kind === "folder" ? "open" : p.kind), text);
  return a;
}

/** All native locations come from the desktop window, including its scope and recent history. */
function desktopLists(snapshot: Places): HTMLElement[] {
  const places = el("section", { class: "home-places" }, heading("Locations"),
    ...snapshot.places.map((p, i) => placeRow(snapshot, p, i, false)));
  const title = el("div", { class: "home-list-head" }, heading("Recent folders"));
  const recent = el("section", { class: "home-recent" }, title);
  if (snapshot.recent.length) {
    const clear = link(snapshot.generation, "clear", "home-clear");
    clear.textContent = "Clear";
    clear.setAttribute("aria-label", "Clear recent folders");
    title.append(clear);
    recent.append(...snapshot.recent.map((p, i) => placeRow(snapshot, p, i, true)));
  } else {
    recent.append(el("p", { class: "home-empty", text: "No recent folders" }));
  }
  return snapshot.places.length ? [places, recent] : [recent];
}

/** A terminal session may offer navigation only within the scan it already serves. */
function browserList(state: AppState, controller: Controller): HTMLElement[] {
  const folders = state.children;
  if (!hasTree(state) || !state.current || folders?.dirId !== state.current.id) return [];
  const entries = folders.items.filter((item) => item.kind === Kind.Dir && !item.notEntered).slice(0, 8);
  if (!entries.length) return [];
  const list = el("section", { class: "home-folders" }, heading("Folders on the map"));
  if (state.current.path !== state.status?.rootPath) {
    list.append(el("bdi", { class: "home-folder-path", text: safeText(nativePath(state.current.path, state.status)), attrs: { dir: "ltr" } }));
  }
  for (const item of entries) {
    const button = action(safeText(item.name), "open", () => {
      controller.showSheet("disk");
      void controller.navigateTo(item.id);
    });
    button.append(el("span", { class: "home-size", text: formatSize(item.allocated) }));
    list.append(button);
  }
  return [list];
}

export function mountHome(page: HTMLElement, store: Store<AppState>, controller: Controller, signal: AbortSignal): void {
  const app = byId(page, "app");
  const home = byId(app, "home-page");
  const mapParts = app.querySelectorAll<HTMLElement>(".topbar, #delete-log, #body, #status");
  const brand = app.querySelector<HTMLElement>(".folio-brand")!.cloneNode(true) as HTMLElement;
  brand.className = "home-brand";
  brand.querySelector("clipPath")!.id = "maior-home-sail";
  brand.querySelector("[clip-path]")!.setAttribute("clip-path", "url(#maior-home-sail)");
  const commands = el("div", { class: "home-commands" });
  const title = heading("Current scan");
  const path = el("bdi", { class: "home-current-path", attrs: { dir: "ltr" } });
  const stats = el("span", { class: "home-summary" });
  const current = el("button", { class: "home-current", attrs: { type: "button", id: "home-current" } },
    icon("map"), el("span", { class: "home-current-info" }, path, stats),
    el("span", { class: "home-return" }, "Return to map", icon("chevron")));
  current.addEventListener("click", () => controller.showSheet("disk"));
  const review = action("To delete", "set", () => controller.showSheet("set"));
  const message = el("p", { class: "home-message", attrs: { role: "status" } });
  const scope = el("p", { class: "home-detail home-scope", text: "Opening a different local folder closes the SSH connections in this window." });
  const lists = el("div", { class: "home-lists" });
  const hosts = el("div", { class: "home-hosts" });
  const content = el("div", { class: "home-inner" },
    el("div", { class: "home-head" }, brand, commands),
    el("section", { class: "home-now" }, el("div", { class: "home-list-head" }, title, review), current),
    message, scope, lists, hosts);
  home.replaceChildren(content);
  let snapshot: Places | null = null;
  let previous: Places | null | undefined;
  let hostKey = "";
  let wasSafe = false;
  let restoreFocus: string | undefined;

  const render = (s: AppState, prev?: AppState) => {
    const open = s.homeOpen;
    const safe = switchSafe(s);
    // The SSH modal already holds the whole app inert. Preserve its opener
    // so focus can return there synchronously when the modal closes.
    const enabled = (safe || !!s.hostDialog) && !s.switchingRoot;
    const entering = open && !prev?.homeOpen;
    app.dataset.homeState = homeState(s.status);
    app.dataset.homeOpen = String(open);
    app.dataset.switchSafe = String(safe);
    if (!prev || open !== prev.homeOpen) {
      restoreFocus = undefined;
      home.hidden = !open;
      for (const part of mapParts) part.inert = open;
      if (!open && prev?.homeOpen && s.phase !== "no-token") {
        const tab = app.querySelector<HTMLElement>(`.rail-tab[data-sheet="${s.sheet}"]`);
        const focus = s.shell === "sheet" ? app.querySelector<HTMLElement>("#map > .map-surface") : tab;
        focus?.focus({ preventScroll: true });
      }
    }
    if (!open) return;
    const scan = currentScan(s);
    setText(path, scan.path);
    path.title = scan.path;
    setText(title, scan.label);
    setText(stats, scan.summary);
    stats.hidden = !scan.summary;
    setText(message, placesNotice(s, snapshot) || s.notice || "");
    scope.hidden = !snapshot || !s.hosts.length;
    message.classList.toggle("is-error", !!snapshot?.error);
    current.disabled = review.disabled = s.switchingRoot;
    review.hidden = s.shell !== "sheet" || !hasTree(s);
    const refreshed = snapshot !== previous;
    if (refreshed || entering || (!snapshot && s.children !== prev?.children)) {
      const active = document.activeElement;
      if (active && home.contains(active)) restoreFocus ??= focusKeys.get(active);
      previous = snapshot;
      commands.replaceChildren();
      if (snapshot) {
        const browse = link(snapshot.generation, "browse", "home-browse");
        browse.append(icon("open"), "Open Folder…");
        commands.append(browse);
      }
      lists.replaceChildren(...(snapshot ? desktopLists(snapshot) : browserList(s, controller)));
    }
    const moves = hostMoves(s).filter((m) => m.kind !== "close");
    const key = JSON.stringify(moves);
    if (hostKey !== key) {
      hostKey = key;
      hosts.replaceChildren(...moves.map((m) => {
        const label = safeText(m.label);
        const path = m.kind === "go" ? safeText(m.detail) : "";
        const text = path ? el("span", {}, label, " · ", el("bdi", { text: path, attrs: { dir: "ltr" } })) : label;
        const button = action(text, m.kind === "back" ? "back" : "host", () => controller.hosts.run(m));
        if (path) button.title = `${label} · ${path}`;
        if (!m.disabled) return button;
        button.disabled = true;
        button.setAttribute("aria-describedby", "home-ssh-note");
        return el("div", {}, button, el("span", { class: "home-detail", text: m.detail, attrs: { id: "home-ssh-note" } }));
      }));
    }
    if (refreshed || entering || enabled !== wasSafe) {
      for (const group of [commands, hosts, lists]) group.inert = !enabled;
      wasSafe = enabled;
    }
    if (entering) {
      home.scrollTop = 0;
      const first = enabled ? commands.querySelector("a") : null;
      (first ?? current).focus({ preventScroll: true });
    } else if (refreshed && enabled && restoreFocus) {
      const matching = [...home.querySelectorAll("a")].filter((a) => focusKeys.get(a) === restoreFocus);
      const target = matching.length === 1 ? matching[0]! : current;
      target.focus({ preventScroll: true });
      target.scrollIntoView({ block: "nearest", inline: "nearest" });
      restoreFocus = undefined;
    }
  };

  home.addEventListener("click", (event) => {
    const a = (event.target as Element).closest("a[data-place-action]");
    if (!a) return;
    if (!switchSafe(store.get()) || store.get().switchingRoot || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) {
      event.preventDefault();
      return;
    }
    restoreFocus = focusKeys.get(a);
  });
  home.addEventListener("auxclick", (event) => event.preventDefault());
  window.addEventListener("maior:places", (event) => {
    const next: unknown = (event as CustomEvent).detail;
    if (!isNewPlaces(next, snapshot?.generation ?? 0)) return;
    snapshot = next;
    const before = store.get();
    store.update({ switchingRoot: !!next.busy });
    if (before === store.get()) render(before, before);
  }, { signal });
  window.addEventListener("maior:home", () => {
    if (!modalOpen()) controller.showHome();
  }, { signal });
  window.addEventListener("maior:resume", () => {
    const state = store.get();
    if (modalOpen() || state.switchingRoot || !canLeaveMap(state)) return;
    // Both a CLI reopen and choosing the current local root on Home address
    // this computer. Switching sheets alone would keep the SSH tree.
    if (state.tree !== null) controller.hosts.showSheet(null, "disk");
    else controller.showSheet("disk");
  }, { signal });
  signal.addEventListener("abort", () => {
    snapshot = previous = null;
    home.replaceChildren();
  }, { once: true });
  store.subscribe((state, prev) => {
    if (changed(state, prev, "homeOpen", "switchingRoot", "pendingMarks", "driveReview", "phase", "status", "remote", "hosts", "hostDialog",
        "matchesOpen", "commandsOpen", "menu", "shell", "deletion", "setDeletion", "current", "children", "notice")) render(state, prev);
  });
  render(store.get());
}
