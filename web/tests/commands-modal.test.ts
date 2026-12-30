// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import type { Controller } from "../src/app/controller.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { bindKeys } from "../src/views/keys.ts";
import { createModal, modalOpen } from "../src/views/modal.ts";

describe("the command box and an open modal overlay", () => {
  it("ignores Mod+K while a modal overlay is open, so the box never shows inert", () => {
    document.body.innerHTML = `<div id="app"></div><div id="review"><section id="box" tabindex="-1"></section></div>`;
    const modal = createModal(document.getElementById("review")!, document.getElementById("box")!);
    const store = createStore(initialState("light"));
    const controller = { setCommandsOpen: (open: boolean) => store.update({ commandsOpen: open }) } as unknown as Controller;
    const target = new EventTarget() as Window;
    bindKeys(target, store, controller, () => {}, true);
    const cmdK = () => target.dispatchEvent(new KeyboardEvent("keydown", { key: "k", metaKey: true, cancelable: true }));
    modal.open();
    expect(modalOpen()).toBe(true);
    cmdK();
    expect(store.get().commandsOpen).toBe(false);
    modal.close();
    expect(modalOpen()).toBe(false);
    cmdK();
    expect(store.get().commandsOpen).toBe(true);
  });
});
