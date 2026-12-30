// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import type { Controller } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountMenu } from "../src/views/menu.ts";

describe("the menu of the narrow top bar", () => {
  it("gives the key back to the button that opened it when Tab or Esc closes it", () => {
    document.body.innerHTML = `<button id="more" type="button">more</button><div id="menu" hidden></div>`;
    const store = createStore<AppState>(initialState("light"));
    const controller = {
      closeMenu: () => store.update({ menu: null }),
      toggleLabels: () => {},
      togglePanel: () => {},
      rescan: async () => {},
    } as unknown as Controller;
    const box = document.getElementById("menu")!;
    mountMenu(box, store, controller, true);
    const more = document.getElementById("more")!;
    for (const close of [() => document.activeElement!.dispatchEvent(new KeyboardEvent("keydown", { key: "Tab", bubbles: true, cancelable: true })), () => controller.closeMenu()]) {
      more.focus();
      store.update({ menu: { kind: "more", x: 0, y: 0 } });
      expect(box.contains(document.activeElement)).toBe(true);
      close();
      expect(box.hidden).toBe(true);
      expect(document.activeElement).toBe(more);
    }
  });
});

describe("outside a context menu", () => {
  it("uses the first press only for dismissal, leaves the second and a new right click alone", () => {
    document.body.innerHTML = '<button id="outside">Mark</button><div id="menu" hidden></div>';
    const store = createStore<AppState>(initialState("light"));
    const controller = { closeMenu: () => store.update({ menu: null }) } as unknown as Controller;
    const box = document.getElementById("menu")!;
    const outside = document.getElementById("outside")!;
    mountMenu(box, store, controller, false);
    const open = () => store.update({ menu: { kind: "group", slot: 1, folder: 0, x: 10, y: 10 } });
    const presses: number[] = [];
    let clicks = 0;
    outside.addEventListener("pointerdown", (e) => presses.push(e.button));
    outside.addEventListener("click", () => clicks++);
    const press = (button: number) => {
      outside.dispatchEvent(new PointerEvent("pointerdown", { bubbles: true, cancelable: true, button, pointerId: 1 }));
      outside.dispatchEvent(new PointerEvent("pointerup", { bubbles: true, button, pointerId: 1 }));
      if (!button) outside.dispatchEvent(new MouseEvent("click", { bubbles: true, cancelable: true, detail: 1 }));
    };
    open();
    press(0);
    expect(store.get().menu).toBeNull();
    expect([presses, clicks]).toEqual([[], 0]);
    press(0);
    expect([presses, clicks]).toEqual([[0], 1]);
    open();
    press(2);
    expect([presses, clicks]).toEqual([[0, 2], 1]);
  });
});
