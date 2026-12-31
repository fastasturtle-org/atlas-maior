import type { SetDeleteProgress } from "../api/set.ts";
import type { DeleteProgress } from "../api/types.ts";
import { formatCount, formatFigure, plural } from "../format/format.ts";
import type { AppState } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";

/** Keep the outcome with the warning even when the map replaces the original selection or review. */
export function unloggedDeletion(p: DeleteProgress | SetDeleteProgress): string | null {
  if (p.logError == null || (p.state !== "done" && p.state !== "failed")) return null;
  if (p.errors > 0) return `${plural(p.removed.files, "file", "files")} deleted. ${plural(p.errors, "deletion error", "deletion errors")}.`;
  if (p.state === "failed" || p.problem) {
    if ("id" in p && !p.rescan && !p.removed.files && !p.removed.bytes) return "Nothing was deleted.";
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
  dismiss.addEventListener("click", () => store.update({ unloggedDeletion: null }));
  root.replaceChildren(el("p", { attrs: { role: "status", "aria-atomic": "true" } }, outcome, " ", warning), dismiss);
  const render = (state: AppState) => {
    root.hidden = state.unloggedDeletion === null;
    setText(outcome, state.unloggedDeletion ?? "");
    setText(warning, root.hidden ? "" : "Could not write to the deletion log.");
  };
  store.subscribe((state, prev) => {
    if (state.unloggedDeletion !== prev.unloggedDeletion) render(state);
  });
  render(store.get());
}
