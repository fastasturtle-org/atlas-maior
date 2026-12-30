import type { Controller } from "../app/controller.ts";
import { formatCount, formatDuration, formatSize, formatTook } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { scanLine, timeLeftText } from "../model/scanprogress.ts";
import { hasTree, hostName, type AppState } from "../state/app-state.ts";
import { hostSheetModel } from "../model/hosts.ts";
import { nativePath } from "../model/platform.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { livePlate, rescanAsFirst } from "./livemap.ts";
import { shapeShown } from "./shapemap.ts";

/** Files per second, rounded to a readable step. */
export function scanRate(files: number, elapsedMs: number): string {
  if (elapsedMs < 1000 || files <= 0) return "–";
  const rate = (files * 1000) / elapsedMs;
  const step = rate >= 10000 ? 1000 : rate >= 1000 ? 100 : 1;
  return `${formatCount(Math.round(rate / step) * step)}/s`;
}

/**
 * The title block of the sheet in preparation: it stands in the map frame
 * until the first tree is drawn there. The figures keep five fixed slots;
 * the rule shows the known fraction of the scan.
 */
export interface TitleBlockModel {
  kind: "scanning" | "drawing" | "stopped" | "failed";
  label: string;
  /** The folders above the root ("/Users/"), and the name of the root in the serif. */
  folder: string;
  name: string;
  path: string;
  /** Five figures, or none after a stopped or failed scan. */
  figures: { label: string; value: string }[];
  /** 0..1, or null when there is no estimate. */
  fraction: number | null;
  /** The time left, or "" (the line keeps its height). */
  estimate: string;
  note: string;
  failed: boolean;
  action: "stop" | "rescan" | null;
}

const FIGURES = ["Files", "Folders", "Size", "Rate", "Time"] as const;
const NOTE = "The map appears here when the scan is complete.";

/** The pale map of the last scan already fills the place of the map: no sentence about it. */
function waitNote(state: AppState): string {
  return shapeShown(state) || livePlate(state) ? "" : NOTE;
}

function figures(files: number, dirs: number, allocated: number, elapsedMs: number): TitleBlockModel["figures"] {
  const values = [formatCount(files), formatCount(dirs), formatSize(allocated), scanRate(files, elapsedMs), formatDuration(elapsedMs)];
  return FIGURES.map((label, i) => ({ label, value: values[i]! }));
}

/** "/Users/demo" gives "/Users/" and "demo"; "/" stays "/". */
export function splitRoot(root: string): { folder: string; name: string } {
  const text = safeText(root);
  const trimmed = text.length > 1 ? text.replace(/\/+$/, "") : text;
  const cut = trimmed.lastIndexOf("/");
  if (/^[A-Za-z]:\/$/.test(text)) return { folder: "", name: text };
  if (cut < 0 || trimmed === "/") return { folder: "", name: trimmed };
  return { folder: trimmed.slice(0, cut + 1), name: trimmed.slice(cut + 1) };
}

export function titleBlockModel(state: AppState): TitleBlockModel | null {
  const rescan = rescanAsFirst(state);
  if (state.phase !== "waiting" && !(state.phase === "ready" && !hasTree(state)) && !rescan) return null;
  if (hostSheetModel(state)) return null;
  const status = state.status;
  const root = status?.rootPath ?? "";
  const host = hostName(state);
  const split = splitRoot(root);
  // On a host the folder line starts with the host, as "build-host:/home/".
  const prefix = host ? safeText(host) + ":" : "";
  const base = {
    name: nativePath(split.name, status),
    folder: prefix + nativePath(split.folder, status),
    path: prefix + safeText(nativePath(root, status)),
  };
  if (rescan && state.current && state.current.path !== root) {
    // The figures cover the entire scan. The picture stays in the selected folder.
    base.name = `${split.name} · showing ${safeText(state.current.name)}`;
    base.path += ` · showing ${safeText(nativePath(state.current.path, status))}`;
  }
  if (state.phase === "ready" && !(rescan && status?.state === "scanning")) {
    const r = status?.ready;
    return {
      ...base,
      kind: "drawing",
      label: "Drawing the map",
      figures: r ? figures(r.files, r.dirs, r.allocated, r.elapsedMs) : FIGURES.map((label) => ({ label, value: "–" })),
      fraction: 1,
      estimate: r ? `Scanned in ${formatTook(r.elapsedMs)}` : "",
      note: waitNote(state),
      failed: false,
      action: null,
    };
  }
  if (status?.state === "failed") {
    return { ...base, kind: "failed", label: "Scan failed", figures: [], fraction: null, estimate: "", note: safeText(status.error ?? "The server gave no reason."), failed: true, action: "rescan" };
  }
  if (status?.state === "cancelled") {
    return { ...base, kind: "stopped", label: "Scan stopped", figures: [], fraction: null, estimate: "", note: "The first scan was stopped, so there is no map yet.", failed: false, action: "rescan" };
  }
  const p = status?.scanning;
  const line = scanLine(status);
  const left = timeLeftText(state.timeLeft);
  const kind = state.timeLeft.kind;
  const estimate = left === null ? "" : kind === "finishing" ? "Finishing…" : kind === "slow" ? "A slow part…" : left.charAt(0).toUpperCase() + left.slice(1);
  return {
    ...base,
    kind: "scanning",
    label: "Scanning",
    figures: p ? figures(p.files, p.dirs, p.allocated, p.elapsedMs) : FIGURES.map((label) => ({ label, value: "–" })),
    fraction: line.kind === "determinate" ? line.fraction : null,
    estimate,
    note: state.error ?? waitNote(state),
    failed: false,
    action: status?.state === "scanning" ? "stop" : null,
  };
}

const ACTION_TEXT = { rescan: "Rescan", stop: "Stop" } as const;

export function mountTitleBlock(pane: HTMLElement, app: HTMLElement, store: Store<AppState>, controller: Controller, openAccess?: () => void): void {
  const label = el("p", { class: "tb-label" });
  const folder = el("p", { class: "tb-folder" });
  const name = el("h1", { class: "tb-name" });
  const cells = FIGURES.map(() => el("div", { class: "tb-figure" }, el("dt"), el("dd")));
  const figs = el("dl", { class: "tb-figures", attrs: { "aria-live": "off" } }, ...cells);
  const fill = el("span", { class: "tb-rule-fill" });
  const rule = el("div", { class: "tb-rule", attrs: { "aria-hidden": "true" } }, fill);
  const estimate = el("span", { class: "tb-estimate" });
  const action = el("button", { class: "tb-action", attrs: { type: "button" } });
  const help = el("button", { class: "tb-action tb-access", text: "Folder access", attrs: { type: "button", "aria-haspopup": "dialog" } });
  if (openAccess) help.addEventListener("click", openAccess);
  const row = el("p", { class: "tb-row" }, estimate, action, help);
  const note = el("p", { class: "tb-note" });
  const box = el("div", { class: "tb-box" }, label, folder, name, figs, rule, row, note);
  const block = el("section", { class: "title-block", attrs: { id: "title-block", "aria-label": "Scan", hidden: "" } }, box);
  pane.append(block);
  action.addEventListener("click", () => {
    const kind = titleBlockModel(store.get())?.action;
    if (kind === "stop") void controller.cancelScan();
    else if (kind === "rescan") void controller.rescan();
  });

  // The rule of one scan never goes back.
  let reached = 0;
  const render = (state: AppState) => {
    const model = titleBlockModel(state);
    // A locked rescan rests as the first scan: the column, the path line and Up show nothing.
    app.dataset.tree = hasTree(state) && !rescanAsFirst(state) ? "shown" : "none";
    block.hidden = model === null;
    if (!model) {
      reached = 0;
      return;
    }
    block.dataset.kind = model.kind;
    block.setAttribute("aria-busy", String(model.kind === "scanning" || model.kind === "drawing"));
    setText(label, model.label);
    setText(folder, model.folder);
    folder.hidden = model.folder === "";
    setText(name, model.name);
    name.title = model.path;
    figs.hidden = model.figures.length === 0;
    model.figures.forEach((f, i) => {
      setText(cells[i]!.firstChild!, f.label);
      setText(cells[i]!.lastChild!, f.value);
    });
    rule.hidden = model.kind === "stopped" || model.kind === "failed";
    rule.classList.toggle("is-unknown", model.fraction === null);
    if (model.kind !== "scanning") reached = model.fraction ?? 0;
    else if (model.fraction !== null) reached = Math.max(reached, model.fraction);
    fill.style.transform = `scaleX(${reached.toFixed(4)})`;
    setText(estimate, model.estimate);
    action.hidden = model.action === null;
    help.hidden = !openAccess || !model.failed;
    if (model.action) setText(action, ACTION_TEXT[model.action]);
    row.hidden = model.estimate === "" && model.action === null && model.kind !== "scanning";
    setText(note, model.note);
    note.hidden = model.note === "";
    note.classList.toggle("is-error", model.failed);
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "phase", "status", "timeLeft", "error", "current", "shape", "layout", "sheet", "live", "remote")) render(state);
  });
  render(store.get());
}
