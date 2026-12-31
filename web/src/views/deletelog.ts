import type { SetDeleteProgress } from "../api/set.ts";
import type { DeleteProgress } from "../api/types.ts";
import { formatCount, formatFigure, plural } from "../format/format.ts";
import type { AppState, InterruptedRemoval } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";

export function interruptedReport(interrupted: InterruptedRemoval): AppState["deletionReport"] {
  const outcome = interrupted === "declined" ? "Request declined. The map changed before deletion."
    : "Deletion status unknown. Rescan before trying again.";
  return { outcome, logFailed: false, interrupted };
}

/** A reload can lose the original selection. Keep the recovered result even if the log succeeded. */
export function deletionReport(p: DeleteProgress | SetDeleteProgress, recovered = false): AppState["deletionReport"] {
  if ((!recovered && p.logError == null) || (p.state !== "done" && p.state !== "failed")) return null;
  return { outcome: outcomeText(p), logFailed: p.logError != null };
}

function outcomeText(p: DeleteProgress | SetDeleteProgress): string {
  if (p.errors > 0) return `${plural(p.removed.files, "file", "files")} deleted. ${plural(p.errors, "deletion error", "deletion errors")}.`;
  if (p.state === "failed" || p.problem) {
    if (!p.removed.files && !p.removed.bytes) return "Deletion interrupted. Check the disk before trying again.";
    return `Deletion interrupted. ${plural(p.removed.files, "file", "files")} deleted.`;
  }
  if (!("members" in p)) return "Item deleted.";
  const removed = p.members.filter((m) => m.state === "removed").length;
  if (removed === 0 && p.members.every((m) => m.state === "skipped")) return "Nothing was deleted.";
  if (removed === p.members.length) return `Deleted ${plural(removed, "item", "items")}, ${formatFigure(p.removed.bytes)}.`;
  return `Deleted ${formatCount(removed)} of ${plural(p.members.length, "item", "items")}.`;
}

/** Never echo a local or remote log path, or offer to repeat the removal. */
export function mountDeleteLog(root: HTMLElement, store: Store<AppState>): void {
  const outcome = el("span");
  const warning = el("strong");
  const dismiss = el("button", { class: "link-button", text: "Dismiss", attrs: { type: "button", "aria-label": "Dismiss deletion log warning" } });
  dismiss.addEventListener("click", () => store.update({ deletionReport: null }));
  root.replaceChildren(el("p", { attrs: { role: "status", "aria-atomic": "true" } }, outcome, " ", warning), dismiss);
  const render = (state: AppState) => {
    const report = state.deletionReport;
    root.hidden = report === null;
    root.classList.toggle("is-warning", !!(report?.logFailed || report?.interrupted));
    setText(outcome, report?.outcome ?? "");
    setText(warning, report?.logFailed ? "Could not write to the deletion log." : "");
    dismiss.setAttribute("aria-label", report?.logFailed ? "Dismiss deletion log warning" : "Dismiss deletion result");
  };
  store.subscribe((state, prev) => {
    if (state.deletionReport !== prev.deletionReport) render(state);
  });
  render(store.get());
}
