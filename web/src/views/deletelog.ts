import type { SetDeleteProgress } from "../api/set.ts";
import type { DeleteProgress } from "../api/types.ts";
import { formatCount, formatFigure, plural } from "../format/format.ts";
import type { AppState, DeletionReport } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";

/** A reload can lose the original selection. Keep the recovered result even if the log succeeded. */
export function deletionReport(p: DeleteProgress | SetDeleteProgress, recovered = false): DeletionReport | null {
  if ((!recovered && p.logError == null) || (p.state !== "done" && p.state !== "failed")) return null;
  const logFailed = p.logError != null;
  const { files, bytes } = p.removed;
  if (p.errors || p.state === "failed" || p.problem) return { kind: "failed", logFailed, files, bytes, errors: p.errors };
  if (!("members" in p)) return { kind: "item", logFailed };
  if (p.members.every((m) => m.state === "skipped")) return { kind: "skipped", logFailed };
  const removed = p.members.filter((m) => m.state === "removed").length;
  return { kind: "set", logFailed, removed, total: p.members.length, bytes };
}

function outcomeText(report: DeletionReport): string {
  switch (report.kind) {
    case "declined": return "Request declined. The map changed before deletion.";
    case "unknown": return "Deletion status unknown. Rescan before trying again.";
    case "item": return "Item deleted.";
    case "skipped": return "Nothing was deleted.";
    case "failed":
      if (report.errors) return `${plural(report.files, "file", "files")} deleted. ${plural(report.errors, "deletion error", "deletion errors")}.`;
      if (!report.files && !report.bytes) return "Deletion interrupted. Check the disk before trying again.";
      return `Deletion interrupted. ${plural(report.files, "file", "files")} deleted.`;
    case "set":
      return report.removed === report.total
        ? `Deleted ${plural(report.removed, "item", "items")}, ${formatFigure(report.bytes)}.`
        : `Deleted ${formatCount(report.removed)} of ${plural(report.total, "item", "items")}.`;
  }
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
    root.classList.toggle("is-warning", !!report?.logFailed || report?.kind === "declined" || report?.kind === "unknown");
    setText(outcome, report ? outcomeText(report) : "");
    setText(warning, report?.logFailed ? "Could not write to the deletion log." : "");
    dismiss.setAttribute("aria-label", report?.logFailed ? "Dismiss deletion log warning" : "Dismiss deletion result");
  };
  store.subscribe((state, prev) => {
    if (state.deletionReport !== prev.deletionReport) render(state);
  });
  render(store.get());
}
