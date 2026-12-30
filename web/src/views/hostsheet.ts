import type { Controller } from "../app/controller.ts";
import { safeText } from "../format/names.ts";
import { hostSheetModel } from "../model/hosts.ts";
import { hostName, type AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { el, setText } from "./dom.ts";
import { icon } from "./icons.ts";

/**
 * The connection sheet of a host tree: in the map frame, in the place and the
 * type of the title block of a first scan. The step while it connects; the
 * problem, the command with Copy, "Connect again" and "Back to this computer".
 */
export function mountHostSheet(pane: HTMLElement, store: Store<AppState>, controller: Controller): void {
  const label = el("p", { class: "tb-label" });
  const name = el("h1", { class: "tb-name" });
  const folder = el("p", { class: "tb-folder hs-folder" });
  const rule = el("div", { class: "tb-rule hs-rule", attrs: { "aria-hidden": "true" } }, el("span", { class: "hs-rule-run" }));
  const step = el("p", { class: "tb-estimate hs-step" });
  const note = el("p", { class: "tb-note is-error hs-message" });
  const code = el("code", { class: "hs-code" });
  const copy = el("button", { class: "icon-button", title: "Copy the command", attrs: { type: "button", "aria-label": "Copy the command" } }, icon("copy"));
  const command = el("p", { class: "host-command hs-command" }, code, copy);
  const commandNote = el("p", { class: "tb-note hs-command-note" });
  const again = el("button", { class: "tb-action", text: "Connect again", attrs: { type: "button" } });
  const back = el("button", { class: "tb-action", text: "Back to this computer", attrs: { type: "button" } });
  const actions = el("p", { class: "tb-row hs-actions" }, again, back);
  const box = el("div", { class: "tb-box" }, label, name, folder, rule, step, note, command, commandNote, actions);
  const sheet = el("section", { class: "title-block host-sheet", attrs: { id: "host-sheet", "aria-label": "Connection", hidden: "" } }, box);
  pane.append(sheet);

  copy.addEventListener("click", () => {
    const text = hostSheetModel(store.get())?.command;
    if (text) void controller.copyText(text, "Command copied. It runs only when you run it.");
  });
  again.addEventListener("click", () => void controller.hosts.reconnect());
  back.addEventListener("click", () => controller.hosts.back());

  const render = (state: AppState) => {
    const model = hostSheetModel(state);
    sheet.hidden = model === null;
    if (!model) return;
    sheet.dataset.kind = model.kind;
    const busy = model.kind === "connecting" || model.kind === "checking";
    sheet.setAttribute("aria-busy", String(busy));
    setText(label, model.label);
    setText(name, safeText(model.host));
    name.title = model.host;
    setText(folder, safeText(model.folder));
    folder.hidden = model.folder === "";
    rule.hidden = !busy;
    setText(step, model.step);
    step.hidden = model.step === "";
    setText(note, model.message);
    note.hidden = model.message === "";
    setText(code, model.command ?? "");
    command.hidden = model.command === null;
    setText(commandNote, model.commandNote);
    commandNote.hidden = model.commandNote === "";
    again.hidden = !model.actions.includes("reconnect");
    back.hidden = !model.actions.includes("back");
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "remote", "tree")) render(state);
  });
  render(store.get());
}

/**
 * The host of a host tree before the path line, as `build-host:/home/u`: the
 * owner sees which machine the map is of at every width. Shown once the tree
 * has a status; the connection sheet names the host itself.
 */
export function mountHostTag(tag: HTMLElement, store: Store<AppState>): void {
  const name = el("span", { class: "path-host-name" });
  tag.replaceChildren(name, el("span", { class: "path-host-sep", text: ":", attrs: { "aria-hidden": "true" } }));
  const render = (state: AppState) => {
    const host = hostName(state);
    tag.hidden = host === null || state.status === null;
    if (tag.hidden) return;
    setText(name, safeText(host!));
    tag.title = `The map is of ${host}`;
    tag.setAttribute("aria-label", `Host ${host}`);
  };
  store.subscribe((state, prev) => {
    if (changed(state, prev, "remote", "status")) render(state);
  });
  render(store.get());
}
