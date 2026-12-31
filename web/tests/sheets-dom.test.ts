// @vitest-environment happy-dom
import { describe, expect, it, vi } from "vitest";
import type { Controller } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { bindKeys, keyAction, shortcutLabel } from "../src/views/keys.ts";
import { mountRail, mountSheetSwitch, themeSwitch } from "../src/views/rail.ts";
import { createPalette } from "../src/colors/palette.ts";
import type { SetView } from "../src/api/set.ts";
import type { ScanStatus } from "../src/api/types.ts";

const status = (partial: Partial<ScanStatus> = {}): ScanStatus =>
  ({
    state: "ready",
    rootPath: "/r",
    scanId: 1,
    scanning: null,
    ready: { files: 1, dirs: 1, allocated: 142e9, logical: 142e9, errors: 0, elapsedMs: 1, finishedUnixMs: 0 },
    error: null,
    volume: null,
    deleteEnabled: true,
    deleteState: "idle",
    set: { revision: 1, places: 0 },
    setDeleteState: "idle",
    build: null,
    ...partial,
  }) as ScanStatus;

const setView = (places: number, allocated: number): SetView => ({
  scanId: 1,
  revision: 2,
  places,
  present: places,
  allocated,
  files: 3,
  kept: 0,
  members: [],
  warnings: [],
});


describe("sheet keys", () => {
  it("are 1 and 2 without a modifier", () => {
    expect(keyAction({ key: "1", code: "Digit1", altKey: false, metaKey: false, ctrlKey: false, shiftKey: false })).toBe("sheet1");
    expect(keyAction({ key: "2", code: "Digit2", altKey: false, metaKey: false, ctrlKey: false, shiftKey: false })).toBe("sheet2");
    expect(keyAction({ key: "2", code: "Digit2", altKey: false, metaKey: true, ctrlKey: false, shiftKey: false }, true)).toBeNull();
    expect(shortcutLabel("sheet2", true)).toBe("2");
  });

  function keys() {
    document.body.innerHTML = `<input id="field" type="text" /><div id="map" tabindex="0"></div>`;
    const store = createStore(initialState("light"));
    const controller = { showSheet: vi.fn((sheet) => store.update({ sheet })) } as unknown as Controller;
    bindKeys(window, store, controller, () => {}, true);
    const press = (target: Element, key: string) => {
      const event = new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true });
      target.dispatchEvent(event);
      return event;
    };
    return { store, controller, press };
  }

  it("switch the sheet from the page", () => {
    const { store, press } = keys();
    press(document.getElementById("map")!, "2");
    expect(store.get().sheet).toBe("set");
    press(document.getElementById("map")!, "1");
    expect(store.get().sheet).toBe("disk");
  });

  it("does not apply map shortcuts through a focused tab of another machine", () => {
    const pane = document.createElement("section");
    pane.innerHTML = '<div class="rail-source"><button>Other disk</button></div>';
    const button = pane.querySelector("button")!;
    const store = createStore<AppState>({ ...initialState("light"), phase: "ready", status: status() });
    const controller = { set: { undo: vi.fn() }, rescan: vi.fn(), showSheet: vi.fn() };
    const theme = vi.fn();
    bindKeys(pane as unknown as Window, store, controller as unknown as Controller, theme, false);
    for (const [key, modifiers] of [["z", { ctrlKey: true }], ["r", { shiftKey: true }], ["2", {}], ["m", {}]] as const) {
      button.dispatchEvent(new KeyboardEvent("keydown", { key, bubbles: true, ...modifiers }));
    }
    expect(controller.set.undo).not.toHaveBeenCalled();
    expect(controller.rescan).not.toHaveBeenCalled();
    expect(controller.showSheet).not.toHaveBeenCalled();
    button.dispatchEvent(new KeyboardEvent("keydown", { key: "t", bubbles: true }));
    expect(theme).toHaveBeenCalledOnce();
  });

  it("go into a text field and into the command box, not to the sheets", () => {
    const { store, controller, press } = keys();
    const event = press(document.getElementById("field")!, "2");
    expect(event.defaultPrevented).toBe(false);
    store.update({ commandsOpen: true });
    press(document.getElementById("map")!, "2");
    expect(controller.showSheet).not.toHaveBeenCalled();
    expect(store.get().sheet).toBe("disk");
  });
});

describe("the rail", () => {
  function rail() {
    document.body.innerHTML = `<nav id="rail"></nav>`;
    const root = document.getElementById("rail")!;
    const store = createStore<AppState>({ ...initialState("light"), phase: "ready", status: status() });
    const controller = { showSheet: vi.fn((sheet) => store.update({ sheet })) } as unknown as Controller;
    const theme = vi.fn();
    mountRail(root, store, controller, theme, true);
    const tab = (sheet: string) => root.querySelector<HTMLButtonElement>(`.rail-tab[data-sheet=${sheet}]`)!;
    return { root, store, controller, theme, tab };
  }

  it("places Home above the one pair of map tabs and keeps the theme switch at the foot", () => {
    const { root } = rail();
    expect([...root.querySelectorAll<HTMLElement>(".rail-tab")].map((t) => t.dataset.sheet)).toEqual(["home", "disk", "set"]);
    expect(root.textContent).not.toContain("+");
    expect([...root.children].map((c) => c.className)).toEqual(["rail-tab rail-home", "rail-tabs", "rail-theme"]);
  });

  it("binds two folders of one SSH host to separate sheet controls without sharing the local total", () => {
    const { root, store, tab, controller } = rail();
    const go = vi.fn();
    Object.assign(controller, { hosts: { showSheet: go } });
    const phone = document.createElement("div");
    mountSheetSwitch(phone, store, controller, false);
    const picker = phone.querySelector("select")!;
    expect(picker.hidden).toBe(true);
    const a = { id: "h-aaaaaaaaaa", host: "build", path: "~/work", state: "ready" as const, problem: null };
    const b = { ...a, id: "h-bbbbbbbbbb", path: "~/archive" };
    store.update({ hosts: [a, b], status: status({ sshSources: true }), deleteSet: setView(1, 8.96e9) });
    expect(picker.hidden).toBe(false);
    expect([...picker.options].map((o) => o.textContent)).toEqual(["This computer · /r", "build · ~/work", "build · ~/archive"]);
    expect(tab("set").textContent).toContain("8.96");
    const review = root.querySelector<HTMLButtonElement>('[data-source="h-bbbbbbbbbb"] [data-source-sheet="set"]')!;
    expect(review.textContent).not.toContain("8.96");
    expect(review.getAttribute("aria-label")).toContain("build · ~/archive");
    expect(review.hasAttribute("aria-keyshortcuts")).toBe(false);
    review.click();
    expect(go).toHaveBeenCalledWith(b.id, "set");
    store.update({ pendingMarks: 1 });
    expect(picker.disabled).toBe(true);
    review.click();
    expect(go).toHaveBeenCalledOnce();
    expect(tab("disk").disabled).toBe(false);
    store.update({ pendingMarks: 0 });
    picker.value = a.id;
    picker.dispatchEvent(new Event("change"));
    expect(go).toHaveBeenLastCalledWith(a.id, "disk");
  });

  it("shows the sheet of a tab on a click and marks it open", () => {
    const { tab, store } = rail();
    expect(tab("disk").classList.contains("is-open")).toBe(true);
    expect(tab("set").classList.contains("is-quiet")).toBe(true);
    tab("set").click();
    expect(store.get().sheet).toBe("set");
    expect(tab("set").classList.contains("is-open")).toBe(true);
    expect(tab("set").getAttribute("aria-current")).toBe("page");
    expect(tab("disk").classList.contains("is-open")).toBe(false);
  });

  it("changes only the text of tab II when the set changes", () => {
    const { tab, store } = rail();
    const button = tab("set");
    const parts = [...button.children];
    store.update({ status: status({ set: { revision: 2, places: 1 } }), deleteSet: setView(1, 8.96e9) });
    expect(tab("set")).toBe(button);
    expect([...button.children]).toEqual(parts);
    expect(button.querySelector(".rail-sum")!.textContent).toBe("8.96 GB");
    expect(button.querySelector<HTMLElement>(".rail-sign")!.hidden).toBe(false);
    expect(button.classList.contains("is-quiet")).toBe(false);
  });

  it("reads \"deleting\" in place of the sum on tab II while the delete of the set removes", () => {
    const { tab, store } = rail();
    store.update({ status: status({ set: { revision: 2, places: 1 } }), deleteSet: setView(1, 8.96e9) });
    const sum = () => tab("set").querySelector(".rail-sum")!.textContent;
    expect(sum()).toBe("8.96 GB");
    store.update({ setDeletion: { phase: "removing", progress: null, message: null } });
    expect(sum()).toBe("deleting");
    expect(tab("set").classList.contains("is-quiet")).toBe(false);
    store.update({ setDeletion: { phase: "done", progress: null, message: null } });
    expect(sum()).toBe("8.96 GB");
  });

  it("calls attention to a paused folder instead of promising zero bytes", () => {
    const { tab, store } = rail();
    const set = setView(1, 0);
    set.present = 0;
    set.members = [{ entry: 7, id: null, pausedId: 5, path: "/r/work", isDir: false, allocated: 0,
      files: 0, keptAllocated: 0, kept: [], changed: "This folder contains a mounted folder." }];
    store.update({ deleteSet: set });
    expect(tab("set").querySelector(".rail-sum")!.textContent).toBe("paused");
    expect(tab("set").querySelector<HTMLElement>(".rail-sign")!.hidden).toBe(true);
  });

  it("switches the theme with its foot icon", () => {
    const { root, theme } = rail();
    root.querySelector<HTMLButtonElement>(".rail-theme")!.click();
    expect(theme).toHaveBeenCalledOnce();
  });

  it("shows the sign of the theme in view and names what a click gives", () => {
    expect(themeSwitch("light", true)).toEqual({ on: "sun", checked: false, title: `Night theme (${shortcutLabel("theme", true)})` });
    expect(themeSwitch("dark", false)).toEqual({ on: "moon", checked: true, title: `Day theme (${shortcutLabel("theme", false)})` });
  });

  it("is one switch with a sun and a moon; the strong sign follows the scheme", () => {
    const { root, store } = rail();
    const button = root.querySelector<HTMLButtonElement>(".rail-theme")!;
    const on = () => [...button.querySelectorAll<HTMLElement>(".theme-sign.is-on")].map((s) => s.dataset.sign);
    expect([...button.querySelectorAll<HTMLElement>(".theme-sign")].map((s) => s.dataset.sign)).toEqual(["sun", "moon"]);
    expect(button.getAttribute("role")).toBe("switch");
    expect(button.getAttribute("aria-label")).toBe("Night theme");
    expect(button.getAttribute("aria-checked")).toBe("false");
    expect(on()).toEqual(["sun"]);
    expect(button.title).toMatch(/^Night theme/);
    store.update({ palette: createPalette("dark") });
    expect(button.getAttribute("aria-checked")).toBe("true");
    expect(on()).toEqual(["moon"]);
    expect(button.title).toMatch(/^Day theme/);
  });
});
