// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { Kind, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore, type Store } from "../src/state/store.ts";
import { commandList } from "../src/views/commands.ts";
import { bindKeys, deleteHint, keyAction, shortcutLabel } from "../src/views/keys.ts";
import { mountMenu } from "../src/views/menu.ts";

function node(partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id: 7,
    name: "dev",
    path: "/Users/x/dev",
    kind: Kind.Dir,
    allocated: 2_500_000_000,
    logical: 2_400_000_000,
    files: 1200,
    dirs: 80,
    created: null,
    modified: null,
    deletable: true,
    protected: null,
    ancestors: [{ id: 0, name: "/Users/x" }],
    ...partial,
  };
}

const on = { state: "idle", scanId: 1, rootPath: "/Users/x", deleteEnabled: true, revealEnabled: true } as unknown as ScanStatus;
const item = node({ id: 9, name: "build", path: "/Users/x/dev/build", ancestors: [{ id: 0, name: "/Users/x" }, { id: 7, name: "dev" }] });

function state(patch: Partial<AppState> = {}): AppState {
  return { ...initialState("light"), phase: "ready", status: on, current: node(), ...patch };
}

/** A controller that only records the calls the keys and the command list make. */
function recorder(store: Store<AppState>) {
  const calls: { start: unknown[][]; notices: string[]; ups: number } = { start: [], notices: [], ups: 0 };
  const controller = {
    itemDelete: { start: (...args: unknown[]) => void calls.start.push(args) },
    notify: (text: string) => void calls.notices.push(text),
    goUp: () => void calls.ups++,
    showSheet: (sheet: AppState["sheet"]) => store.update({ sheet }),
    closeMenu: () => store.update({ menu: null }),
    setCommandsOpen: (open: boolean) => store.update({ commandsOpen: open }),
  } as unknown as Controller;
  return { controller, calls };
}

function keys(patch: Partial<AppState>, mac = true) {
  const store = createStore(state(patch));
  const { controller, calls } = recorder(store);
  const target = new EventTarget() as Window;
  bindKeys(target, store, controller, () => {}, mac);
  const press = (key: string, mods: KeyboardEventInit = {}) => target.dispatchEvent(new KeyboardEvent("keydown", { key, cancelable: true, ...mods }));
  return { store, calls, press };
}

describe("the key of Delete now", () => {
  it("is Mod+Backspace, written as Finder writes it", () => {
    const key = (k: string, mods: Partial<KeyboardEvent> = {}, mac = true) =>
      keyAction({ key: k, code: "", altKey: false, metaKey: false, ctrlKey: false, shiftKey: false, ...mods }, mac);
    expect(key("Backspace", { metaKey: true })).toBe("delete");
    expect(key("Backspace", { ctrlKey: true }, false)).toBe("delete");
    expect(key("Backspace", { ctrlKey: true })).toBeNull();
    expect(key("Backspace")).toBe("up");
    expect(shortcutLabel("delete", true)).toBe("⌘⌫");
    expect(shortcutLabel("delete", false)).toBe("Ctrl+Backspace");
  });

  it("starts the same delete as the link, with the id of the selection, else of the shown folder; never the scan root", () => {
    const a = keys({ selection: 9, selectionInfo: item });
    a.press("Backspace", { metaKey: true });
    expect(a.calls.start).toEqual([[9]]);
    const b = keys({});
    b.press("Backspace", { metaKey: true });
    expect(b.calls.start).toEqual([[7]]);
    const c = keys({ current: node({ id: 0, ancestors: [] }) });
    c.press("Backspace", { metaKey: true });
    const d = keys({ selection: 9, selectionInfo: item, status: { ...on, deleteEnabled: false } });
    d.press("Backspace", { metaKey: true });
    expect([c.calls.start, d.calls.start]).toEqual([[], []]);
  });

  it("does nothing in a text field or while a menu is open", () => {
    const a = keys({ selection: 9, selectionInfo: item, menu: { kind: "more", x: 0, y: 0 } });
    a.press("Backspace", { metaKey: true });
    expect(a.calls.start).toEqual([]);
  });
});

describe("Backspace and Delete never delete", () => {
  it("say the key of the delete for a selection that may be deleted, and do not go up", () => {
    const a = keys({ selection: 9, selectionInfo: item });
    a.press("Backspace");
    a.press("Delete");
    expect(a.calls.notices).toEqual(["To delete build, press ⌘⌫", "To delete build, press ⌘⌫"]);
    expect([a.calls.ups, a.calls.start.length]).toEqual([0, 0]);
    expect(deleteHint(state({ selection: 9, selectionInfo: item }), "Delete", false)).toBe("To delete build, press Ctrl+Backspace");
  });

  it("Backspace with no selection still goes up; Delete names the shown folder", () => {
    const a = keys({});
    a.press("Backspace");
    expect(a.calls.ups).toBe(1);
    a.press("Delete");
    expect(a.calls.notices).toEqual(["To delete dev, press ⌘⌫"]);
  });

  it("goes up as before when delete is off or the selection may not be deleted", () => {
    const a = keys({ selection: 9, selectionInfo: item, status: { ...on, deleteEnabled: false } });
    a.press("Backspace");
    a.press("Delete");
    const b = keys({ selection: 9, selectionInfo: { ...item, deletable: false } });
    b.press("Backspace");
    expect([a.calls.ups, b.calls.ups]).toEqual([1, 1]);
    expect([...a.calls.notices, ...b.calls.notices]).toEqual([]);
  });
});

describe("the command list", () => {
  it("opens the review before a delete command from the disk", () => {
    const set = { scanId: 1, revision: 1, places: 1, present: 1, allocated: 10, files: 1, kept: 0, members: [], warnings: [] };
    const store = createStore(state({ deleteSet: set }));
    const { controller, calls } = recorder(store);
    const command = () => commandList(store.get(), controller, () => {}, store).find((c) => c.id === "delete-set")!;
    expect(command().label).toContain("Review");
    command().run();
    expect(store.get().sheet).toBe("set");
    expect(calls.start).toEqual([]);
    expect(command().label).toContain("Delete the marked items");
  });

  it("offers mark and Undo in a review-only session, without a delete action", () => {
    const set = { scanId: 1, revision: 1, places: 1, present: 1, allocated: 10, files: 1, kept: 0, members: [], warnings: [] };
    const store = createStore(state({
      status: { ...on, reviewEnabled: true, deleteEnabled: false },
      deleteSet: set, selection: 9, selectionInfo: { ...item, deletable: false },
    }));
    const { controller } = recorder(store);
    const ids = commandList(store.get(), controller, () => {}, store).map((c) => c.id);
    expect(ids).toEqual(expect.arrayContaining(["set", "undo", "clear-set"]));
    expect(ids).not.toContain("delete-set");
    expect(ids).not.toContain("delete");
  });

  it("lists Delete now with its key and starts the same delete", () => {
    const store = createStore(state({ selection: 9, selectionInfo: item }));
    const { controller, calls } = recorder(store);
    const command = commandList(store.get(), controller, () => {}, store).find((c) => c.id === "delete")!;
    expect(command.label).toBe("Delete build now…");
    expect(command.shortcut).toBe("delete");
    command.run();
    expect(calls.start).toEqual([[9]]);
    store.update({ selection: null, selectionInfo: null, current: node({ id: 0, ancestors: [] }) });
    expect(commandList(store.get(), controller, () => {}, store).some((c) => c.id === "delete")).toBe(false);
  });
});

describe("the command list while a delete runs", () => {
  it("keeps the mark and delete commands in the list, off: the second column says so and a run only says why", () => {
    const set = { scanId: 1, revision: 1, places: 1, present: 1, allocated: 10, files: 1, kept: 0, members: [], warnings: [] };
    const store = createStore(state({ selection: 9, selectionInfo: item, deleteSet: set as never, setDeletion: { phase: "removing", progress: null, message: null } }));
    const { controller, calls } = recorder(store);
    const list = commandList(store.get(), controller, () => {}, store);
    const off = list.filter((c) => c.detail === "after the delete").map((c) => c.id);
    expect(off).toEqual(expect.arrayContaining(["set", "delete", "undo", "clear-set", "delete-set"]));
    for (const c of list.filter((c) => c.detail === "after the delete")) c.run();
    expect(calls.start).toEqual([]);
    expect(new Set(calls.notices)).toEqual(new Set(["Wait for the delete to finish to mark items.", "Wait for the delete to finish."]));
  });
});

describe("the folder menu", () => {
  const rows = [
    { id: 7, name: "dev", isDir: true, slot: 0, size: 100, current: true, item: false, entity: null, deletable: true },
    { id: 8, name: "app", isDir: true, slot: 1, size: 60, current: false, item: false, entity: null, deletable: true },
    { id: 9, name: "build", isDir: true, slot: 2, size: 50, current: false, item: true, entity: null, deletable: null },
  ];

  function menu(patch: Partial<AppState> = {}) {
    document.body.innerHTML = `<div id="menu" class="menu" hidden></div>`;
    const box = document.getElementById("menu")!;
    const store = createStore(
      state({ deleteSet: { scanId: 1, revision: 1, places: 0, present: 0, allocated: 0, files: 0, kept: 0, members: [], warnings: [] }, ...patch }),
    );
    const calls: string[] = [];
    const notices: string[] = [];
    const controller = {
      canReveal: false,
      notify: (text: string) => void notices.push(text),
      selectChainRow: (i: number) => void calls.push(`select ${i}`),
      chooseChainRow: (i: number) => void calls.push(`enter ${i}`),
      deleteChainRow: (i: number) => void calls.push(`delete ${i}`),
      toggleChainRowSet: (i: number) => void calls.push(`set ${i}`),
      copyPath: (id: number) => void calls.push(`copy ${id}`),
      setChainHot: (i: number) => {
        const m = store.get().menu;
        if (m?.kind === "chain") store.update({ menu: { ...m, hot: i } });
      },
      closeMenu: () => store.update({ menu: null }),
    } as unknown as Controller;
    mountMenu(box, store, controller, true);
    store.update({ menu: { kind: "chain", key: 1, itemId: 9, info: null, rows, hot: 2, x: 10, y: 10 } });
    const row = (i: number) => box.querySelector<HTMLElement>(`.chain-row[data-row="${i}"]`)!;
    const filled = () => {
      const m = store.get().menu as Extract<AppState["menu"], { kind: "chain" }>;
      store.update({ menu: { ...m, rows: rows.map((r) => ({ ...r, deletable: r.deletable ?? true })) } });
    };
    return { box, store, calls, notices, row, filled };
  }

  it("marks the selected name like the path line, in red at medium weight without an underline", () => {
    const { row, store } = menu({ selection: 8 });
    const style = document.createElement("style");
    style.textContent = ":root { --c-accent: red; --fw-medium: 500; }" + readFileSync(join(__dirname, "../src/styles/skin.css"), "utf8");
    document.head.append(style);
    try {
      const selected = row(1).querySelector<HTMLElement>(".chain-name")!;
      const name = getComputedStyle(selected);
      expect(name.color).toBe("red");
      expect(name.fontWeight).toBe("500");
      expect(name.textDecoration).toBe("none");
      store.update({ selection: 9 });
      expect(row(1).classList.contains("is-selected")).toBe(false);
      expect(row(2).classList.contains("is-selected")).toBe(true);
    } finally {
      style.remove();
    }
  });

  it("a click selects a row, a double click or Enter enters it; the square of a row marks it, the cross deletes it", () => {
    const { calls, row } = menu();
    row(1).querySelector<HTMLElement>(".chain-name")!.click();
    row(1).dispatchEvent(new MouseEvent("dblclick", { bubbles: true }));
    row(1).dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true }));
    row(1).querySelector<HTMLButtonElement>(".sign-delete")!.click();
    row(0).querySelector<HTMLButtonElement>(".sign-mark")!.click();
    row(1).dispatchEvent(new KeyboardEvent("keydown", { key: "Backspace", metaKey: true, bubbles: true }));
    row(1).dispatchEvent(new KeyboardEvent("keydown", { key: "m", bubbles: true }));
    // A double click on a sign is two clicks on the sign, never an entry.
    row(1).querySelector<HTMLButtonElement>(".sign-mark")!.dispatchEvent(new MouseEvent("dblclick", { bubbles: true }));
    expect(calls).toEqual(["select 1", "enter 1", "enter 1", "delete 1", "set 0", "delete 1", "set 1"]);
  });

  it("marks a row with the key M of the Russian layout (ь)", () => {
    const { calls, row } = menu();
    row(1).dispatchEvent(new KeyboardEvent("keydown", { key: "ь", code: "KeyM", bubbles: true }));
    expect(calls).toEqual(["set 1"]);
  });

  it("selects no text on a double click of a row", () => {
    const { row } = menu();
    const down = (detail: number) => {
      const e = new MouseEvent("mousedown", { bubbles: true, cancelable: true, detail });
      row(1).querySelector(".chain-name")!.dispatchEvent(e);
      return e.defaultPrevented;
    };
    expect([down(1), down(2)]).toEqual([false, true]);
  });

  it("ends every row in its two signs, side by side, shown at once, with short words and no name of the row", () => {
    const { box, row } = menu();
    for (const i of [0, 1]) {
      const pair = row(i).lastElementChild!;
      expect(pair.className).toBe("row-signs");
      const [mark, remove] = [...pair.children] as HTMLButtonElement[];
      expect(mark!.className).toContain("sign-mark");
      expect(remove!.className).toContain("sign-delete");
      expect(mark!.getAttribute("aria-disabled")).toBe("false");
      expect(mark!.querySelector(".set-sign")).not.toBeNull();
      expect(remove!.hidden).toBe(false);
      expect(remove!.querySelector("svg.icon")).not.toBeNull();
      expect(remove!.textContent).toBe("");
    }
    // The name comes first: no square at the left edge of a row.
    expect(row(1).firstElementChild!.className).toBe("chain-name");
    expect(row(1).querySelector(".sign-mark")!.getAttribute("aria-label")).toBe("Mark to delete");
    expect(row(1).querySelector(".sign-mark")!.getAttribute("aria-keyshortcuts")).toBe("M");
    expect(row(1).querySelector(".sign-delete")!.getAttribute("aria-label")).toBe("Delete now…");
    expect(row(1).querySelector(".sign-delete")!.getAttribute("aria-keyshortcuts")).toBe("Meta+Backspace");
    const words = [...box.querySelectorAll(".sign-act, .menu-item")].flatMap((b) => [b.getAttribute("aria-label") ?? "", (b as HTMLElement).dataset.hint ?? "", b.textContent ?? ""]);
    for (const name of ["dev", "app", "build"]) for (const w of words) expect(w).not.toContain(name);
    for (const b of box.querySelectorAll(".sign-act")) {
      expect(b.getAttribute("title")).toBe("");
      expect(b.querySelector(".set-sign")?.getAttribute("title") ?? "").toBe("");
    }
  });

  it("shows the hint of a sign with its key on hover and on focus, and hides it again", () => {
    const { row } = menu();
    const hint = () => document.getElementById("sign-hint");
    const remove = row(1).querySelector<HTMLButtonElement>(".sign-delete")!;
    remove.dispatchEvent(new PointerEvent("pointerover", { bubbles: true, pointerType: "mouse" }));
    expect(hint()!.hidden).toBe(false);
    expect(hint()!.textContent).toBe("Delete now… · ⌘⌫");
    row(1).querySelector<HTMLElement>(".chain-name")!.dispatchEvent(new PointerEvent("pointerover", { bubbles: true, pointerType: "mouse" }));
    expect(hint()!.hidden).toBe(true);
    row(1).querySelector<HTMLButtonElement>(".sign-mark")!.focus();
    expect(hint()!.hidden).toBe(false);
    expect(hint()!.textContent).toBe("Mark to delete · M");
    expect(row(1).querySelector(".sign-mark")!.getAttribute("aria-describedby")).toBe("sign-hint");
  });

  it("reaches the signs by the keys: Right to the square, then to the cross; Left back", () => {
    const { row } = menu();
    row(1).focus();
    const key = (k: string) => (document.activeElement as HTMLElement).dispatchEvent(new KeyboardEvent("keydown", { key: k, bubbles: true }));
    key("ArrowRight");
    expect(document.activeElement).toBe(row(1).querySelector(".sign-mark"));
    key("ArrowRight");
    expect(document.activeElement).toBe(row(1).querySelector(".sign-delete"));
    key("ArrowRight");
    expect(document.activeElement).toBe(row(1).querySelector(".sign-delete"));
    key("ArrowLeft");
    expect(document.activeElement).toBe(row(1).querySelector(".sign-mark"));
    key("ArrowLeft");
    expect(document.activeElement).toBe(row(1));
  });

  it("shows Delete only where the server may delete; a row without it keeps the room of the sign", () => {
    const { store, row, filled } = menu();
    expect(row(1).querySelector<HTMLButtonElement>(".sign-delete")!.hidden).toBe(false);
    // The item row before its details are here: no cross and no mark toggle, the columns stay.
    expect(row(2).querySelector<HTMLButtonElement>(".sign-delete")!.hidden).toBe(true);
    expect(row(2).querySelector<HTMLButtonElement>(".sign-mark")!.getAttribute("aria-disabled")).toBe("true");
    expect(row(2).children.length).toBe(row(1).children.length);
    filled();
    expect(row(2).querySelector<HTMLButtonElement>(".sign-delete")!.hidden).toBe(false);
    expect(row(2).querySelector<HTMLButtonElement>(".sign-mark")!.getAttribute("aria-disabled")).toBe("false");
    expect(row(0).classList.contains("is-selected")).toBe(false);
    store.update({ selection: 8 });
    expect([row(0), row(1)].map((r) => r.classList.contains("is-selected"))).toEqual([false, true]);
  });

  it("copies the exact ancestor by icon, C or Ctrl+C without acting on the leaf", () => {
    const { row, calls, filled } = menu();
    filled();
    const parent = row(1);
    parent.focus();
    for (const ctrlKey of [true, false]) {
      parent.dispatchEvent(new KeyboardEvent("keydown", { key: "c", code: "KeyC", ctrlKey, bubbles: true }));
    }
    parent.querySelector<HTMLButtonElement>(".chain-copy")!.click();
    expect(calls).toEqual(["copy 8", "copy 8", "copy 8"]);
  });

  it("has the labelled Mark and Delete now of the clicked item above Reveal and Copy path, with their keys, acting on its row", () => {
    const { box, calls, filled } = menu();
    const labels = () => [...box.querySelectorAll<HTMLElement>(".menu-item:not([hidden]) .menu-label")].map((l) => l.textContent);
    // The item's details are not here yet: no dead item.
    expect(labels()).toEqual(["Copy path"]);
    filled();
    expect(labels()).toEqual(["Mark to delete", "Delete now…", "Copy path"]);
    expect([...box.querySelectorAll<HTMLElement>(".menu-item:not([hidden]) .menu-key")].map((k) => k.textContent)).toEqual(["M", "⌘⌫", ""]);
    box.querySelector<HTMLButtonElement>(".item-mark")!.click();
    box.querySelector<HTMLButtonElement>(".item-delete")!.click();
    expect(calls).toEqual(["set 2", "delete 2"]);
    // Up and Down reach them; hidden ones are skipped.
    box.querySelector<HTMLElement>(`.chain-row[data-row="2"]`)!.focus();
    box.querySelector<HTMLElement>(`.chain-row[data-row="2"]`)!.dispatchEvent(new KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true }));
    expect(document.activeElement).toBe(box.querySelector(".item-mark"));
    document.activeElement!.dispatchEvent(new KeyboardEvent("keydown", { key: "m", code: "KeyM", bubbles: true }));
    document.activeElement!.dispatchEvent(new KeyboardEvent("keydown", { key: "m", code: "KeyM", bubbles: true, repeat: true }));
    expect(calls).toEqual(["set 2", "delete 2", "set 2"]);
    const remove = box.querySelector<HTMLButtonElement>(".item-delete")!;
    remove.focus();
    remove.dispatchEvent(new KeyboardEvent("keydown", { key: "Backspace", metaKey: true, bubbles: true }));
    expect(calls.at(-1)).toBe("delete 2");
  });

  it("has no labelled Mark or Delete now while delete is off; while a delete runs they are off", () => {
    const off = menu({ status: { ...on, deleteEnabled: false } });
    expect(off.box.querySelector(".item-mark, .item-delete, .sign-act")).toBeNull();
    const running = { phase: "confirming" as const, name: "a", path: "/r/a", progress: null, message: null };
    const busy = menu({ deletion: running });
    busy.filled();
    const mark = busy.box.querySelector<HTMLButtonElement>(".item-mark")!;
    mark.focus();
    mark.dispatchEvent(new KeyboardEvent("keydown", { key: "m", code: "KeyM", bubbles: true }));
    const remove = busy.box.querySelector<HTMLButtonElement>(".item-delete")!;
    remove.focus();
    remove.dispatchEvent(new KeyboardEvent("keydown", { key: "Backspace", metaKey: true, bubbles: true }));
    expect(busy.notices).toEqual(["Wait for the delete to finish to mark items.", "Wait for the delete to finish."]);
    expect(busy.calls).toEqual([]);
    expect([...busy.box.querySelectorAll<HTMLElement>(".item-mark, .item-delete")].map((b) => [b.hidden, b.getAttribute("aria-disabled")])).toEqual([
      [false, "true"],
      [false, "true"],
    ]);
  });

  it("uses the clicked chain head for the labelled actions even with a deeper row", () => {
    const { box, store, calls, row } = menu();
    const shown = store.get().menu;
    if (shown?.kind !== "chain") throw new Error("Missing chain");
    const chain = rows.map((r) => ({ ...r, item: r.id === 8, deletable: true, slot: r.current ? 0 : 1 }));
    store.update({ menu: { ...shown, key: 2, rows: chain, itemId: 8, hot: 1 } });
    expect(document.activeElement).toBe(row(1));
    box.querySelector<HTMLButtonElement>(".item-mark")!.click();
    box.querySelector<HTMLButtonElement>(".item-delete")!.click();
    [...box.querySelectorAll<HTMLButtonElement>(".menu-item")].at(-1)!.click();
    expect(calls).toEqual(["set 1", "delete 1", "copy 8"]);
  });

  it("is compact: at most 400 px wide, the two signs in one 46 px column after the share, no actions that show only on hover", () => {
    const css = readFileSync(join(__dirname, "../src/styles/layout.css"), "utf8");
    const rule = (selector: string) => css.slice(css.indexOf(`${selector} {`), css.indexOf("}", css.indexOf(`${selector} {`)));
    expect(rule(".menu.is-chain")).toContain("max-width: min(400px");
    expect(rule(".chain-rows.has-signs .chain-row")).toContain("grid-template-columns: minmax(0, 1fr) 8ch 5ch 46px;");
    expect(rule(".row-signs")).toContain("width: 46px");
    expect(rule(".sign-act")).toContain("width: 22px");
    expect(css).not.toMatch(/(\.chain-row|\.row)(:hover|\.is-hot|\.hover)[^{]*\.(sign-act|row-signs)[^{]*\{[^}]*(visibility|display)/);
  });
});
