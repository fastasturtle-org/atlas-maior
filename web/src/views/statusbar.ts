import { formatCount, formatMoment, formatSize, formatTook, plural } from "../format/format.ts";
import type { AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { removalView } from "../model/removal.ts";
import { scanErrorText, scanningText } from "../model/scanprogress.ts";
import { setText } from "./dom.ts";

export interface StatusModel {
  /** The counts of the tree; the scan time, a running scan and Rescan are in the edition line. */
  scan: string;
  /** The scan line of the bottom sheet head of a phone, which has no edition line. */
  scanShort: string;
  /** The last scan failed: the phone line carries the reason. */
  scanFailed: boolean;
  map: string;
  error: string | null;
  notice: string | null;
  /** The button of the notice ("Undo"), or null. */
  noticeAction: string | null;
  /** The progress of a running delete when its place has no plate on the map. */
  removal: string | null;
}

export function statusModel(state: AppState, now: number = Date.now()): StatusModel {
  // The sign-in screen has no scan to report: a status from before the 403 would be stale.
  const status = state.phase === "no-token" ? null : state.status;
  let scan = "";
  let scanShort = "";
  const running = scanningText(status, state.timeLeft);
  const failure = scanErrorText(status);
  const r = status?.ready;
  if (r) {
    // The size of the root is on tab I and in the place block; the folders are in the place block.
    scan = `${plural(r.files, "file", "files")}${r.errors > 0 ? ` · ${formatCount(r.errors)} not readable` : ""}`;
  }
  if (running !== null) {
    scanShort = running;
  } else if (failure !== null) {
    // The old tree stays on screen after a failed rescan.
    scanShort = r ? `${failure} · showing the scan from ${formatMoment(r.finishedUnixMs, now)}` : failure;
  } else if (r && status?.cancelled) {
    // A stopped rescan keeps the tree before it.
    scanShort = `Scan stopped · showing the scan from ${formatMoment(r.finishedUnixMs, now)}`;
  } else if (r) {
    const when = `scanned ${formatMoment(r.finishedUnixMs, now)} in ${formatTook(r.elapsedMs)}`;
    scanShort = when.charAt(0).toUpperCase() + when.slice(1);
    if (r.reader) scanShort += r.reader === "mft" ? " · file table" : " · regular scan";
  }

  let map = "";
  const layout = state.layout;
  if (layout && state.debug) {
    map = `${formatCount(layout.count)} blocks`;
    if (layout.truncated) map += " · smallest blocks left out";
    if (state.draw) {
      map += ` · drawn in ${state.draw.ms.toFixed(1)} ms`;
      if (state.draw.frameMs !== undefined) map += ` (on screen in ${state.draw.frameMs.toFixed(0)} ms)`;
      map += ` · ${formatCount(state.draw.labels)} labels placed in ${state.draw.placeMs.toFixed(1)} ms`;
      map += ` · layout ${layout.width}×${layout.height} on ${state.viewport.width}×${state.viewport.height}`;
    }
  }
  return {
    scan,
    scanShort,
    scanFailed: failure !== null,
    map,
    error: state.error,
    notice: state.phase === "no-token" ? null : state.notice,
    noticeAction: state.phase === "no-token" || state.error !== null || state.notice === null ? null : state.noticeAction,
    removal: removalView(state, null)?.line ?? null,
  };
}

function deleting(state: AppState): boolean {
  return state.deletion?.progress?.state === "removing" || state.setDeletion?.progress?.state === "removing";
}

export interface StatusBarElements {
  scan: HTMLElement;
  map: HTMLElement;
  message: HTMLElement;
  bar: HTMLElement;
  /** The copy of the scan line in the header of the bottom sheet, where the status bar folds in. */
  sheet: HTMLElement;
}

export function mountStatusBar(
  parts: StatusBarElements,
  store: Store<AppState>,
  runNotice?: () => void,
): void {
  // The notice and its button (Undo) in one line: the text gives way, the button stays whole.
  const noticeLine = (line: HTMLElement) => {
    const text = document.createElement("span");
    text.className = "notice-text";
    const action = document.createElement("button");
    action.type = "button";
    action.className = "link-button notice-action";
    action.hidden = true;
    action.addEventListener("click", () => runNotice?.());
    line.replaceChildren(text, action);
    return { text, action };
  };
  const { text, action } = noticeLine(parts.message);
  // The head of the bottom sheet, where the status bar folds in on a phone, has the same button.
  const sheetLine = noticeLine(parts.sheet);
  const render = (state: AppState) => {
    const model = statusModel(state);
    setText(parts.scan, model.scan);
    parts.scan.title = model.scan;
    const sheetText = model.error ?? model.notice ?? model.removal ?? model.scanShort;
    setText(sheetLine.text, sheetText);
    parts.sheet.title = sheetText;
    sheetLine.action.hidden = model.noticeAction === null;
    setText(sheetLine.action, model.noticeAction ?? "");
    parts.sheet.classList.toggle("is-error", model.error !== null || model.scanFailed);
    setText(parts.map, model.map);
    const message = model.error ?? model.notice ?? model.removal ?? "";
    setText(text, message);
    parts.message.hidden = !message;
    parts.map.hidden = !state.debug;
    parts.scan.hidden = !model.scanFailed;
    parts.bar.classList.toggle("has-removal", model.removal !== null && message === model.removal);
    parts.message.title = message;
    action.hidden = model.noticeAction === null;
    setText(action, model.noticeAction ?? "");
    parts.message.classList.toggle("is-error", model.error !== null);
  };
  store.subscribe((state, prev) => {
    if (
      changed(state, prev, "status", "timeLeft", "layout", "phase", "draw", "error", "notice", "noticeAction", "deletion", "setDeletion", "deleteSet", "current") ||
      ((state.debug || deleting(state)) && state.viewport !== prev.viewport)
    ) {
      render(state);
    }
  });
  render(store.get());
}
