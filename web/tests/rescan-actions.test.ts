// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { generateTree } from "../mock/tree.ts";
import { ApiClient } from "../src/api/client.ts";
import { BREAKDOWN_WAIT_MS, Controller, DEFAULT_TIMING } from "../src/app/controller.ts";
import { displayedScan, initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountChildList } from "../src/views/childlist.ts";
import { commandList } from "../src/views/commands.ts";
import { bindKeys } from "../src/views/keys.ts";
import { keyRows } from "../src/views/legend.ts";
import { mountMenu } from "../src/views/menu.ts";
import { mountPlace } from "../src/views/place.ts";
import { mountSetList } from "../src/views/setlist.ts";
import { WAIT_DELETE_TEXT, WAIT_TEXT } from "../src/views/setmodel.ts";
import { placeSign } from "../src/views/setsign.ts";
import { makeServer, ROOT, TOKEN } from "./helpers.ts";

const settle = async () => {
  for (let i = 0; i < 10; i++) await new Promise<void>((done) => setImmediate(done));
};

function gate() {
  let release!: () => void;
  const wait = new Promise<void>((done) => { release = done; });
  return { wait, release };
}

let controller: Controller;
afterEach(() => {
  controller.stop();
  document.body.replaceChildren();
  vi.useRealTimers();
});

const folder = ROOT + "/Shared";
const oldPath = folder + "/Documents";
const newPath = folder + "/Images";

async function page({ marked = false, select = true, review = false } = {}) {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
  // Unlike the default fixture, these two scans assign the same ID to different paths.
  const { api, server, clock } = makeServer({
    makeTree: (n) => generateTree({
      rootPath: ROOT, nodes: 8, seed: 1,
      sample: { Shared: { [n === 1 ? "Documents" : "Images"]: { "sample.txt": 16384 }, "readme.txt": 8192 } },
    }),
    ...(review ? { review: true } : { delete: { answer: "cancel" as const, confirmMs: 1000, removeMs: 1000 } }),
  });
  const clipboard = vi.fn(async (_text: string) => {});
  const store = createStore(initialState("light"));
  let hash = "";
  controller = new Controller(api, store, { hash: () => hash, push: (h) => hash = h, replace: (h) => hash = h }, DEFAULT_TIMING, clipboard);
  const main = document.createElement("main");
  const panel = document.createElement("section");
  const menu = document.createElement("div");
  menu.hidden = true;
  const list = document.createElement("ol");
  main.append(panel, list, menu);
  document.body.append(main);
  const button = (selector: string) => main.querySelector<HTMLButtonElement>(selector)!;
  const key = (key: string, ctrlKey = false) => main.dispatchEvent(new KeyboardEvent("keydown", { key, ctrlKey, bubbles: true, cancelable: true }));
  mountPlace(panel, store, controller, false);
  mountChildList({ title: document.createElement("h2"), summary: document.createElement("span"), list, more: document.createElement("button") }, store, controller, 200);
  mountMenu(menu, store, controller, false);
  bindKeys(main as unknown as Window, store, controller, () => {}, false);
  controller.resize(800, 600, 1);
  server.finishScan();
  if (marked) server.set.add(folder);
  await controller.start();
  await controller.navigateTo(server.currentTree!.byPath.get(folder)!.id);
  const id = server.currentTree!.byPath.get(oldPath)!.id;
  if (select) controller.select(id);
  await settle();
  const calls = [
    clipboard, vi.spyOn(api, "reveal"), vi.spyOn(api, "deleteItem"), vi.spyOn(api, "addToSet"), vi.spyOn(api, "keepInSet"),
    vi.spyOn(api, "removeFromSet"), vi.spyOn(api, "unkeepInSet"), vi.spyOn(api, "deleteTheSet"),
  ];
  const untouched = () => {
    for (const call of calls) expect(call).not.toHaveBeenCalled();
    expect(store.get().deletion).toBeNull();
    expect(server.set.members.map((m) => [m.path, m.kept.length])).toEqual(marked ? [[folder, 0]] : []);
  };
  const tryOldActions = async () => {
    expect(store.get().current?.scanId).toBe(1);
    expect(store.get().status?.scanId).toBe(2);
    expect(api.scanId).toBe(2);
    expect(displayedScan(store.get())).toBeNull();
    expect(server.currentTree!.byId.get(id)?.path).toBe(newPath);
    expect(button(".place-name").textContent).toBe("Documents/");
    for (const selector of [".set-toggle", ".delete-now", ".place-reveal"]) {
      expect(button(selector).disabled).toBe(true);
      if (selector !== ".place-reveal") expect(button(selector).getAttribute("aria-disabled")).toBe("true");
      button(selector).click();
    }
    key("m");
    key("Backspace", true);
    key("c");
    key("r");
    button(`[data-id="${id}"] .sign-mark`).click();
    if (!review) button(`[data-id="${id}"] .sign-delete`).click();
    controller.shiftClickSlot(store.get().layout!.slotOf.get(id)!);
    controller.openMenu(id, true, 0, 0);
    await controller.openChainMenu(id, 0, 0);
    expect(store.get().menu).toBeNull();
    await settle();
    untouched();
  };
  return { api, server, clock, store, id, key, button, list, clipboard, untouched, tryOldActions };
}

describe.each(["item", "set"] as const)("another tab starts deletion (%s)", (kind) => {
  const secondTab = async (t: Awaited<ReturnType<typeof page>>) => {
    const api = new ApiClient({ token: TOKEN, fetch: mockFetch(t.server) });
    const status = await api.status();
    api.pinScan(status.scanId);
    if (kind === "item") await api.deleteItem(t.id, 12);
    else await api.deleteTheSet(status.scanId!, status.set!.revision, 12);
    await controller.poll();
    const state = t.store.get();
    expect(kind === "item" ? state.status?.deleteState : state.status?.setDeleteState).toBe("confirming");
    expect(state.deletion).toBeNull();
    expect(state.setDeletion).toBeNull();
  };

  it("disables and restores existing controls, hints and keys on status alone", async () => {
    const t = await page({ marked: true });
    const mark = t.button(".set-toggle");
    const remove = t.button(".delete-now");
    const rowMark = t.button(".row .sign-mark");
    const rowDelete = t.button(".row .sign-delete");
    const controls = [mark, remove, rowMark, rowDelete];
    const off = () => controls.map((b) => b.getAttribute("aria-disabled"));
    const enabled = off();
    rowDelete.focus();
    const hint = document.getElementById("sign-hint")!;
    expect(hint.textContent).toContain("Delete now");
    await secondTab(t);
    expect(off()).toEqual(controls.map(() => "true"));
    expect(document.activeElement).toBe(rowDelete);
    expect(hint.textContent).toBe(WAIT_DELETE_TEXT);
    expect(remove.title).toBe(WAIT_DELETE_TEXT);
    expect(rowMark.dataset.hint).toBe(WAIT_TEXT);
    for (const b of controls) expect(b.getAttribute("aria-keyshortcuts")).toBeNull();
    const commands = commandList(t.store.get(), controller, () => {}, t.store);
    const waiting = commands.filter((c) => c.detail === "after the delete");
    expect(waiting.map((c) => c.id)).toEqual(
      expect.arrayContaining(["delete", "set", "undo", "clear-set", "delete-set"]));
    for (const command of waiting) {
      expect(command.shortcut).toBeNull();
      command.run();
    }
    const match = placeSign(t.store.get(), oldPath, { controller, id: t.id, name: "Documents", scanId: 1 });
    expect(match.getAttribute("aria-disabled")).toBe("true");
    expect(match.title).toBe(WAIT_TEXT);
    match.click();
    expect(t.store.get().notice).toBe(WAIT_TEXT);
    for (const [key, ctrlKey, text] of [["m", false, WAIT_TEXT], ["Backspace", true, WAIT_DELETE_TEXT]] as const) {
      controller.dropNotice();
      rowDelete.dispatchEvent(new KeyboardEvent("keydown", { key, ctrlKey, bubbles: true, cancelable: true }));
      expect(t.store.get().notice).toBe(text);
    }
    for (const [control, text] of [[mark, WAIT_TEXT], [remove, WAIT_DELETE_TEXT], [rowMark, WAIT_TEXT], [rowDelete, WAIT_DELETE_TEXT]] as const) {
      controller.dropNotice();
      control.click();
      expect(t.store.get().notice).toBe(text);
    }
    for (const [key, ctrl, text] of [["m", false, WAIT_TEXT], ["Delete", false, WAIT_DELETE_TEXT],
      ["Backspace", false, WAIT_DELETE_TEXT], ["Backspace", true, WAIT_DELETE_TEXT]] as const) {
      controller.dropNotice();
      t.key(key, ctrl);
      expect(t.store.get().notice).toBe(text);
    }
    await settle();
    t.untouched();
    expect(t.store.get().selection).toBe(t.id);
    t.clock.advance(1100);
    await controller.poll();
    expect(off()).toEqual(enabled);
    expect(mark.getAttribute("aria-keyshortcuts")).toBe("M");
    expect(remove.getAttribute("aria-keyshortcuts")).toBe("Control+Backspace");
    expect(t.button(".row .sign-delete")).toBe(rowDelete);
    expect(remove.title).not.toContain("Wait");
    t.untouched();
  });

  it("repaints an open folder menu without moving focus or submitting a second request", async () => {
    const t = await page({ marked: true });
    await controller.openChainMenu(t.id, 30, 30);
    await settle();
    const controls = [".item-mark", ".item-delete", ".chain-row.is-item .sign-mark", ".chain-row.is-item .sign-delete"].map(t.button);
    const focused = controls[1]!;
    focused.focus();
    await secondTab(t);
    expect(document.activeElement).toBe(focused);
    for (const b of controls) {
      expect(b.getAttribute("aria-disabled")).toBe("true");
      b.click();
      expect(t.store.get().notice).toBe(b.className.includes("mark") ? WAIT_TEXT : WAIT_DELETE_TEXT);
    }
    expect(t.store.get().menu?.kind).toBe("chain");
    t.untouched();
    t.clock.advance(1100);
    await controller.poll();
    for (const b of controls) expect(b.getAttribute("aria-disabled")).toBe("false");
    expect(document.activeElement).toBe(focused);
    t.untouched();
  });
});

describe("item actions while a new scan replaces the map", () => {
  it("keeps shares blank until the folder breakdown belongs to the new scan", async () => {
    const t = await page({ select: false });
    const previous = t.store.get().sheetBreakdown!;
    expect(previous.scanId).toBe(1);
    const hold = gate();
    const read = t.api.breakdown.bind(t.api);
    vi.spyOn(t.api, "breakdown").mockImplementation(async (id) => {
      await hold.wait;
      return read(id);
    });
    await t.api.rescan();
    t.server.finishScan();
    const pending = controller.poll();
    await settle();
    await vi.advanceTimersByTimeAsync(BREAKDOWN_WAIT_MS + 1);
    await pending;
    const state = t.store.get();
    expect(state.current).toMatchObject({ scanId: 2, id: previous.id });
    expect(state.sheetBreakdown).toBeNull();
    expect(keyRows({ ...state, sheetBreakdown: previous }, "age").every((r) => !r.share)).toBe(true);
    hold.release();
    await settle();
    expect(t.store.get().sheetBreakdown?.scanId).toBe(2);
  });

  it.each(["selection", "Home", "sheet", "folder"] as const)("abandons a pending row deletion after changing %s and returning", async (change) => {
    const t = await page({ select: false });
    const hold = gate();
    const read = t.api.node.bind(t.api);
    vi.spyOn(t.api, "node").mockImplementation(async (id, signal) => {
      if (id === t.id) await hold.wait;
      return read(id, signal);
    });
    const pending = controller.deleteListRow(t.id);
    expect(t.store.get().selection).toBe(t.id);
    if (change === "selection") {
      controller.select(null);
      controller.select(t.id);
    } else if (change === "folder") {
      await controller.navigateTo(0);
    } else {
      if (change === "Home") controller.showHome();
      else controller.showSheet("set");
      controller.showSheet("disk");
    }
    hold.release();
    await pending;
    await settle();
    t.untouched();
  });

  it("never revives the previous row's request when the newer dialog was cancelled", async () => {
    const t = await page({ select: false });
    const other = t.server.currentTree!.byPath.get(folder + "/readme.txt")!.id;
    const hold = gate();
    const read = t.api.node.bind(t.api);
    vi.spyOn(t.api, "node").mockImplementation(async (id, signal) => {
      if (id === t.id) await hold.wait;
      return read(id, signal);
    });
    const late = controller.deleteListRow(t.id);
    await controller.deleteListRow(other);
    expect(t.store.get().deletion?.phase).toBe("confirming");
    t.clock.advance(1100);
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.pollDeleteMs);
    await settle();
    expect(t.store.get().deletion?.phase).toBe("cancelled");
    hold.release();
    await late;
    expect(t.api.deleteItem).toHaveBeenCalledExactlyOnceWith(other, expect.any(Number));
  });

  it.each(["key", "panel"])("stops a delayed %s request before the first POST when Home opens", async (source) => {
    const t = await page({ select: false });
    const hold = gate();
    const read = t.api.node.bind(t.api);
    vi.spyOn(t.api, "node").mockImplementation(async (id, signal) => {
      if (id === t.id) await hold.wait;
      return read(id, signal);
    });
    controller.select(t.id);
    const pending = source === "key" ? controller.deleteKeyTarget() : controller.itemDelete.start(t.id);
    controller.showHome();
    hold.release();
    await pending;
    await settle();
    t.untouched();
  });

  it.each(["selectionInfo", "hoverInfo"] as const)("unlocks all views when only %s catches up", async (field) => {
    const t = await page({ marked: true });
    const review = document.createElement("section");
    document.body.append(review);
    mountSetList(review, t.store, controller);
    controller.showSheet("set");
    await settle();
    const box = review.querySelector<HTMLElement>(".set-list-box")!;
    const row = review.querySelector(".set-list-main");
    expect(row).not.toBeNull();
    controller.hoverList(t.id, true);
    await settle();
    expect(review.querySelector(".set-list-main")).toBe(row);
    const details = t.store.get()[field]!;
    const blocked = () => [t.button(".delete-now").disabled, t.list.inert, box.inert];
    t.store.update({ [field]: { ...details, scanId: 0 } });
    expect(blocked()).toEqual([true, true, true]);
    t.store.update({ [field]: field === "hoverInfo" ? null : details });
    expect(blocked()).toEqual([false, false, false]);
    t.untouched();
  });

  it.each([false, true])("blocks a stale mark or exclusion during a slow replacement (parent marked=%s)", async (marked) => {
    const t = await page({ marked });
    await controller.openChainMenu(t.id, 0, 0);
    const oldCopy = t.button(".chain-copy");
    const oldMark = t.button(".item-mark");
    const oldDelete = t.button(".item-delete");
    const hold = gate();
    const children = t.api.children.bind(t.api);
    vi.spyOn(t.api, "children").mockImplementationOnce(async (...args) => { await hold.wait; return children(...args); });
    await controller.rescan();
    t.server.finishScan();
    const loading = controller.poll();
    await settle();
    expect(t.store.get().layoutLoading).toBe(true);
    expect(t.store.get().menu).toBeNull();
    await t.tryOldActions();
    hold.release();
    await loading;
    await settle();
    expect(displayedScan(t.store.get())).toBe(2);
    expect(t.store.get().current?.path).toBe(folder);
    expect(t.store.get().selection).toBeNull();
    for (const button of [oldCopy, oldMark, oldDelete]) button.click();
    await settle();
    t.untouched();
    controller.select(t.id);
    await settle();
    expect(t.button(".place-name").textContent).toBe("Images/");
    expect(t.button(".delete-now").getAttribute("aria-disabled")).toBe("false");
    t.key("c");
    t.button(".place-reveal").click();
    t.button(".set-toggle").click();
    await settle();
    expect(t.clipboard).toHaveBeenCalledExactlyOnceWith(newPath);
    expect(t.api.reveal).toHaveBeenCalledExactlyOnceWith(t.id);
    expect(marked ? t.server.set.members[0]?.kept[0]?.path : t.server.set.members[0]?.path).toBe(newPath);
  });

  it.each(["children", "treemap"] as const)("retries a failed %s after another tab rescans and stays locked between attempts", async (route) => {
    const t = await page({ review: true });
    await t.api.rescan();
    t.server.finishScan();
    const failed = vi.spyOn(t.api, route).mockRejectedValueOnce(new TypeError("Failed to fetch"))
      .mockRejectedValueOnce(new TypeError("Failed to fetch"));
    for (let i = 0; i < 2; i++) {
      await controller.poll();
      await settle();
      expect(t.store.get().layoutLoading).toBe(false);
      await t.tryOldActions();
    }
    await vi.advanceTimersByTimeAsync(DEFAULT_TIMING.retryMs);
    await settle();
    expect(failed).toHaveBeenCalledTimes(3);
    expect(displayedScan(t.store.get())).toBe(2);
    expect(t.store.get().children?.items.some((i) => i.name === "Images")).toBe(true);
    t.untouched();
    controller.select(t.id);
    await settle();
    t.key("m");
    await settle();
    expect(t.server.set.members.map((m) => m.path)).toEqual([newPath]);
  });

  it("drops late lookups, including a list delete, Copy and a search sign of the previous scan", async () => {
    const t = await page({ select: false });
    const hold = gate();
    const node = t.api.node.bind(t.api);
    const old = await node(t.id);
    const sign = placeSign(t.store.get(), old.path, { controller, id: old.id, name: old.name, scanId: old.scanId });
    vi.spyOn(t.api, "node").mockImplementation(async (id, signal) => {
      if (id !== t.id) return node(id, signal);
      await hold.wait;
      return old;
    });
    const pending = [controller.set.toggle(t.id), controller.itemDelete.start(t.id), controller.copyPath(t.id), controller.deleteListRow(t.id)];
    await t.api.rescan();
    t.server.finishScan();
    await controller.poll();
    expect(displayedScan(t.store.get())).toBe(2);
    hold.release();
    await Promise.all(pending);
    sign.click();
    await settle();
    t.untouched();
    expect(t.store.get().selectionInfo).toBeNull();
    expect(t.store.get().pendingMarks).toBe(0);
  });

  it("still requests confirmation for the selected path on the same scan", async () => {
    const t = await page();
    await controller.poll();
    expect(t.button(".delete-now").disabled).toBe(false);
    t.button(".delete-now").click();
    await settle();
    expect(t.store.get().deletion).toMatchObject({ phase: "confirming", path: oldPath, progress: { scanId: 1, path: oldPath } });
  });
});
