import type { Controller } from "../app/controller.ts";
import { formatCount } from "../format/format.ts";
import { scanErrorText, scanLine, timeLeftText } from "../model/scanprogress.ts";
import { isScanning, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { livePlate, rescanAsFirst } from "./livemap.ts";
import { shapeShown } from "./shapemap.ts";

const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"] as const;

/** "today 20:54", "yesterday 20:54", "3 Dec 20:54", "3 Dec 2025 20:54". */
export function editionMoment(unixMs: number, now: number = Date.now()): string {
  const d = new Date(unixMs);
  const today = new Date(now);
  const time = `${String(d.getHours()).padStart(2, "0")}:${String(d.getMinutes()).padStart(2, "0")}`;
  const yesterday = new Date(today.getFullYear(), today.getMonth(), today.getDate() - 1);
  if (d.toDateString() === today.toDateString()) return `today ${time}`;
  if (d.toDateString() === yesterday.toDateString()) return `yesterday ${time}`;
  const day = `${d.getDate()} ${MONTHS[d.getMonth()]}`;
  return d.getFullYear() === today.getFullYear() ? `${day} ${time}` : `${day} ${d.getFullYear()} ${time}`;
}

/**
 * The scan details in the masthead: the sheet
 * number, the time of the scan that the map shows, a running or failed scan,
 * and Stop on sheet I while a scan runs. The one home of the scan time; Rescan is in the top row (owner, 2026-12-13).
 */
export interface EditionModel {
  number: string;
  text: string;
  /** A new scan, its progress and time left; "scan failed"; "scan stopped"; or empty. */
  run: string;
  failed: boolean;
  /** The reason of a failed scan, for the hint. */
  hint: string;
  action: "stop" | null;
}

function newScan(state: AppState): string {
  const status = state.status!;
  const line = scanLine(status);
  const progress =
    line.kind === "determinate" ? `${Math.round(line.fraction * 100)} %` : `${formatCount(status.scanning?.files ?? 0)} files`;
  const left = timeLeftText(state.timeLeft);
  return left === null ? `new scan ${progress}` : `new scan ${progress} · ${left}`;
}

/** "12 Dec", "12 Dec 2025": the day of the pale map of the last scan. */
export function shapeDay(unixMs: number, now: number = Date.now()): string {
  const d = new Date(unixMs);
  const day = `${d.getDate()} ${MONTHS[d.getMonth()]}`;
  return d.getFullYear() === new Date(now).getFullYear() ? day : `${day} ${d.getFullYear()}`;
}

export function editionModel(state: AppState, now: number = Date.now()): EditionModel | null {
  const status = state.phase === "no-token" ? null : state.status;
  const ready = status?.ready;
  // The live map of a scan: the plate in the corner of the map has the figures and Stop.
  if (status && (!ready || rescanAsFirst(state)) && livePlate(state)) return null;
  if (status && !ready && shapeShown(state) && status.shape) {
    return { number: "I", text: `last scan, ${shapeDay(status.shape.finishedUnixMs, now)}`, run: "", failed: false, hint: "", action: null };
  }
  if (!status || !ready) return null;
  const when = editionMoment(ready.finishedUnixMs, now);
  const scanning = isScanning(state);
  if (state.sheet === "set") {
    return { number: "II", text: `scanned ${when}`, run: scanning ? newScan(state) : "", failed: false, hint: "", action: null };
  }
  const failure = scanErrorText(status);
  if (scanning) return { number: "I", text: `scanned ${when}`, run: newScan(state), failed: false, hint: "", action: "stop" };
  if (failure !== null) return { number: "I", text: `scanned ${when}`, run: "scan failed", failed: true, hint: failure, action: null };
  if (!status.cancelled && ready.reader) {
    const mft = ready.reader === "mft";
    const hint = mft ? "This scan used the drive’s file table. Rescan uses the regular scan." :
      ready.fallback === "declined" ? "Approval to read the file table was declined." :
      ready.fallback === "unsupported_volume" ? "This drive does not support a file table scan." :
      ready.fallback === "same_account_required" ? "Windows could not approve the read for this account." :
      ready.fallback === "memory_limit" ? "The file table was too large for the available memory." :
      ready.fallback === "volume_unavailable" ? "Windows could not open this drive for reading." :
      ready.fallback === "volume_changed" ? "The drive changed while the reader was starting." :
      ready.fallback === "table_unavailable" ? "Windows could not read the entire file table." :
      ready.fallback === "index_unavailable" ? "Windows could not verify the drive’s update records." :
      ready.fallback === "scope_changed" ? "The reader could not verify this folder’s contents." :
      ready.fallback === "reader_timeout" ? "The reader took too long to respond." :
      ready.fallback === "reader_mismatch" ? "The reader does not match this build of Atlas Maior." :
      ready.fallback === "reader_missing" ? "Windows could not find maior-ntfs.exe beside maior.exe." :
      "The requested reader was unavailable.";
    return { number: "I", text: `scanned ${when}`, run: mft ? "file table" : "regular scan", failed: false, hint, action: null };
  }
  return { number: "I", text: `scanned ${when}`, run: status.cancelled ? "scan stopped" : "", failed: false, hint: "", action: null };
}

export function mountEdition(box: HTMLElement, store: Store<AppState>, controller: Controller): void {
  const number = el("b", { class: "edition-no" });
  const text = el("span", { class: "edition-text" });
  const run = el("span", { class: "edition-run" });
  const action = el("button", { class: "edition-action", attrs: { type: "button" } });
  const dot = () => el("span", { class: "edition-dot", text: "·", attrs: { "aria-hidden": "true" } });
  const runDot = dot();
  const actionDot = dot();
  box.replaceChildren(number, dot(), text, runDot, run, actionDot, action);
  setText(action, "Stop");
  action.title = "Stop the scan";
  action.setAttribute("aria-label", "Stop the scan");
  action.addEventListener("click", () => {
    if (isScanning(store.get())) void controller.cancelScan();
  });

  const render = (state: AppState) => {
    const model = editionModel(state);
    box.hidden = model === null;
    if (!model) return;
    setText(number, model.number);
    setText(text, model.text);
    setText(run, model.run);
    run.hidden = runDot.hidden = model.run === "";
    run.classList.toggle("is-error", model.failed);
    run.title = model.hint;
    action.hidden = actionDot.hidden = model.action === null;
    box.title = [model.text, model.run, model.hint].filter(Boolean).join(" · ");
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "status", "timeLeft", "phase", "sheet", "shape", "layout", "live")) render(state);
  });
  render(store.get());
  // "today" turns into "yesterday" at midnight.
  setInterval(() => render(store.get()), 60_000);
}
