import type { Controller } from "../app/controller.ts";
import { safeText } from "../format/names.ts";
import { currentDriveReview } from "../model/drivereview.ts";
import { nativePath } from "../model/platform.ts";
import type { AppState, DriveReview } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { createModal } from "./modal.ts";

export function mountDriveReview(root: HTMLElement, store: Store<AppState>, controller: Controller): void {
  const path = el("bdi", { class: "drive-path", attrs: { id: "drive-path", dir: "ltr" } });
  const warning = el("p", { class: "drive-permissions" });
  const cancel = el("button", { class: "button is-quiet", text: "Cancel", attrs: { type: "button" } });
  const mark = el("button", { class: "button is-solid mark-anyway", text: "Mark anyway", attrs: { type: "button" } });
  const body = el("div", { class: "drive-body", attrs: { id: "drive-warning" } },
    path,
    el("p", {}, "Another user or group owns this folder. The whole folder will appear in ", el("strong", { text: "To delete" }), "."),
    warning);
  const dialog = el("section", {
    class: "review drive-review",
    attrs: { role: "dialog", "aria-modal": "true", "aria-labelledby": "drive-title", "aria-describedby": "drive-warning" },
  },
    el("h2", { class: "review-title", text: "Mark this folder?", attrs: { id: "drive-title" } }),
    body, el("footer", { class: "review-actions" }, cancel, mark));
  root.replaceChildren(dialog);
  const modal = createModal(root, dialog, () => document.querySelector<HTMLElement>(".map-surface"));
  let shown: DriveReview | null = null;
  const dismiss = () => controller.set.dismissDriveReview();
  cancel.addEventListener("click", dismiss);
  mark.addEventListener("click", () => {
    if (shown && !root.hidden) void controller.set.markDriveFolder(shown);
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
    if (event.repeat && (event.key === "Enter" || event.key === " ")) event.preventDefault();
  });

  const render = (state: AppState) => {
    const review = state.driveReview;
    if (review && !currentDriveReview(state, review)) {
      dismiss();
      if (state.phase === "ready" && state.selection === review.id && !state.homeOpen && !state.switchingRoot) {
        controller.notify("The review changed. Check this folder again.");
      }
      return;
    }
    if (shown === review) return;
    shown = review;
    root.hidden = !review;
    if (!review) {
      setText(path, "");
      modal.close();
      return;
    }
    setText(path, safeText(nativePath(review.path, state.status)));
    setText(warning, review.deleteEnabled
      ? "You’ll confirm deletion separately. Windows permissions still apply."
      : "This session can only edit the list. Windows permissions still apply.");
    modal.open();
    cancel.focus();
  };
  store.subscribe(render);
  render(store.get());
}
