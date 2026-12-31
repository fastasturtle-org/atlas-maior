import type { ReadError, ScanStatus } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { formatCount, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { systemMount } from "../model/cross.ts";
import { hostWaiting } from "../model/hosts.ts";
import { nativePath, scannerSystem } from "../model/platform.ts";
import { hostName, removalPending, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";
import { createModal } from "./modal.ts";

interface Access {
  title: string;
  root: string;
  error: string | null;
  advice: string;
  mac: boolean;
  errors: number;
  denied?: number;
  issues: ReadError[];
  skipped: number;
  mounts: { id: number; path: string; note: string }[];
}

function displayed(path: string, status: ScanStatus): string {
  return safeText(nativePath(path, status));
}

export function scanAccess(state: AppState): Access | null {
  const s = state.status;
  if (!s || state.phase === "no-token" || state.phase === "connecting" || s.state === "scanning" || hostWaiting(state)) return null;
  const errors = s.ready?.errors ?? 0;
  const skipped = s.ready?.notEntered?.count ?? 0;
  const failed = s.state === "failed" || !!s.error;
  if (!failed && !errors && !skipped) return null;
  const host = hostName(state) ?? s.remote?.host;
  const remote = !!host || state.tree !== null;
  const system = scannerSystem(s);
  const local = {
    Windows: "Check that you can open the folder in File Explorer.",
    macOS: "Check that you can open the folder in Finder.",
    Linux: "Check that your account can list and enter the folder.",
  };
  return {
    title: failed ? (s.ready ? "Rescan failed" : "Folder access") : "Partial map",
    root: (host ? safeText(host) + ":" : "") + displayed(s.rootPath, s),
    error: failed ? safeText(s.error || "The folder could not be scanned.") : null,
    advice: remote
      ? "Check access for the SSH account on the host. To use another folder, reconnect with its path on that host."
      : local[system] + (failed ? " To choose another folder, reopen Atlas Maior." : ""),
    mac: !remote && s.system === "macOS" && (failed || !!s.ready?.denied || !!s.ready?.readErrors?.some((i) => i.denied)),
    errors,
    denied: s.ready?.denied,
    issues: (s.ready?.readErrors ?? []).map((issue) => ({ ...issue, path: displayed(issue.path, s) })),
    skipped,
    mounts: (s.ready?.notEntered?.items ?? []).map((mount) => ({
      id: mount.id, path: displayed(mount.path, s),
      note: system === "Windows" ? "" : systemMount(mount.path, system === "Linux")?.short ?? "",
    })),
  };
}

function heading(total: number, shown: number, singular: string, multiple: string): string {
  const all = plural(total, singular, multiple);
  return shown > 0 && shown < total ? `First ${formatCount(shown)} of ${all}` : all;
}

function pathLine(path: string): HTMLElement {
  const line = el("bdi", { attrs: { dir: "ltr" } });
  for (const part of path.split(/(?<=[\\/])/)) {
    if (line.firstChild) line.append(el("wbr"));
    line.append(part);
  }
  return line;
}

function disclosure(label: string, content: HTMLElement, className: string, expanded = false): HTMLButtonElement {
  const button = el("button", { class: className, attrs: { type: "button" } },
    el("span", { text: label }), icon("chevron"));
  const show = (visible: boolean) => {
    button.setAttribute("aria-expanded", String(visible));
    content.hidden = !visible;
  };
  show(expanded);
  button.addEventListener("click", () => show(!!content.hidden));
  return button;
}

function section(label: string, rows: HTMLElement[], hint: string, expanded = false): HTMLElement {
  const list = el("ul", {}, ...rows);
  const title = rows.length ? disclosure(label, list, "access-toggle", expanded) : el("h3", { text: label });
  return el("section", { class: "access-group" }, title, el("p", { text: hint }), rows.length > 0 && list);
}

function accessHelp(report: Access): HTMLElement {
  const help = el("div", { class: "access-help" });
  if (!report.error) help.append(el("p", { text: report.advice }));
  if (report.mac) {
    help.append(el("p", { text: "Check Privacy & Security → Files & Folders. Full Disk Access is optional and broader. Reopen the app after changes." }));
  }
  help.append(el("p", { text: "Online-only files can download when opened in another app." }));
  return el("div", {}, disclosure("Help", help, "access-help-toggle"), help);
}

function details(report: Access, visit: (id: number) => void): HTMLElement[] {
  const root = pathLine(report.root);
  root.className = "access-path";
  const parts = [root];
  if (report.error) parts.push(el("p", { class: "access-failure", text: report.error }), el("p", { text: report.advice }));
  if (report.title === "Rescan failed") parts.push(el("p", { text: "The map still shows the previous scan." }));
  if (report.errors) {
    const rows = report.issues.map((issue) => {
      const problem = issue.denied ? "Access denied" : issue.kind === "read_dir" ? "Folder listing failed" : "Item unavailable";
      return el("li", {}, pathLine(issue.path), el("span", { text: problem }));
    });
    const label = plural(report.errors, "read error", "read errors");
    const denied = report.denied;
    const reason = report.mac && report.root === "/" ? "macOS restricts some system folders." : "Unreadable items don’t count toward the total.";
    const breakdown = denied === undefined ? "" : [
      denied && formatCount(denied) + " access denied",
      report.errors > denied && plural(report.errors - denied, "other error", "other errors"),
    ].filter(Boolean).join(" · ");
    const group = section(label, rows, [breakdown, reason].filter(Boolean).join(". "));
    const list = group.querySelector("ul");
    if (list && rows.length < report.errors) {
      list.prepend(el("li", { class: "access-sample", text: heading(report.errors, rows.length, "read error", "read errors") }));
    }
    group.append(accessHelp(report));
    parts.push(group);
  } else if (report.error) {
    parts.push(accessHelp(report));
  }
  if (report.skipped) {
    const rows = report.mounts.map((mount) => {
      const button = el("button", { class: "link-button", attrs: { type: "button" } }, pathLine(mount.path));
      button.addEventListener("click", () => visit(mount.id));
      return el("li", {}, button, mount.note && el("span", { text: mount.note }));
    });
    const label = heading(report.skipped, rows.length, "folder on another file system", "folders on other file systems");
    parts.push(section(label, rows, "The scan stays on one file system by default.", !report.errors && rows.length <= 10));
  }
  return parts;
}

/** The first failure opens this help from the title block. A partial tree opens it from the masthead. */
export function mountScanAccess(
  button: HTMLButtonElement, root: HTMLElement, store: Store<AppState>, controller: Controller,
): () => void {
  const title = el("h2", { class: "review-title", attrs: { id: "access-title" } });
  const close = el("button", { class: "icon-button review-close", attrs: { type: "button", "aria-label": "Close" } }, icon("close"));
  const body = el("div", { class: "access-body", attrs: { tabindex: "0" } });
  const rescan = el("button", { class: "button is-solid", text: "Rescan", attrs: { type: "button" } });
  const box = el("section", { class: "review access", attrs: { role: "dialog", "aria-modal": "true", "aria-labelledby": "access-title" } },
    el("header", { class: "review-head" }, title, close), body, el("footer", { class: "review-actions" }, rescan));
  root.replaceChildren(box);
  const modal = createModal(root, box, () => document.getElementById("map"));
  const label = el("span");
  button.replaceChildren(label, icon("chevron"));
  const dismiss = () => {
    root.hidden = true;
    body.replaceChildren();
    modal.close();
  };
  const open = () => {
    const report = scanAccess(store.get());
    if (!report || !root.hidden) return;
    setText(title, report.title);
    body.replaceChildren(...details(report, (id) => {
      dismiss();
      controller.setPanelOpen(true);
      void controller.goToPlace(id);
    }));
    root.hidden = false;
    modal.open();
    body.scrollTop = 0;
    close.focus();
  };
  button.addEventListener("click", open);
  close.addEventListener("click", dismiss);
  rescan.addEventListener("click", () => {
    dismiss();
    void controller.rescan();
  });
  root.addEventListener("click", (event) => {
    if (event.target === root) dismiss();
  });
  root.addEventListener("keydown", (event) => {
    event.stopPropagation();
    if (event.key === "Escape") {
      event.preventDefault();
      dismiss();
    }
  });
  const render = (state: AppState, prev?: AppState) => {
    const report = scanAccess(state);
    if (!root.hidden && (!report || state.status?.scanId !== prev?.status?.scanId || report.title !== title.textContent ||
        state.status?.rootPath !== prev?.status?.rootPath || state.tree !== prev?.tree)) dismiss();
    rescan.disabled = removalPending(state);
    button.hidden = !report || !state.status?.ready;
    if (!report || button.hidden) return;
    const summary = report.error ? "" : [
      report.errors && plural(report.errors, "read error", "read errors"),
      report.skipped && plural(report.skipped, "skipped folder", "skipped folders"),
    ].filter(Boolean).join(" · ");
    setText(label, report.title);
    button.title = [report.title, summary, "Show details"].filter(Boolean).join(" · ");
    button.setAttribute("aria-label", button.title);
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "phase", "status", "shell", "tree", "remote", "deletion", "setDeletion")) render(state, prev);
  });
  render(store.get());
  return open;
}
