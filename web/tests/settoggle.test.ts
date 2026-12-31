// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { MockNode } from "../mock/tree.ts";
import { ApiError } from "../src/api/errors.ts";
import type { SetMember, SetView } from "../src/api/set.ts";
import { Kind } from "../src/api/types.ts";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { formatFigure } from "../src/format/format.ts";
import { layoutSetMarks, SetMark } from "../src/model/setmarks.ts";
import { childPath, insideText, moveWords, placeState, setMove, SET_WORDS } from "../src/model/setstate.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountChildList } from "../src/views/childlist.ts";
import { byId } from "../src/views/dom.ts";
import { foundCommands } from "../src/views/found.ts";
import { fillIcons } from "../src/views/icons.ts";
import { runAction } from "../src/views/keys.ts";
import { mountLegend } from "../src/views/legend.ts";
import { mountLocator } from "../src/views/locator.ts";
import { mountMenu } from "../src/views/menu.ts";
import { mountPlace } from "../src/views/place.ts";
import { mountStatusBar } from "../src/views/statusbar.ts";
import { makeServer } from "./helpers.ts";

const flush = () => new Promise<void>((resolve) => setImmediate(resolve));
const settle = async () => {
  for (let i = 0; i < 40; i++) await flush();
};

function member(path: string, entry: number, partial: Partial<SetMember> = {}): SetMember {
  return { entry, path, id: entry * 10, isDir: true, allocated: 1000, files: 1, keptAllocated: 0, changed: null, kept: [], ...partial };
}

function view(members: SetMember[]): SetView {
  return { scanId: 1, revision: 3, places: members.length, present: members.length, allocated: 0, files: 0, kept: 0, members, warnings: [] };
}

describe("the state of a place in the delete set", () => {
  const kept = { entry: 9, path: "/r/t/c", id: 90, allocated: 50, files: 1, changed: null, unsure: null };
  const set = view([member("/r/t", 1, { kept: [kept] }), member("/r/p/a/x", 2, { allocated: 1e9 }), member("/r/p/b", 3, { allocated: 2.3e9 })]);
  const sign = (path: string) => placeState(set, path).sign;

  it("has four states: in the set, with its folder, kept (a kept item or under one), not in the set", () => {
    expect(sign("/r/t")).toBe("in");
    expect(sign("/r/t/a")).toBe("through");
    expect(sign("/r/t/a/deep/file")).toBe("through");
    expect(sign("/r/t/c")).toBe("kept");
    expect(sign("/r/t/c/f")).toBe("kept");
    expect(sign("/r/q")).toBe("none");
    expect(sign("/r/tt")).toBe("none");
    expect(placeState(null, "/r/t").sign).toBe("none");
  });

  it("gives each state its one action, and never a folder above", () => {
    const move = (path: string) => setMove(placeState(set, path));
    expect(move("/r/q")).toEqual({ kind: "add" });
    expect(move("/r/t")).toEqual({ kind: "remove", entry: 1 });
    expect(move("/r/t/a")).toEqual({ kind: "keep" });
    expect(move("/r/t/c")).toEqual({ kind: "unkeep", entry: 9 });
    expect(move("/r/t/c/f")).toEqual({ kind: "under-kept", entry: 9, keptPath: "/r/t/c" });
    expect(moveWords(move("/r/q"), "q")).toBe("Mark q to delete");
    expect(moveWords(move("/r/t"), "t")).toBe("Unmark t");
    expect(moveWords(move("/r/t/a"), "a")).toBe("Exclude a");
    expect(moveWords(move("/r/t/c"), "c")).toBe("Mark c to delete");
    expect(moveWords(move("/r/t/c/f"), "f")).toBeNull();
  });

  it("marks a folder outside the set that holds places of the set, from the set body; a gone place does not count", () => {
    expect(placeState(set, "/r/p").inside).toEqual({ count: 2, bytes: 3.3e9 });
    expect(placeState(set, "/r/p/a").inside).toEqual({ count: 1, bytes: 1e9 });
    expect(insideText({ count: 2, bytes: 3.3e9 })).toBe(`2 items marked to delete inside, ${formatFigure(3.3e9)}`);
    // A member itself and a place in the set have their own sign, not the mark.
    expect(placeState(set, "/r/p/b").inside).toBeNull();
    expect(placeState(set, "/r").inside).toEqual({ count: 3, bytes: 1000 + 1e9 + 2.3e9 });
    const gone = view([member("/r/g/x", 1, { id: null })]);
    expect(placeState(gone, "/r/g").inside).toBeNull();
  });

  it("an added folder that took the places inside it is in the set itself", () => {
    const absorbed = view([member("/r/p", 4, { kept: [{ ...kept, path: "/r/p/a/x/k" }] })]);
    expect(placeState(absorbed, "/r/p").sign).toBe("in");
    expect(placeState(absorbed, "/r/p/a/x").sign).toBe("through");
    expect(placeState(absorbed, "/r/p/a/x/k").sign).toBe("kept");
    expect(placeState(absorbed, "/r/p").inside).toBeNull();
  });

  it("reads paths with a slash at the end and folders right under /", () => {
    const top = view([member("/t/", 1)]);
    expect(placeState(top, "/t").sign).toBe("in");
    expect(placeState(top, "/t/x").sign).toBe("through");
    expect(placeState(top, "/").inside).toEqual({ count: 1, bytes: 1000 });
    expect(childPath("/", "t")).toBe("/t");
    expect(childPath("/r", "t")).toBe("/r/t");
  });
});

type Control = "M" | "Shift-click" | "toggle" | "row sign" | "menu square" | "search sign";
const CONTROLS: Control[] = ["M", "Shift-click", "toggle", "row sign", "menu square", "search sign"];

describe("the one toggle on the page", () => {
  let controller: Controller | null = null;
  beforeEach(() => vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] }));
  afterEach(() => {
    controller?.stop();
    vi.useRealTimers();
    document.body.replaceChildren();
  });

  async function page(deleteOn = true) {
    const { server, api } = makeServer(deleteOn ? { delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } } : {});
    const html = new DOMParser().parseFromString(readFileSync("index.html", "utf8"), "text/html");
    document.body.replaceChildren(...[...html.body.childNodes].map((n) => document.importNode(n, true)));
    const body = document.body;
    byId(body, "app").dataset.layout = "dock";
    fillIcons(body);
    const store = createStore(initialState("light"));
    let hash = "";
    const history: HashHistory = { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
    controller = new Controller(api, store, history, DEFAULT_TIMING, async () => {});
    const c = controller;
    mountLocator(byId(body, "path"), store, c);
    mountChildList({ title: byId(body, "list-title"), summary: byId(body, "list-summary"), list: byId(body, "list"), more: byId(body, "list-more") }, store, c, 200);
    mountPlace(byId(body, "place"), store, c, true);
    mountMenu(byId(body, "menu"), store, c, true, () => {});
    mountLegend(
      { mode: byId(body, "key-mode"), classes: byId(body, "key-classes"), signs: byId(body, "key-signs"), scale: byId(body, "key-scale"), band: byId(body, "legend"), names: byId(body, "names") },
      store,
      c,
    );
    mountStatusBar({ scan: byId(body, "status-scan"), map: byId(body, "status-map"), message: byId(body, "status-message"), bar: byId(body, "status"), sheet: byId(body, "sheet-status") }, store, () => c.runNotice());
    c.resize(900, 700, 1);
    await c.start();
    server.finishScan();
    await c.poll();
    await settle();
    const tree = server.currentTree!;
    const dirsOf = (n: MockNode) => n.children.filter((x) => x.kind === Kind.Dir && x.children.filter((y) => y.kind === Kind.Dir).length >= 1 && x.children.length >= 2);
    const a = dirsOf(tree.root)[0]!;
    const b = dirsOf(a)[0]!;
    const cNode = b.children[0]!;
    const calls: string[] = [];
    vi.spyOn(api, "addToSet").mockImplementation(async function (this: unknown, id: number, revision: number) {
      calls.push(`add ${id}`);
      return Object.getPrototypeOf(api).addToSet.call(api, id, revision);
    });
    vi.spyOn(api, "removeFromSet").mockImplementation(async (e, revision) => {
      calls.push(`remove ${String(e)}`);
      return Object.getPrototypeOf(api).removeFromSet.call(api, e, revision);
    });
    vi.spyOn(api, "keepInSet").mockImplementation(async (id, revision) => {
      calls.push(`keep ${id}`);
      return Object.getPrototypeOf(api).keepInSet.call(api, id, revision);
    });
    vi.spyOn(api, "unkeepInSet").mockImplementation(async (e, revision) => {
      calls.push(`unkeep ${e}`);
      return Object.getPrototypeOf(api).unkeepInSet.call(api, e, revision);
    });
    const undo = vi.spyOn(api, "undoSet");
    return { server, api, store, c, a, b, cNode, calls, undo, body };
  }

  type Page = Awaited<ReturnType<typeof page>>;

  /** Shows the folder of the target with the target selected, after the set changed on the server. */
  async function show(p: Page, folder: MockNode, target: MockNode) {
    await p.c.poll();
    await settle();
    await p.c.navigateTo(folder.id);
    await settle();
    p.c.select(target.id);
    await settle();
  }

  async function press(p: Page, control: Control, target: MockNode) {
    const state = p.store.get();
    switch (control) {
      case "M":
        runAction("set", p.store, p.c, () => {});
        break;
      case "Shift-click": {
        const slot = state.layout!.slotOf.get(target.id)!;
        expect(slot).toBeGreaterThan(0);
        p.c.shiftClickSlot(slot);
        break;
      }
      case "toggle":
        p.body.querySelector<HTMLButtonElement>("#place .set-toggle")!.click();
        break;
      case "row sign":
        p.body.querySelector<HTMLElement>(`#list li[data-id="${target.id}"] .set-sign`)!.click();
        break;
      case "menu square": {
        await p.c.openChainMenu(target.id, Number.NaN, Number.NaN);
        await settle();
        const rows = [...p.body.querySelectorAll<HTMLElement>("#menu .chain-row")];
        rows.at(-1)!.querySelector<HTMLElement>(".sign-mark")!.click();
        break;
      }
      case "search sign": {
        const item = { id: target.id, name: target.name, kind: target.kind, parentId: target.parent!.id, parentPath: target.parent!.path, allocated: target.allocated, modified: null };
        const found = foundCommands({ phase: "done", query: target.name, scanId: state.status!.scanId, items: [item], total: 1 }, p.c, 600, state.status!.rootPath, state);
        const cells = found.rows[0]!.cells!();
        const host = document.createElement("li");
        host.append(...cells);
        host.querySelector<HTMLElement>(".set-sign")!.click();
        break;
      }
    }
    await settle();
  }

  for (const control of CONTROLS) {
    it(`${control}: adds outside the set, removes a member, keeps and stops keeping inside a set folder`, async () => {
      const p = await page();
      const { a, b, server, calls } = p;
      // Not in the set: add.
      await show(p, a, b);
      await press(p, control, b);
      expect(calls).toEqual([`add ${b.id}`]);
      expect(server.set.members.map((m) => m.path)).toEqual([b.path]);
      // In the set: remove.
      calls.length = 0;
      const member = server.set.members[0]!.entry;
      await show(p, a, b);
      await press(p, control, b);
      expect(calls).toEqual([`remove ${member}`]);
      expect(server.set.members).toEqual([]);
      // In the set with its folder: keep; the folder above stays a member.
      server.set.add(a.path);
      calls.length = 0;
      await show(p, a, b);
      await press(p, control, b);
      expect(calls).toEqual([`keep ${b.id}`]);
      expect(server.set.members.map((m) => [m.path, m.kept.map((k) => k.path)])).toEqual([[a.path, [b.path]]]);
      // A kept item: not keep.
      calls.length = 0;
      const entry = server.set.members[0]!.kept[0]!.entry;
      await show(p, a, b);
      await press(p, control, b);
      expect(calls).toEqual([`unkeep ${entry}`]);
      expect(server.set.members.map((m) => [m.path, m.kept.length])).toEqual([[a.path, 0]]);
    });
  }

  for (const control of CONTROLS) {
    it(`${control} under an exclusion offers navigation, then a separate folder edit`, async () => {
      const p = await page();
      const { a, b, cNode, server, calls, store } = p;
      server.set.add(a.path);
      server.set.keep(b.path);
      const keptEntry = server.set.members[0]!.kept[0]!.entry;
      await show(p, b, cNode);
      const revision = store.get().deleteSet!.revision;
      await press(p, control, cNode);
      expect(calls).toEqual([]);
      expect(store.get().notice).toBe(`Whole folder excluded · ${b.name}`);
      expect(store.get().noticeAction).toBe("Show folder");
      expect(p.body.querySelector("#status-message .notice-action")!.textContent).toBe("Show folder");
      expect(p.body.querySelector("#sheet-status .notice-action")!.textContent).toBe("Show folder");
      p.body.querySelector<HTMLButtonElement>("#status-message .notice-action")!.click();
      await settle();
      expect(calls).toEqual([]);
      expect(store.get().deleteSet!.revision).toBe(revision);
      expect(store.get().current?.path).toBe(a.path);
      expect(store.get().selectionInfo?.path).toBe(b.path);
      expect(store.get().selection).toBe(b.id);
      expect(store.get().panelOpen).toBe(true);
      expect(server.set.members[0]!.kept[0]!.path).toBe(b.path);
      const include = p.body.querySelector<HTMLButtonElement>("#place .set-toggle")!;
      expect(include.querySelector(".label")!.textContent).toBe("Include folder");
      expect(include.title).toContain(`the entire ${b.name} folder`);
      include.click();
      await settle();
      expect(calls).toEqual([`unkeep ${keptEntry}`]);
      expect(server.set.members.map((m) => [m.path, m.kept.length])).toEqual([[a.path, 0]]);
      await p.c.set.undo();
      await settle();
      expect(server.set.members[0]!.kept[0]!.path).toBe(b.path);
    });
  }

  it.each(["missing", "ancestor", "missing scan", "stale scan", "stale revision", "different path"])(
    "never substitutes another folder for an exclusion with a %s target", async (failure) => {
      const p = await page();
      const { a, b, cNode, server, store, calls } = p;
      server.set.add(a.path);
      server.set.keep(b.path);
      await show(p, b, cNode);
      const list = store.get().deleteSet!;
      if (failure === "missing scan") store.update({ status: { ...store.get().status!, scanId: null } });
      if (failure === "missing" || failure === "ancestor") {
        store.update({ deleteSet: { ...list, members: list.members.map((m) => ({
          ...m, kept: m.kept.map((k) => ({ ...k, id: failure === "missing" ? null : a.id })),
        })) } });
      }
      await press(p, "M", cNode);
      if (failure === "missing" || failure === "ancestor" || failure === "missing scan") expect(store.get().noticeAction).toBeNull();
      else expect(store.get().noticeAction).toBe("Show folder");
      if (failure === "stale scan") p.api.pinScan(list.scanId! + 1);
      if (failure === "stale revision") store.update({ deleteSet: { ...list, revision: list.revision + 1 } });
      if (failure === "different path") {
        // Simulate a cached node whose ID now resolves to a different absolute path.
        const current = store.get().current!;
        current.path = b.path + "-moved";
      }
      p.c.runNotice();
      await settle();
      expect(calls).toEqual([]);
      expect(store.get().selection).toBe(cNode.id);
      expect(server.set.members[0]!.kept[0]!.path).toBe(b.path);
    },
  );

  it("with delete off has no toggle and no signs; the first S or Shift-click says why once per page load", async () => {
    const p = await page(false);
    await show(p, p.a, p.b);
    expect(p.body.querySelector<HTMLElement>("#place .set-toggle")!.hidden).toBe(true);
    expect(p.body.querySelector("#list .set-sign")).toBeNull();
    expect(p.body.querySelector<HTMLElement>("#place .delete-now")!.hidden).toBe(true);
    expect(p.body.querySelector<HTMLElement>("#key-signs")!.hidden).toBe(true);
    await press(p, "M", p.b);
    expect(p.store.get().notice).toBe("Delete is off. Start the server with --allow-delete to mark and delete.");
    p.c.runNotice();
    await press(p, "M", p.b);
    await press(p, "Shift-click", p.b);
    expect(p.store.get().notice).toBeNull();
    expect(p.calls).toEqual([]);
  });

  it("shows the sign and the same words in the path line, the index, the chain menu, the search rows, the toggle and the legend", async () => {
    const p = await page();
    const { a, b, cNode, server, store, body } = p;
    server.set.add(a.path);
    server.set.keep(b.path);
    await show(p, a, b);
    const signOf = (e: Element | null) => e?.className.replace(/ is-toggle/, "") ?? null;
    // The kept item everywhere: the dashed square, the path line says the words.
    expect(signOf(body.querySelector(`#list li[data-id="${b.id}"] .set-sign`))).toBe("set-sign is-kept");
    expect(signOf(body.querySelector("#path .loc-set .set-sign"))).toBe("set-sign is-kept");
    expect(body.querySelector<HTMLElement>("#path .loc-set")!.title).toBe(SET_WORDS.kept);
    expect(signOf(body.querySelector("#place .set-toggle .set-sign"))).toBe("set-sign is-kept");
    expect(body.querySelector<HTMLElement>(`#list li[data-id="${b.id}"] .sign-mark`)!.dataset.hint).toBe("Excluded. Mark to delete · M");
    await p.c.openChainMenu(cNode.id, Number.NaN, Number.NaN);
    await settle();
    const menu = [...body.querySelectorAll("#menu .chain-row .set-sign")].map(signOf);
    // The shown folder (the member), the kept folder, the item under it.
    expect(menu).toEqual(["set-sign is-in", "set-sign is-kept", "set-sign is-kept"]);
    p.c.closeMenu();
    const state = store.get();
    const found = foundCommands(
      { phase: "done", query: b.name, scanId: state.status!.scanId, items: [{ id: b.id, name: b.name, kind: b.kind, parentId: a.id, parentPath: a.path, allocated: b.allocated, modified: null }], total: 1 },
      p.c,
      600,
      state.status!.rootPath,
      state,
    );
    const cells = document.createElement("li");
    cells.append(...found.rows[0]!.cells!());
    expect(signOf(cells.querySelector(".set-sign"))).toBe("set-sign is-kept");
    // The member and a place with it: the dense and the light hatch.
    await show(p, server.currentTree!.root, a);
    expect(signOf(body.querySelector(`#list li[data-id="${a.id}"] .set-sign`))).toBe("set-sign is-in");
    expect(body.querySelector<HTMLElement>("#path .loc-set")!.title).toBe(SET_WORDS.in);
    await show(p, a, a.children.find((x) => x.id !== b.id)!);
    expect(body.querySelector<HTMLElement>("#path .loc-set")!.title).toBe(SET_WORDS.through);
    // The legend band has the same three signs.
    expect([...body.querySelectorAll("#key-signs .set-sign")].map(signOf)).toEqual(["set-sign is-in", "set-sign is-through", "set-sign is-kept"]);
    expect([...body.querySelectorAll("#key-signs li")].map((li) => li.textContent)).toEqual(["Marked to delete", "Marked with its folder", "Excluded"]);
  });

  it("the cross of a row of the index starts the one delete of that row; a row the server may not delete says why", async () => {
    const p = await page();
    const { a, api, c, store, body } = p;
    await c.navigateTo(store.get().layout!.rootId);
    await settle();
    const start = vi.spyOn(api, "deleteItem").mockRejectedValue(new ApiError(400, "refused", "Not allowed"));
    body.querySelector<HTMLButtonElement>(`#list li[data-id="${a.id}"] .sign-delete`)!.click();
    await settle();
    expect(start).toHaveBeenCalledWith(a.id, expect.any(Number));
    expect(store.get().selection).toBe(a.id);
    const other = p.server.currentTree!.root.children.find((x) => x.id !== a.id)!;
    const real = Object.getPrototypeOf(api).node;
    vi.spyOn(api, "node").mockImplementation(async (id, signal) => {
      const info = await real.call(api, id, signal);
      return id === other.id ? { ...info, deletable: false, protected: "a folder of the system" } : info;
    });
    await c.deleteListRow(other.id);
    expect(start).toHaveBeenCalledTimes(1);
    expect(store.get().notice).toBe(`${other.name} cannot be deleted: a folder of the system.`);
  });

  it("marks a folder that holds places of the set in the index, the path line and the chain menu, not on the map", async () => {
    const p = await page();
    const { a, b, server, store, body } = p;
    const other = a.children.find((x) => x.id !== b.id)!;
    server.set.add(b.path);
    server.set.add(other.path);
    const root = server.currentTree!.root;
    await show(p, root, a);
    const row = body.querySelector<HTMLElement>(`#list li[data-id="${a.id}"] .set-sign`)!;
    expect(row.className).toContain("is-none");
    expect(row.className).toContain("has-inside");
    expect(body.querySelector<HTMLElement>(`#list li[data-id="${a.id}"] .sign-mark`)!.dataset.hint).toBe(
      `2 items marked to delete inside, ${formatFigure(b.allocated + other.allocated)}. Mark to delete · M`,
    );
    expect(body.querySelector("#path .loc-set .set-sign")!.className).toContain("has-inside");
    expect(body.querySelector<HTMLElement>("#path .loc-set")!.title).toBe(`2 items marked to delete inside, ${formatFigure(b.allocated + other.allocated)}`);
    await p.c.openChainMenu(a.id, Number.NaN, Number.NaN);
    await settle();
    expect(body.querySelector("#menu .chain-row.is-item .set-sign")!.className).toContain("has-inside");
    p.c.closeMenu();
    // The map has no such mark: the block of the folder is not marked, only the places inside.
    const state = store.get();
    const marks = layoutSetMarks(state.layout, state.deleteSet, state.current)!;
    expect(marks[state.layout!.slotOf.get(a.id)!]).toBe(SetMark.None);
  });

  it("repaints the signs of the rows when the set changes, without new rows", async () => {
    const p = await page();
    await show(p, p.a, p.b);
    const row = p.body.querySelector(`#list li[data-id="${p.b.id}"]`)!;
    await press(p, "row sign", p.b);
    expect(p.body.querySelector(`#list li[data-id="${p.b.id}"]`)).toBe(row);
    expect(row.querySelector(".set-sign")!.className).toContain("is-in");
  });

  it("Undo of each notice posts set/undo with the revision of its change, and Mod+Z with the newest one", async () => {
    const p = await page();
    const { a, b, server, store, undo, body } = p;
    await show(p, a, b);
    await press(p, "M", b);
    const added = server.set.revision;
    expect(store.get().notice).toBe(`Marked ${b.name} (${formatFigure(b.allocated)}) to delete`);
    expect(body.querySelector("#status-message .notice-action")!.textContent).toBe("Undo");
    body.querySelector<HTMLButtonElement>("#status-message .notice-action")!.click();
    await settle();
    expect(undo).toHaveBeenCalledWith(added);
    expect(server.set.members).toEqual([]);
    expect(store.get().notice).toBe(`Undone: marked ${b.name} (${formatFigure(b.allocated)}) to delete`);
    expect(store.get().noticeAction).toBeNull();
    // The mark released the selection. Pick the same file again.
    expect(store.get().selection).toBeNull();
    p.c.select(b.id);
    await settle();
    await press(p, "M", b);
    const again = server.set.revision;
    expect(body.querySelector("#sheet-status .notice-action")!.textContent).toBe("Undo");
    body.querySelector<HTMLButtonElement>("#sheet-status .notice-action")!.click();
    await settle();
    expect(undo).toHaveBeenLastCalledWith(again);
    expect(server.set.members).toEqual([]);
    // Mod+Z: the newest revision that the page knows.
    p.c.select(b.id);
    await settle();
    await press(p, "M", b);
    await press(p, "row sign", b);
    expect(server.set.members).toEqual([]);
    const newest = server.set.revision;
    runAction("undo", store, p.c, () => {});
    await settle();
    expect(undo).toHaveBeenLastCalledWith(newest);
    expect(server.set.members.map((m) => m.path)).toEqual([b.path]);
    expect(store.get().deleteSet!.members.map((m) => m.path)).toEqual([b.path]);
  });

  it("an Undo after another change of the set says that nothing was undone", async () => {
    const p = await page();
    const { a, b, server, store, undo, body } = p;
    await show(p, a, b);
    await press(p, "M", b);
    const mine = server.set.revision;
    // Another page changes the set.
    server.set.add(a.children.find((x) => x.id !== b.id)!.path);
    body.querySelector<HTMLButtonElement>("#status-message .notice-action")!.click();
    await settle();
    expect(undo).toHaveBeenCalledWith(mine);
    expect(store.get().notice).toBe("The marks changed in the meantime; nothing was undone.");
    expect(server.set.members.length).toBe(2);
    expect(store.get().deleteSet!.members.length).toBe(2);
  });

  it("Clear asks no question, names what it took, and Undo puts back the places and their kept items", async () => {
    const p = await page();
    const { a, b, server, store, body } = p;
    const other = server.currentTree!.root.children.find((x) => x.id !== a.id && x.kind === Kind.Dir)!;
    server.set.add(a.path);
    server.set.keep(b.path);
    server.set.add(other.path);
    await show(p, a, b);
    const confirm = vi.fn(() => true);
    vi.stubGlobal("confirm", confirm);
    const set = store.get().deleteSet!;
    await p.c.set.clear();
    await settle();
    expect(confirm).not.toHaveBeenCalled();
    expect(server.set.members).toEqual([]);
    expect(store.get().notice).toBe(`Unmarked all: 2 items, ${formatFigure(set.allocated)}`);
    body.querySelector<HTMLButtonElement>("#status-message .notice-action")!.click();
    await settle();
    expect(server.set.members.map((m) => [m.path, m.kept.map((k) => k.path)])).toEqual([
      [a.path, [b.path]],
      [other.path, []],
    ]);
    vi.unstubAllGlobals();
  });

  it("a remove of several places is one change with one Undo", async () => {
    const p = await page();
    const { a, b, server, store } = p;
    const other = a.children.find((x) => x.id !== b.id)!;
    server.set.add(b.path);
    server.set.add(other.path);
    await show(p, a, b);
    const entries = store.get().deleteSet!.members.map((m) => m.entry);
    await p.c.set.removeEntries(entries);
    await settle();
    expect(p.calls).toEqual([`remove ${entries.join(",")}`]);
    expect(store.get().notice).toBe(`Unmarked 2 items (${formatFigure(b.allocated + other.allocated)})`);
    p.c.runNotice();
    await settle();
    expect(server.set.members.length).toBe(2);
  });
});
