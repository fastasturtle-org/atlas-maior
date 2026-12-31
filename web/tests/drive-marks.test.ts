// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { mockFetch } from "../mock/fetch.ts";
import { makeScenarioServer } from "../mock/scenarios.ts";
import { ApiClient } from "../src/api/client.ts";
import { ApiError } from "../src/api/errors.ts";
import { Controller, DEFAULT_TIMING } from "../src/app/controller.ts";
import { driveReviewTarget } from "../src/model/drivereview.ts";
import { switchSafe } from "../src/model/home.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountChildList } from "../src/views/childlist.ts";
import { el } from "../src/views/dom.ts";
import { mountDriveReview } from "../src/views/drivereview.ts";
import { bindKeys } from "../src/views/keys.ts";
import { mountMenu } from "../src/views/menu.ts";
import { mountPlace } from "../src/views/place.ts";
import { setListModel } from "../src/views/setlistmodel.ts";
import { markRefusal, WAIT_TEXT } from "../src/views/setmodel.ts";
import { TOKEN } from "./helpers.ts";

const settle = async () => {
  for (let i = 0; i < 10; i++) await new Promise<void>((done) => setImmediate(done));
};

let controller: Controller;
afterEach(() => {
  controller?.set.dismissDriveReview();
  controller?.stop();
  document.body.replaceChildren();
});

async function page(scenario = "drive-marks") {
  const server = makeScenarioServer(scenario, { token: TOKEN, rootPath: "C:/", nodes: 100, sizeSpread: 1, scanMs: 200 });
  const api = new ApiClient({ token: TOKEN, fetch: mockFetch(server) });
  const store = createStore(initialState("light"));
  const copy = vi.fn(async (_text: string) => {});
  controller = new Controller(api, store, { hash: () => "", push() {}, replace() {} }, DEFAULT_TIMING, copy);
  const map = el("div", { attrs: { tabindex: "-1" } });
  const list = el("ol");
  const place = el("section");
  const menu = el("div", { attrs: { hidden: "" } });
  const review = el("div", { attrs: { hidden: "" } });
  const host = el("main", {}, map, list, place, menu);
  document.body.replaceChildren(host, review);
  mountPlace(place, store, controller, false);
  mountDriveReview(review, store, controller);
  mountChildList({ title: el("h2"), summary: el("span"), list, more: el("button") }, store, controller, 200);
  mountMenu(menu, store, controller, false);
  bindKeys(host as unknown as Window, store, controller, () => {}, false);
  controller.resize(900, 700, 1);
  await controller.start();
  await settle();
  const id = (path: string) => server.currentTree!.byPath.get(path)!.id;
  const st = id("C:/ST"), qt = id("C:/Qt"), child = id("C:/ST/STM32CubeIDE");
  const slot = (id: number) => store.get().layout!.slotOf.get(id)!;
  const row = (inBox: HTMLElement, id: number) => inBox.querySelector<HTMLElement>('[data-id="' + id + '"]')!;
  const members = () => server.set.members.map((m) => m.path).sort();
  const lock = place.querySelector<HTMLElement>(".place-lock")!;
  const mark = place.querySelector<HTMLButtonElement>(".set-toggle")!;
  const inspect = place.querySelector<HTMLButtonElement>(".review-drive")!;
  const agree = review.querySelector<HTMLButtonElement>(".mark-anyway")!;
  const cancel = review.querySelector<HTMLButtonElement>(".is-quiet")!;
  return { store, api, server, map, menu, list, place, st, qt, child, id, slot, row, members, lock, mark, copy,
    host, review, inspect, agree, cancel };
}

function press(element: Element, key = "m", init: KeyboardEventInit = {}) {
  element.dispatchEvent(new KeyboardEvent("keydown", { bubbles: true, cancelable: true, key, ...init }));
}

describe("mark feedback on Windows", () => {
  it("uses the selected path even if the pointer and the later selection are on Qt", async () => {
    const { api, store, st, qt, map, slot, place, lock, mark, members } = await page("drive-protected");
    controller.clickSlot(slot(st));
    controller.hoverMap(slot(qt), { x: 10, y: 10 });
    await settle();
    expect(store.get().hoverInfo?.id).toBe(qt);
    expect(lock.hidden).toBe(false);
    expect(lock.textContent).toBe("Owned by another user or group");
    expect(place.querySelector(".place-facts")?.textContent).toContain("of C:\\");
    expect(mark.hidden).toBe(true);
    let deny!: () => void;
    const add = vi.spyOn(api, "addToSet").mockImplementationOnce(() => new Promise((_resolve, reject) => {
      deny = () => reject(new ApiError(409, "protected", "a folder owned by another user or group cannot be deleted"));
    }));
    press(map);
    await settle();
    expect(add).toHaveBeenCalledExactlyOnceWith(st, expect.any(Number));
    controller.select(qt);
    await settle();
    deny();
    await settle();
    expect(store.get().notice).toBe("Cannot mark C:\\ST · Owned by another user or group");
    expect(store.get().selection).toBe(qt);
    expect(lock.hidden).toBe(true);
    expect(mark.hidden).toBe(false);
    expect(members()).toEqual(["C:/Qt"]);
    controller.select(null);
    press(map);
    await settle();
    expect(members()).toEqual([]);
    controller.select(qt);
    await settle();
    mark.click();
    await settle();
    expect(members()).toEqual(["C:/Qt"]);
  });

  it("keeps the clicked chain head as the target until a child row is explicitly chosen", async () => {
    const { api, store, st, child, menu, row, members, copy } = await page("drive-protected");
    const add = vi.spyOn(api, "addToSet");
    controller.select(st);
    await controller.openChainMenu(st, 10, 10);
    const head = row(menu, st), inner = row(menu, child);
    expect(store.get().menu).toMatchObject({ kind: "chain", itemId: st, hot: 1 });
    expect(document.activeElement).toBe(head);
    expect(menu.querySelector<HTMLElement>(".item-mark")!.hidden).toBe(true);
    expect(menu.querySelector<HTMLElement>(".item-delete")!.hidden).toBe(true);
    menu.querySelector<HTMLButtonElement>(".item-mark")!.click();
    inner.dispatchEvent(new PointerEvent("pointerover", { bubbles: true, clientX: 10, clientY: 10 }));
    inner.dispatchEvent(new PointerEvent("pointermove", { bubbles: true, clientX: 10, clientY: 10 }));
    expect(document.activeElement).toBe(head);
    press(head);
    expect(add).not.toHaveBeenCalled();
    expect(store.get().notice).toContain("C:\\ST · Owned by another user or group");
    press(head, "ArrowDown");
    expect(document.activeElement).toBe(inner);
    press(inner, "m", { repeat: true });
    press(inner, "M", { shiftKey: true });
    await settle();
    expect(add).not.toHaveBeenCalled();
    press(inner);
    await settle();
    expect(add).toHaveBeenCalledExactlyOnceWith(child, expect.any(Number));
    expect(members()).toEqual(["C:/Qt", "C:/ST/STM32CubeIDE"]);
    expect(store.get().selection).toBe(st);
    inner.querySelector<HTMLButtonElement>(".sign-mark")!.click();
    await settle();
    expect(members()).toEqual(["C:/Qt"]);
    expect(store.get().notice).toContain("Unmarked STM32CubeIDE");
    head.focus();
    inner.dispatchEvent(new PointerEvent("pointermove", { bubbles: true, clientX: 43, clientY: 28 }));
    expect(document.activeElement).toBe(inner);
    [...menu.querySelectorAll<HTMLButtonElement>(".menu-item")].at(-1)!.click();
    await settle();
    expect(copy).toHaveBeenCalledExactlyOnceWith("C:\\ST");
  });

  it("does not send a locked, hidden, repeated or disabled list shortcut to a different selection", async () => {
    const { store, list, row, st, qt, members } = await page();
    const start = vi.spyOn(controller.itemDelete, "start").mockResolvedValue();
    const toggle = vi.spyOn(controller.set, "toggle");
    controller.select(qt);
    await settle();
    const blocked = row(list, st);
    blocked.focus();
    press(blocked);
    press(blocked, "Backspace", { ctrlKey: true });
    expect(store.get().notice).toContain("C:\\ST");
    expect(start).not.toHaveBeenCalled();
    const active = row(list, qt);
    press(active, "m", { repeat: true });
    list.inert = true;
    press(active);
    list.inert = false;
    list.hidden = true;
    press(active);
    list.hidden = false;
    controller.setPanelOpen(false);
    press(active);
    controller.setPanelOpen(true);
    store.update({ deletion: { name: "work", path: "C:/work", phase: "asking", progress: null, message: null } });
    press(active);
    await settle();
    expect(store.get().notice).toBe(WAIT_TEXT);
    expect(toggle).not.toHaveBeenCalled();
    expect(members()).toEqual(["C:/Qt"]);
    store.update({ deletion: null });
    press(active, "ь", { code: "KeyM" });
    await settle();
    expect(toggle).toHaveBeenCalledExactlyOnceWith(qt);
    expect(members()).toEqual([]);
  });

  it("distinguishes protection reasons and keeps an available Unmark action", async () => {
    const { st, id, store, lock, mark } = await page();
    for (const [path, reason] of [
      ["C:/Windows", "Reserved system folder"],
      ["C:/pagefile.sys", "File at the drive root"],
      ["C:/Archive", "Unverified item at the drive root"],
    ]) {
      controller.select(id(path));
      await settle();
      expect(lock.textContent).toBe(reason);
      expect(lock.title).toBe("Cannot mark " + path.replace("/", "\\") + " · " + reason);
    }
    controller.select(st);
    await settle();
    const view = store.get().deleteSet!;
    store.update({ deleteSet: { ...view, members: [{ ...view.members[0]!, id: st, path: "C:/ST" }] } });
    expect(lock.hidden).toBe(true);
    expect(mark.hidden).toBe(false);
    expect(mark.getAttribute("aria-pressed")).toBe("true");
    expect(markRefusal("C:\\a\nb", "a reserved system folder")).toBe("Cannot mark C:\\a¤b · Reserved system folder");
  });
});

describe("explicit drive folder review", () => {
  it("reviews the exact folder named by the map menu even when the previous selection was different", async () => {
    const { api, store, menu, st, qt, child, row, members, review, cancel } = await page();
    controller.select(qt);
    const submit = vi.spyOn(api, "markDriveFolder");
    await controller.openChainMenu(st, 10, 10);
    const action = menu.querySelector<HTMLButtonElement>(".item-mark[data-owner-review]")!;
    expect(action.hidden).toBe(false);
    expect(action.textContent).toContain("Mark anyway");
    expect(row(menu, child).querySelector<HTMLElement>(".sign-mark")!.hidden).toBe(false);
    action.click();
    expect(store.get()).toMatchObject({ menu: null, selection: st, driveReview: { id: st } });
    expect(review.querySelector("bdi")!.textContent).toBe("C:\\ST");
    expect(document.activeElement).toBe(cancel);
    press(cancel, "Escape");
    await controller.openChainMenu(st, 10, 10);
    press(row(menu, st));
    expect(store.get().driveReview?.id).toBe(st);
    press(cancel, "Escape");
    expect(submit).not.toHaveBeenCalled();
    expect(members()).toEqual(["C:/Qt"]);
  });

  async function selected(scenario = "drive-marks") {
    const p = await page(scenario);
    controller.clickSlot(p.slot(p.st));
    controller.hoverMap(p.slot(p.qt), { x: 10, y: 10 });
    await settle();
    expect(p.inspect.hidden).toBe(false);
    return p;
  }

  it("keeps repeated activation inside the review and restores focus on backdrop dismissal", async () => {
    const { inspect, review, agree, api } = await selected();
    const submit = vi.spyOn(api, "markDriveFolder");
    inspect.focus();
    inspect.click();
    for (const key of ["Enter", " "]) {
      const event = new KeyboardEvent("keydown", { key, repeat: true, bubbles: true, cancelable: true });
      agree.dispatchEvent(event);
      expect(event.defaultPrevented).toBe(true);
    }
    review.querySelector<HTMLElement>(".drive-body")!.click();
    expect(review.hidden).toBe(false);
    review.click();
    expect(review.hidden).toBe(true);
    expect(document.activeElement).toBe(inspect);
    expect(submit).not.toHaveBeenCalled();
  });

  it.each(["drive-marks", "drive-review-only"])("requires an explicit action on the exact parent in %s", async (scenario) => {
    const { api, store, map, st, qt, child, members, host, review, inspect, agree, cancel, mark, place } = await selected(scenario);
    const ordinary = vi.spyOn(api, "addToSet");
    const special = vi.spyOn(api, "markDriveFolder");
    const direct = vi.spyOn(api, "deleteItem");
    const revision = store.get().deleteSet!.revision;
    expect((await api.resolve("C:/ST")).canReviewOwner).toBe(true);
    press(map);
    await settle();
    expect(ordinary).not.toHaveBeenCalled();
    expect(special).not.toHaveBeenCalled();
    expect(review.hidden).toBe(false);
    expect(document.activeElement).toBe(cancel);
    expect(review.querySelector("bdi")!.textContent).toBe("C:\\ST");
    expect(members()).toEqual(["C:/Qt"]);
    press(cancel, "Escape");
    inspect.focus();
    inspect.click();
    expect(host.inert).toBe(true);
    expect(document.activeElement).toBe(cancel);
    expect(review.querySelector("bdi")!.textContent).toBe("C:\\ST");
    expect(review.textContent).toContain("Another user or group owns this folder");
    expect(review.textContent).toContain(scenario === "drive-review-only" ? "only edit the list" : "confirm deletion separately");
    expect(switchSafe({ ...store.get(), homeOpen: true })).toBe(false);
    press(map, "h");
    press(map, "k", { ctrlKey: true });
    press(map, "m");
    press(map, "Backspace", { ctrlKey: true });
    press(cancel, "Escape");
    expect(review.hidden).toBe(true);
    expect(document.activeElement).toBe(inspect);
    expect(host.inert).toBe(false);
    expect(store.get()).toMatchObject({ homeOpen: false, commandsOpen: false, selection: st });
    expect(members()).toEqual(["C:/Qt"]);
    expect(special).not.toHaveBeenCalled();
    inspect.click();
    agree.click();
    agree.click();
    expect(store.get().pendingMarks).toBe(1);
    await settle();
    expect(special).toHaveBeenCalledExactlyOnceWith(st, 1, revision);
    expect(members()).toEqual(["C:/Qt", "C:/ST"]);
    expect(store.get().noticeAction).toBe("Undo");
    expect(store.get().deleteSet!.members.find((m) => m.id === st)?.ownerReviewed).toBe(true);
    const rows = setListModel(store.get(), "place").groups.flatMap((g) => g.rows);
    expect(rows.find((r) => r.id === st)?.name).toBe("ST\\");
    expect(rows.find((r) => r.id === st)?.warnings).toContain("Owned by another user or group.");
    expect(rows.find((r) => r.id === qt)?.warnings).toEqual([]);
    controller.select(st);
    await settle();
    expect(inspect.hidden).toBe(true);
    expect(mark.getAttribute("aria-pressed")).toBe("true");
    expect(place.querySelector<HTMLButtonElement>(".delete-now")!.hidden).toBe(true);
    press(map, "Backspace", { ctrlKey: true });
    expect(direct).not.toHaveBeenCalled();
    await controller.set.toggle(child);
    expect(store.get().deleteSet!.members.find((m) => m.id === st)?.kept[0]?.id).toBe(child);
    await controller.set.undo();
    expect(store.get().deleteSet!.members.find((m) => m.id === st)?.ownerReviewed).toBe(true);
    await controller.set.undo();
    expect(members()).toEqual(["C:/Qt"]);
  });

  it("offers a route from a hovered refusal to the selected folder without granting a mark", async () => {
    const { map, st, store, inspect, members } = await page();
    controller.setPanelOpen(false);
    controller.hoverList(st, true);
    press(map);
    await settle();
    expect(store.get().noticeAction).toBe("Show folder");
    controller.runNotice();
    await settle();
    expect(store.get()).toMatchObject({ selection: st, driveReview: null, panelOpen: true });
    expect(inspect.hidden).toBe(false);
    expect(members()).toEqual(["C:/Qt"]);
  });

  it("requires a positive local server decision for the direct child and an idle review", async () => {
    const { store, id, inspect, child, qt } = await selected();
    const state = store.get();
    const node = state.selectionInfo!;
    const status = state.status!;
    for (const patch of [
      { tree: "h-0123456789abcdef" }, { pendingMarks: 1 }, { homeOpen: true }, { switchingRoot: true },
      { commandsOpen: true }, { matchesOpen: true }, { status: { ...status, system: "Linux" as const } },
      { status: { ...status, reviewEnabled: false } }, { status: { ...status, state: "scanning" as const } },
      { status: { ...status, deleteState: "confirming" as const } }, { status: { ...status, setDeleteState: "removing" as const } },
      { selectionInfo: { ...node, canReviewOwner: undefined } }, { selectionInfo: { ...node, notEntered: true } },
      { selectionInfo: { ...node, path: "C:/ST/subfolder" } }, { selectionInfo: { ...node, scanId: 99 } },
    ]) expect(driveReviewTarget({ ...state, ...patch })).toBeNull();
    for (const target of [qt, child, id("C:/Windows"), id("C:/Archive"), id("C:/pagefile.sys"), 0]) {
      controller.select(target);
      await settle();
      expect(inspect.hidden).toBe(true);
      inspect.click();
      expect(store.get().driveReview).toBeNull();
    }
  });

  it("does not submit a dismissed or stale review, even if the same folder is selected again", async () => {
    const { api, st, qt, store, inspect, cancel, agree, members } = await selected();
    const send = vi.spyOn(api, "markDriveFolder");
    inspect.click();
    const old = store.get().driveReview!;
    cancel.click();
    inspect.click();
    await controller.set.markDriveFolder(old);
    controller.select(qt);
    expect(store.get().driveReview).toBeNull();
    controller.select(st);
    await settle();
    inspect.click();
    store.update({ deleteSet: { ...store.get().deleteSet!, revision: 33 } });
    expect(store.get().driveReview).toBeNull();
    agree.click();
    inspect.click();
    api.pinScan(7);
    agree.click();
    await settle();
    expect(send).not.toHaveBeenCalled();
    expect(members()).toEqual(["C:/Qt"]);
  });

  it("reports an ownership change without retrying or marking a child", async () => {
    const { api, server, st, store, inspect, agree, members } = await selected();
    inspect.click();
    server.currentTree!.byId.get(st)!.protected = "an unverified item at the root of the drive";
    const send = vi.spyOn(api, "markDriveFolder");
    agree.click();
    await settle();
    expect(send).toHaveBeenCalledTimes(1);
    expect(store.get().notice).toContain("Cannot mark C:\\ST");
    expect(store.get().pendingMarks).toBe(0);
    expect(members()).toEqual(["C:/Qt"]);
  });
});
