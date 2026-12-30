// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import type { SetView } from "../src/api/set.ts";
import { Kind, type ChildItem, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { DOUBLE_CLICK_MS, mountChildList } from "../src/views/childlist.ts";
import { placeHoldLeft } from "../src/views/placehold.ts";
import { el } from "../src/views/dom.ts";
import { mountMenu } from "../src/views/menu.ts";

const item = (id: number, name: string, patch: Partial<ChildItem> = {}): ChildItem => ({
  id,
  name,
  kind: Kind.Dir,
  allocated: 10,
  logical: 10,
  files: 1,
  group: 0,
  created: null,
  modified: null,
  ...patch,
});
const top: NodeInfo = {
  scanId: 1,
  id: 1,
  name: "top",
  path: "/r/top",
  kind: Kind.Dir,
  allocated: 100,
  logical: 100,
  files: 3,
  dirs: 2,
  created: null,
  modified: null,
  deletable: true,
  protected: null,
  ancestors: [{ id: 0, name: "/r" }],
};
const on = { state: "idle", scanId: 1, rootPath: "/r", deleteEnabled: true, revealEnabled: true } as unknown as ScanStatus;
const emptySet: SetView = { scanId: 1, revision: 1, places: 0, present: 0, allocated: 0, files: 0, kept: 0, members: [], warnings: [] };

function rig(patch: Partial<AppState> = {}) {
  const parts = { title: el("h2"), summary: el("div"), list: el("ol"), more: el("button") as HTMLButtonElement };
  parts.list.tabIndex = 0;
  document.body.replaceChildren(parts.list);
  const store = createStore<AppState>({
    ...initialState("light", "auto"),
    phase: "ready",
    status: on,
    deleteSet: emptySet,
    panelOpen: true,
    current: top,
    children: { dirId: 1, total: 3, loading: false, items: [item(10, "a"), item(11, "b"), item(12, "mnt", { notEntered: true })] },
    ...patch,
  });
  const calls: string[] = [];
  const controller = {
    select: (id: number | null) => {
      calls.push(`select ${id}`);
      store.update({ selection: id });
    },
    navigateTo: (id: number) => void calls.push(`enter ${id}`),
    hoverList: () => undefined,
    clearHover: () => undefined,
    deleteListRow: (id: number) => void calls.push(`delete ${id}`),
    set: { toggle: (id: number | null) => void calls.push(`set ${id}`) },
    itemDelete: { start: (id: number) => void calls.push(`start ${id}`) },
  } as unknown as Controller;
  mountChildList(parts, store, controller, 200, true);
  const row = (id: number) => parts.list.querySelector<HTMLElement>(`li[data-id="${id}"]`)!;
  return { parts, store, calls, row };
}

describe("the signs of the index, as in the folder menu", () => {
  it("ends every row in the mark square and the cross, after the share, shown at once; the name starts the row", () => {
    const { row } = rig();
    const r = row(10);
    expect([...r.children].map((c) => c.className)).toEqual(["name", "size", "share", "row-signs"]);
    expect(r.querySelector(".name")!.firstElementChild!.tagName).toBe("B");
    const [mark, remove] = [...r.querySelector(".row-signs")!.children] as HTMLButtonElement[];
    expect(mark!.className).toContain("sign-mark");
    expect(mark!.getAttribute("aria-disabled")).toBe("false");
    expect(mark!.dataset.hint).toBe("Mark to delete · M");
    expect(remove!.className).toContain("sign-delete");
    expect(remove!.hidden).toBe(false);
    expect(remove!.dataset.hint).toBe("Delete now… · ⌘⌫");
  });

  it("has the same click rule: a click selects, a double click enters, a sign acts on its row without selecting it", () => {
    const { row, calls } = rig();
    row(10).querySelector<HTMLElement>(".name b")!.click();
    row(10).dispatchEvent(new MouseEvent("dblclick", { bubbles: true }));
    row(11).querySelector<HTMLButtonElement>(".sign-mark")!.click();
    row(11).querySelector<HTMLButtonElement>(".sign-delete")!.click();
    row(11).querySelector<HTMLButtonElement>(".sign-mark")!.dispatchEvent(new MouseEvent("dblclick", { bubbles: true }));
    expect(calls).toEqual(["select 10", "enter 10", "set 11", "delete 11"]);
  });

  it("clears the selection at once on a click on the selected row; a double click enters and selects no text", () => {
    const { row, calls, store } = rig();
    const click = (target: Element, detail: number) => target.dispatchEvent(new MouseEvent("click", { bubbles: true, detail }));
    const down = (target: Element, detail: number) => {
      const e = new MouseEvent("mousedown", { bubbles: true, cancelable: true, detail });
      target.dispatchEvent(e);
      return e.defaultPrevented;
    };
    click(row(10).querySelector(".name b")!, 1);
    expect(store.get().selection).toBe(10);
    click(row(10).querySelector(".name b")!, 1);
    expect(store.get().selection).toBeNull();
    // The place block holds its content for the time of a double click.
    expect(placeHoldLeft()).toBeGreaterThan(DOUBLE_CLICK_MS - 50);
    // A double click: the first click selects, the second does nothing, then the row is entered.
    click(row(11), 1);
    expect(down(row(11), 2)).toBe(true);
    click(row(11), 2);
    row(11).dispatchEvent(new MouseEvent("dblclick", { bubbles: true }));
    expect(calls).toEqual(["select 10", "select null", "select 11", "enter 11"]);
    expect(down(row(11).querySelector(".name b")!, 1)).toBe(false);
  });

  it("shows the signs only on the row under the pointer, in focus, selected or with a state of the marks; the column stays", () => {
    const css = readFileSync(join(__dirname, "../src/styles/layout.css"), "utf8");
    const rule = css.slice(css.indexOf(".list .row:not("), css.indexOf("}", css.indexOf(".list .row:not(")));
    for (const part of [":hover", ":focus-within", '[aria-selected="true"]', ".is-in", ".is-through", ".is-kept", ".has-inside", "visibility: hidden"]) expect(rule).toContain(part);
    // Only the index: the folder menu keeps its signs on every row.
    expect(rule).not.toContain("chain");
  });

  it("has the same keys on the focused row: Right to the square and the cross, Left back, M and Mod+Backspace act on that row", () => {
    const { row, calls } = rig();
    row(11).focus();
    const key = (k: string, init: KeyboardEventInit = {}) =>
      (document.activeElement as HTMLElement).dispatchEvent(new KeyboardEvent("keydown", { key: k, bubbles: true, cancelable: true, ...init }));
    key("ArrowRight");
    expect(document.activeElement).toBe(row(11).querySelector(".sign-mark"));
    key("ArrowRight");
    expect(document.activeElement).toBe(row(11).querySelector(".sign-delete"));
    key("ArrowLeft");
    key("ArrowLeft");
    expect(document.activeElement).toBe(row(11));
    key("m");
    key("Backspace", { metaKey: true });
    // Left on the row itself keeps its meaning in the index (one level up): the list leaves the key to the page.
    expect(key("ArrowLeft")).toBe(true);
    expect(calls).toEqual(["set 11", "delete 11"]);
  });

  it("marks the focused row with the key M of the Russian layout (ь)", () => {
    const { row, calls } = rig();
    row(11).focus();
    row(11).dispatchEvent(new KeyboardEvent("keydown", { key: "ь", code: "KeyM", bubbles: true, cancelable: true }));
    expect(calls).toEqual(["set 11"]);
  });

  it("shows no cross where the action is not possible, and keeps the column", () => {
    const { row, store } = rig();
    // A folder the scan did not enter.
    expect(row(12).querySelector<HTMLButtonElement>(".sign-delete")!.hidden).toBe(true);
    expect(row(12).querySelector<HTMLButtonElement>(".sign-mark")!.getAttribute("aria-disabled")).toBe("true");
    expect(row(12).querySelector(".row-signs")).not.toBeNull();
    // The details of the selected row say the server may not delete it.
    store.update({ selection: 10, selectionInfo: { ...top, id: 10, name: "a", path: "/r/top/a", deletable: false, protected: "a protected folder" } });
    expect(row(10).querySelector<HTMLButtonElement>(".sign-delete")!.hidden).toBe(true);
    // A delete that runs: the signs stay in view, off, with a hint that says why.
    store.update({ deletion: { phase: "confirming", name: "b", path: "/r/top/b", progress: null, message: null } });
    const cross = row(11).querySelector<HTMLButtonElement>(".sign-delete")!;
    expect([cross.hidden, cross.getAttribute("aria-disabled"), cross.dataset.hint]).toEqual([false, "true", "Wait for the delete to finish."]);
    const mark = row(11).querySelector<HTMLButtonElement>(".sign-mark")!;
    expect([mark.getAttribute("aria-disabled"), mark.dataset.hint]).toEqual(["true", "Wait for the delete to finish to mark items."]);
  });

  describe("rows the server may never delete, as the top-level folders of /", () => {
    const disk = (withField: boolean) => {
      const prot = (id: number, name: string) => item(id, name, withField ? { deletable: false, protected: "a top-level folder of the disk" } : {});
      return { dirId: 1, total: 3, loading: false, items: [prot(20, "Applications"), prot(21, "Users"), prot(22, "System")] };
    };
    const usersInfo: NodeInfo = { ...top, id: 21, name: "Users", path: "/r/top/Users", deletable: false, protected: "a top-level folder of the disk" };
    const look = (r: HTMLElement) =>
      [".sign-mark", ".sign-delete", ".sign-lock"].map((c) => {
        const b = r.querySelector<HTMLElement>(c)!;
        return b.hidden ? "-" : b.getAttribute("aria-disabled") === "true" ? "off" : "on";
      });

    it("the cause of the empty selected row: without the fact in the children, only the selected row knew it, the others offered a cross", () => {
      const { row, store } = rig({ children: disk(false) });
      store.update({ selection: 21, selectionInfo: usersInfo });
      expect(look(row(20))).toEqual(["on", "on", "-"]);
      // The selected row now shows the lock with the reason, not an empty place.
      expect(look(row(21))).toEqual(["-", "-", "on"]);
    });

    it("with the fact in the children every such row is the same: a quiet lock with the reason of the server, never a cross", () => {
      const { row, store } = rig({ children: disk(true) });
      for (const id of [20, 21, 22]) expect(look(row(id))).toEqual(["-", "-", "on"]);
      expect(row(21).querySelector<HTMLElement>(".sign-lock")!.dataset.hint).toBe("Cannot be deleted: a top-level folder of the disk");
      store.update({ selection: 21, selectionInfo: usersInfo });
      expect(look(row(21))).toEqual(["-", "-", "on"]);
      // The lock acts on nothing: a click on it selects its row, as a click on the row.
      row(22).querySelector<HTMLElement>(".sign-lock")!.click();
      expect(store.get().selection).toBe(22);
    });

    it("an ordinary selected row shows both signs", () => {
      const { row, store } = rig();
      store.update({ selection: 10, selectionInfo: { ...top, id: 10, name: "a", path: "/r/top/a", deletable: true } });
      expect(look(row(10))).toEqual(["on", "on", "-"]);
      expect(row(10).getAttribute("aria-selected")).toBe("true");
    });
  });

  it("has no signs while delete is off", () => {
    const { parts } = rig({ status: { ...on, deleteEnabled: false } });
    expect(parts.list.classList.contains("has-signs")).toBe(false);
    expect(parts.list.querySelector(".row-signs")).toBeNull();
  });

  it("shows the hint of a sign on hover, the same as in the folder menu", () => {
    const { row } = rig();
    row(10).querySelector(".sign-delete")!.dispatchEvent(new PointerEvent("pointerover", { bubbles: true, pointerType: "mouse" }));
    expect(document.getElementById("sign-hint")!.hidden).toBe(false);
    expect(document.getElementById("sign-hint")!.textContent).toBe("Delete now… · ⌘⌫");
  });

  it("gives the same words and keys to the signs of a row of the index and of the folder menu", () => {
    const { row, store } = rig();
    const box = el("div", { class: "menu" });
    document.body.append(box);
    mountMenu(box, store, { canReveal: false, setChainHot: () => undefined } as unknown as Controller, true);
    const chain = [
      { id: 1, name: "top", isDir: true, slot: 0, size: 100, current: true, item: false, entity: null, deletable: true },
      { id: 10, name: "a", isDir: true, slot: 1, size: 10, current: false, item: true, entity: null, deletable: true },
    ];
    store.update({ menu: { kind: "chain", key: 1, itemId: 10, info: null, rows: chain, hot: 1, x: 0, y: 0 } });
    const words = (r: Element) => [...r.querySelectorAll<HTMLElement>(".sign-act")].map((b) => [b.className, b.dataset.hint, b.getAttribute("aria-label"), b.hidden]);
    expect(words(box.querySelector('.chain-row[data-row="1"]')!)).toEqual(words(row(10)));
  });
});
