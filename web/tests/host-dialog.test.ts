// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { Controller } from "../src/app/controller.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountCommands } from "../src/views/commands.ts";
import { mountHome } from "../src/views/home.ts";
import { mountHostDialog } from "../src/views/hostdialog.ts";
import { bindKeys } from "../src/views/keys.ts";
import { mountMenu } from "../src/views/menu.ts";
import { makeServer } from "./helpers.ts";

let controller: Controller;
const press = (target: HTMLElement, key: string) => target.dispatchEvent(new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true }));

afterEach(() => {
  controller.hosts.closeDialog();
  controller.stop();
  document.body.replaceChildren();
});

async function setup(system: "Windows" | "macOS" | "Linux", missing: boolean) {
  const { server, api } = makeServer({ system, sshBundleMissing: missing });
  server.finishScan();
  const status = await api.status();
  const store = createStore(initialState("light"));
  store.update({ phase: "ready", status: { ...status, sshSources: !missing } });
  const names = vi.spyOn(api, "sshHosts").mockResolvedValue(["example"]);
  const open = vi.spyOn(api, "openHost").mockResolvedValue({ id: "h-0123456789", created: false });
  const sources = vi.spyOn(api, "sources").mockResolvedValue([]);
  controller = new Controller(api, store, { hash: () => "", push() {}, replace() {} });
  const host = document.createElement("main");
  document.body.append(host);
  host.innerHTML = `<div id="app"><div class="topbar"><div class="folio-brand"><svg><clipPath></clipPath><path clip-path="url(#sail)"></path></svg></div></div>
    <div id="body"></div><footer id="status"></footer><div id="home-page"></div></div>
    <div id="menu" hidden></div><div id="commands-root" hidden></div><div id="host-root" hidden></div>`;
  const mac = system === "macOS";
  mountHome(host, store, controller, api.session);
  mountMenu(host.querySelector("#menu")!, store, controller, mac);
  mountCommands(host.querySelector("#commands-root")!, store, controller, () => {}, mac);
  mountHostDialog(host.querySelector("#host-root")!, store, controller);
  bindKeys(host as unknown as Window, store, controller, () => {}, mac);
  return { store, host, names, open, sources };
}

describe("SSH actions", () => {
  const remoteMap = {
    tree: "h-0123456789",
    remote: { host: "build-host", path: "~", state: "ready" as const, problem: null, message: "", localVersion: null },
  };

  it.each([false, true])("resumes the local tree from an SSH map with Home open=%s", async (homeOpen) => {
    const { store } = await setup("Windows", false);
    const back = vi.spyOn(controller.hosts, "back");
    const rescan = vi.spyOn(controller, "rescan");
    store.update({ ...remoteMap, homeOpen });
    window.dispatchEvent(new Event("maior:resume"));
    expect(back).toHaveBeenCalledOnce();
    expect(rescan).not.toHaveBeenCalled();
  });

  it("keeps the existing local scan when the desktop requests focus", async () => {
    const { store } = await setup("Windows", false);
    const back = vi.spyOn(controller.hosts, "back");
    const rescan = vi.spyOn(controller, "rescan");
    const before = store.get();
    window.dispatchEvent(new Event("maior:resume"));
    expect(store.get()).toBe(before);
    controller.showHome();
    window.dispatchEvent(new Event("maior:resume"));
    expect(store.get().homeOpen).toBe(false);
    expect(store.get().status).toBe(before.status);
    expect(back).not.toHaveBeenCalled();
    expect(rescan).not.toHaveBeenCalled();
  });

  it("does not leave an SSH map during edits, removal, a picker or a modal", async () => {
    const { store } = await setup("Windows", false);
    const back = vi.spyOn(controller.hosts, "back");
    store.update(remoteMap);
    const status = store.get().status!;
    const resume = () => window.dispatchEvent(new Event("maior:resume"));
    store.update({ pendingMarks: 1 });
    resume();
    store.update({ pendingMarks: 0, switchingRoot: true });
    resume();
    store.update({ switchingRoot: false, deletion: { phase: "checking", name: "file", path: "/file", progress: null, message: null } });
    resume();
    store.update({ deletion: null, setDeletion: { phase: "asking", progress: null, message: null } });
    resume();
    store.update({ setDeletion: null, status: { ...status, setDeleteState: "removing" } });
    resume();
    store.update({ status });
    controller.hosts.openDialog();
    resume();
    expect(store.get().hostDialog).not.toBeNull();
    expect(back).not.toHaveBeenCalled();
    controller.hosts.closeDialog();
    resume();
    expect(back).toHaveBeenCalledOnce();
  });

  it("distinguishes open folders of the same host on Home and in More", async () => {
    const { store, host } = await setup("Linux", false);
    const folders = ["~/work", "~/archive", "/srv/archive\u202e2"];
    const hosts = folders.map((path, i) => ({
      id: `h-000000000${i}`, host: "build-host", path, state: "ready" as const, problem: null,
    }));
    const go = vi.spyOn(controller.hosts, "goTo").mockImplementation(() => {});
    store.update({ hosts });
    controller.showHome();
    const buttons = [...host.querySelectorAll<HTMLButtonElement>(".home-hosts button")].slice(1);
    const paths = ["~/work", "~/archive", "/srv/archive¤2"];
    expect(buttons.map(b => b.textContent)).toEqual(paths.map(path => `Go to build-host · ${path}`));
    for (const [i, button] of buttons.entries()) {
      expect(button.title).toBe(button.textContent);
      button.click();
      expect(go).toHaveBeenLastCalledWith(hosts[i]!.id);
    }
    controller.showSheet("disk");
    store.update({ menu: { kind: "more", x: 0, y: 0 } });
    expect([...host.querySelectorAll("#menu .menu-detail")].map(e => e.textContent)).toEqual(paths);
  });

  it.each(["Windows", "macOS", "Linux"] as const)("explains missing helpers without a host request on %s", async (system) => {
    const { store, host, names, open, sources } = await setup(system, true);
    controller.showHome();
    const button = host.querySelector<HTMLButtonElement>(".home-hosts button")!;
    expect(button.disabled).toBe(true);
    expect(button.textContent).toContain("Open SSH host");
    expect(button.parentElement?.textContent).toContain("Linux helper");
    button.click();
    controller.showSheet("disk");
    store.update({ menu: { kind: "more", x: 0, y: 0 } });
    const menu = host.querySelector<HTMLButtonElement>("#menu button:disabled .menu-detail")!;
    expect(menu.textContent).toContain("Linux helper");
    press(host.querySelector("#menu")!, "End");
    expect(document.activeElement?.textContent).not.toContain("Open SSH");
    controller.closeMenu();
    controller.setCommandsOpen(true);
    const input = host.querySelector<HTMLInputElement>(".commands-input")!;
    input.value = "ssh";
    input.dispatchEvent(new Event("input"));
    const command = host.querySelector<HTMLElement>('.commands-item[aria-disabled="true"]')!;
    expect(command.textContent).toContain("Linux helper");
    press(input, "Enter");
    command.click();
    expect(store.get().commandsOpen).toBe(true);
    expect(store.get().hostDialog).toBeNull();
    expect(names).not.toHaveBeenCalled();
    expect(open).not.toHaveBeenCalled();
    expect(sources).not.toHaveBeenCalled();
    controller.setCommandsOpen(false);
  });

  it("restores focus on dismissal and ignores cancelled touches on the backdrop", async () => {
    const { host, store, open } = await setup("Linux", false);
    const opener = document.createElement("button");
    const app = host.querySelector("#app")!;
    app.append(opener);
    opener.focus();
    const root = host.querySelector<HTMLElement>("#host-root")!;
    const input = host.querySelector<HTMLInputElement>("#host-name")!;
    const close = root.querySelector<HTMLButtonElement>(".review-close")!;
    const cancel = root.querySelector<HTMLButtonElement>(".review-actions .is-quiet")!;
    const tapBackdrop = () => {
      for (const type of ["pointerdown", "pointerup", "click"]) {
        root.dispatchEvent(new PointerEvent(type, { pointerType: "touch", bubbles: true }));
      }
    };
    for (const dismiss of [() => close.click(), () => cancel.click(), () => press(input, "Escape"), () => root.click(), tapBackdrop]) {
      controller.hosts.openDialog();
      expect(document.activeElement).toBe(input);
      expect(input.value).toBe("");
      expect(app.hasAttribute("inert")).toBe(true);
      input.value = "example";
      input.click();
      root.dispatchEvent(new PointerEvent("pointerdown", { pointerType: "touch", bubbles: true }));
      root.dispatchEvent(new PointerEvent("pointercancel", { pointerType: "touch", bubbles: true }));
      expect(store.get().hostDialog).not.toBeNull();
      dismiss();
      expect(store.get().hostDialog).toBeNull();
      expect(app.hasAttribute("inert")).toBe(false);
      expect(document.activeElement).toBe(opener);
    }
    expect(open).not.toHaveBeenCalled();
  });

  it("explains the Linux copy before submission and accepts only one Enter while busy", async () => {
    const { store, host, open } = await setup("macOS", false);
    controller.hosts.openDialog();
    const input = host.querySelector<HTMLInputElement>("#host-name")!;
    const connect = host.querySelector<HTMLButtonElement>(".host-form [type=submit]")!;
    expect(document.activeElement).toBe(input);
    const note = host.querySelector("#" + connect.getAttribute("aria-describedby"))!.textContent;
    for (const word of ["Linux", "matching version", "~", "sudo", "compiler"]) expect(note).toContain(word);
    expect(open).not.toHaveBeenCalled();
    input.value = "example";
    press(input, "Enter");
    press(input, "Enter");
    expect(connect.disabled).toBe(true);
    expect(input.readOnly).toBe(true);
    expect(open).toHaveBeenCalledExactlyOnceWith("example", "~");
    press(input, "Escape");
    await Promise.resolve();
    expect(store.get().hostDialog).toBeNull();
  });
});
