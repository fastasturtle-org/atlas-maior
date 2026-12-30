// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import { ApiError } from "../src/api/errors.ts";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import { Controller } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { bindKeys, escapeStep } from "../src/views/keys.ts";
import { mountMenu } from "../src/views/menu.ts";
import { makeServer, sampleLayout } from "./helpers.ts";

function node(id: number): NodeInfo {
  return {
    id, scanId: 1, name: id ? "item-" + id : "demo", path: id ? "/demo/item-" + id : "/demo",
    kind: id ? Kind.File : Kind.Dir, allocated: 100, logical: 100, files: 1, dirs: 0,
    ancestors: id ? [{ id: 0, name: "/demo" }] : [], created: null, modified: null,
    deletable: false, protected: null,
  };
}

function pending(patch: Partial<AppState> = {}) {
  const { api } = makeServer();
  api.pinScan(1);
  const replies = new Map<number, { ok(): void; fail(error: Error): void }>();
  api.node = (id) => new Promise((resolve, reject) => {
    replies.set(id, { ok: () => resolve(node(id)), fail: reject });
  });
  api.sshHosts = async () => ["test-host"];
  const store = createStore<AppState>({
    ...initialState("light"), phase: "ready", current: node(0), layout: sampleLayout(),
    status: { scanId: 1, sshSources: true } as AppState["status"], ...patch,
  });
  const controller = new Controller(api, store, { hash: () => "", push() {}, replace() {} });
  const first = controller.openChainMenu(2, 20, 30);
  const finish = async () => {
    replies.get(2)!.ok();
    await first;
  };
  return { store, controller, replies, first, finish };
}

describe("while a map menu is loading", () => {
  it("keeps a new selection even if the user later returns to the original selection", async () => {
    const { store, controller, finish } = pending({ selection: 2 });
    controller.select(3);
    controller.select(2);
    await finish();
    expect(store.get().selection).toBe(2);
    expect(store.get().selectionInfo?.id).toBe(2);
    expect(store.get().menu).toBeNull();
  });

  it("keeps Find open and ignores the reply even after Find closes", async () => {
    for (const close of [false, true]) {
      const { store, controller, finish } = pending();
      controller.setCommandsOpen(true);
      if (close) controller.setCommandsOpen(false);
      await finish();
      expect(store.get().commandsOpen).toBe(!close);
      expect(store.get().menu).toBeNull();
    }
  });

  it("does not cover a host dialog or a list of recognized items", async () => {
    const host = pending();
    host.controller.hosts.openDialog();
    await host.finish();
    expect(host.store.get().hostDialog?.names).toEqual(["test-host"]);
    expect(host.store.get().menu).toBeNull();
    const matches = pending();
    matches.store.update({ matchesOpen: true });
    await matches.finish();
    expect(matches.store.get().menu).toBeNull();
  });

  it("lets a competing file request win in either response order", async () => {
    for (const newestFirst of [true, false]) {
      const { store, controller, replies, finish } = pending();
      const last = controller.openChainMenu(3, 70, 90);
      if (!newestFirst) {
        await finish();
        expect(store.get().menu).toBeNull();
      }
      replies.get(3)!.ok();
      await last;
      if (newestFirst) await finish();
      expect(store.get().menu).toMatchObject({ kind: "chain", itemId: 3, x: 70, y: 90 });
    }
  });

  it("uses the latest pointer position when two menus share a node read", async () => {
    const { store, controller, finish } = pending();
    const last = controller.openChainMenu(2, 70, 90);
    await finish();
    await last;
    expect(store.get().menu).toMatchObject({ kind: "chain", itemId: 2, x: 70, y: 90 });
    expect(controller.menuPending).toBe(false);
  });

  it("keeps the request when the current aggregate's details arrive", async () => {
    const layout = sampleLayout();
    const aggregate = { layout, slot: 5, parent: null };
    const { store, finish } = pending({ layout, aggregate });
    store.update({ aggregate: { ...aggregate, parent: node(1) }, hoverInfo: node(3) });
    await finish();
    expect(store.get().menu).toMatchObject({ kind: "chain", itemId: 2 });
  });

  it("keeps a newer small-items menu, row menu or More menu", async () => {
    for (const kind of ["group", "item", "more"]) {
      const { store, controller, finish } = pending();
      if (kind === "group") controller.openGroupMenu(5, 50, 80);
      else if (kind === "item") controller.openMenu(3, false, 50, 80);
      else controller.openMoreMenu(50, 80);
      await finish();
      expect(store.get().menu).toMatchObject({ kind, x: 50, y: 80 });
    }
  });

  it("cancels while loading the second sheet's root", async () => {
    const { store, controller, replies, first } = pending({ current: node(1), sheet: "set" });
    replies.get(2)!.ok();
    await Promise.resolve();
    expect(replies.has(0)).toBe(true);
    controller.closeMenu();
    replies.get(0)!.ok();
    await first;
    expect(store.get().menu).toBeNull();
  });

  it("ignores an obsolete item error but still observes a rejected credential", async () => {
    const old = pending();
    old.controller.closeMenu();
    old.replies.get(2)!.fail(new Error("obsolete"));
    await old.first;
    expect(old.store.get().error).toBeNull();
    expect(old.store.get().notice).toBeNull();
    const denied = pending();
    denied.controller.closeMenu();
    denied.replies.get(2)!.fail(new ApiError(403, "forbidden", "expired"));
    await denied.first;
    expect(denied.store.get().phase).toBe("no-token");
  });

  it("cancels on a fresh press without swallowing it, blur or resize", async () => {
    for (const type of ["pointerdown", "blur", "resize"]) {
      document.body.innerHTML = '<div id="menu" hidden></div><button id="outside">Find</button>';
      const { store, controller, finish } = pending();
      mountMenu(document.getElementById("menu")!, store, controller, false);
      if (type === "pointerdown") {
        const press = new PointerEvent(type, { bubbles: true, cancelable: true, button: 0 });
        const outside = document.getElementById("outside")!;
        let received = false;
        outside.addEventListener(type, () => { received = true; });
        outside.dispatchEvent(press);
        expect(received).toBe(true);
        expect(press.defaultPrevented).toBe(false);
      } else window.dispatchEvent(new Event(type));
      await finish();
      expect(store.get().menu).toBeNull();
      document.body.replaceChildren();
    }
  });

  it("Escape cancels the request before clearing the existing selection", async () => {
    const { store, controller, finish } = pending({ selection: 3 });
    bindKeys(window, store, controller, () => {}, false);
    const escape = () => document.body.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
    escape();
    await finish();
    expect(store.get().selection).toBe(3);
    expect(store.get().menu).toBeNull();
    escape();
    expect(store.get().selection).toBeNull();
    expect(escapeStep({ ...store.get(), commandsOpen: true }, false, true)).toBe("commands");
    expect(escapeStep({ ...store.get(), matchesOpen: true }, false, true)).toBe("matches");
    expect(escapeStep({ ...store.get(), hostDialog: { busy: false, names: [], error: null } }, true, true)).toBe("host");
  });
});
