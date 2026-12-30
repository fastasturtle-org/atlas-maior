import type { Controller } from "../app/controller.ts";
import type { AppState } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";
import { createModal } from "./modal.ts";

const MAX_CHOICES = 8;

/** The names of the SSH config that fit what is typed: all of them for an empty field, at most 8. */
export function hostChoices(names: readonly string[], typed: string): string[] {
  const q = typed.trim().toLowerCase();
  const hits = q === "" ? [...names] : names.filter((n) => n.toLowerCase().includes(q) && n.toLowerCase() !== q);
  const starts = (n: string) => (n.toLowerCase().startsWith(q) ? 0 : 1);
  return hits
    .map((n, i) => ({ n, i }))
    .sort((a, b) => starts(a.n) - starts(b.n) || a.i - b.i)
    .slice(0, MAX_CHOICES)
    .map((x) => x.n);
}

/**
 * "Open SSH host": a field for the host with the names of the SSH config under
 * it, a field for the folder (`~` when empty), and "Connect". A refusal stays
 * in the dialog in plain words.
 */
export function mountHostDialog(root: HTMLElement, store: Store<AppState>, controller: Controller): void {
  const close = el("button", { class: "icon-button review-close", attrs: { type: "button", "aria-label": "Close" } }, icon("close"));
  const hostInput = el("input", {
    class: "host-input",
    attrs: { id: "host-name", type: "text", autocomplete: "off", spellcheck: "false", autocapitalize: "off", placeholder: "user@host or a name from your SSH config" },
  });
  const pathInput = el("input", { class: "host-input", attrs: { id: "host-path", type: "text", autocomplete: "off", spellcheck: "false", autocapitalize: "off", value: "~" } });
  const choices = el("p", { class: "host-choices" });
  const error = el("p", { class: "host-error", attrs: { role: "alert" } });
  const cancel = el("button", { class: "button is-quiet", text: "Cancel", attrs: { type: "button" } });
  const connect = el("button", { class: "button is-solid", text: "Connect", attrs: { type: "submit", "aria-describedby": "host-install" } });
  const install = el("p", {
    class: "host-install", attrs: { id: "host-install" },
    text: "On Linux, Connect copies a matching version of Atlas Maior to your home folder (~) if needed. No sudo or compiler required.",
  });
  const form = el(
    "form",
    { class: "host-form", attrs: { novalidate: "" } },
    el("label", { class: "host-label", text: "Host", attrs: { for: "host-name" } }),
    hostInput,
    choices,
    el("label", { class: "host-label", text: "Folder", attrs: { for: "host-path" } }),
    pathInput,
    install,
    error,
    el("footer", { class: "review-actions" }, cancel, connect),
  );
  const box = el(
    "section",
    { class: "review host-dialog", attrs: { role: "dialog", "aria-modal": "true", "aria-labelledby": "host-title", "aria-describedby": "host-install", tabindex: "-1" } },
    el("header", { class: "review-head" }, el("h2", { class: "review-title", text: "Open SSH host", attrs: { id: "host-title" } }), close),
    form,
  );
  root.replaceChildren(box);
  const modal = createModal(root, box, () => document.getElementById("map"));
  close.addEventListener("click", () => controller.hosts.closeDialog());
  cancel.addEventListener("click", () => controller.hosts.closeDialog());
  root.addEventListener("click", (event) => {
    if (event.target === root) controller.hosts.closeDialog();
  });
  const submit = () => void controller.hosts.connect(hostInput.value, pathInput.value);
  form.addEventListener("submit", (event) => {
    event.preventDefault();
    submit();
  });
  // Enter in a field connects, also where a browser does not submit a form by itself.
  form.addEventListener("keydown", (event) => {
    if (event.key !== "Enter" || !(event.target instanceof HTMLInputElement)) return;
    event.preventDefault();
    submit();
  });

  const renderChoices = (names: readonly string[]) => {
    const shown = hostChoices(names, hostInput.value);
    choices.hidden = shown.length === 0;
    const parts: Node[] = [el("span", { class: "host-choices-head", text: "From your SSH config:" })];
    for (const name of shown) {
      const pick = el("button", { class: "link-button host-choice", text: name, attrs: { type: "button" } });
      pick.addEventListener("click", () => {
        hostInput.value = name;
        renderChoices(store.get().hostDialog?.names ?? []);
        connect.focus();
      });
      parts.push(pick);
    }
    choices.replaceChildren(...parts);
  };
  hostInput.addEventListener("input", () => renderChoices(store.get().hostDialog?.names ?? []));

  const render = (state: AppState, prev: AppState | null) => {
    const dialog = state.hostDialog;
    const was = prev?.hostDialog ?? null;
    root.hidden = dialog === null;
    if (!dialog) {
      if (was) modal.close();
      return;
    }
    if (!was) {
      modal.open();
      hostInput.value = "";
      pathInput.value = "~";
      renderChoices(dialog.names);
      hostInput.focus();
    } else if (dialog.names !== was.names) {
      renderChoices(dialog.names);
    }
    setText(error, dialog.error ?? "");
    error.hidden = dialog.error === null;
    hostInput.readOnly = pathInput.readOnly = dialog.busy;
    choices.inert = dialog.busy;
    connect.disabled = dialog.busy;
    setText(connect, dialog.busy ? "Connecting…" : "Connect");
    box.setAttribute("aria-busy", String(dialog.busy));
    if (dialog.error && was && !was.error) hostInput.focus();
  };
  store.subscribe((state, prev) => {
    if (state.hostDialog !== prev.hostDialog) render(state, prev);
  });
  render(store.get(), null);
}
