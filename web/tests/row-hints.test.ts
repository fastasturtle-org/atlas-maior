// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { Kind, type ChildItem, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import { keyTarget } from "../src/model/keytarget.ts";
import { locatorModel } from "../src/model/locator.ts";
import { initialState, type AppState, type Hover } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountChildList } from "../src/views/childlist.ts";
import { entityLayout } from "./helpers.ts";

const root = { scanId: 1, id: 0, name: "/Users/x", path: "/Users/x", kind: Kind.Dir, allocated: 100e9, logical: 100e9, files: 900, dirs: 40, created: null, modified: null, deletable: false, protected: null, ancestors: [] } as NodeInfo;
const node = (id: number, name: string, kind: Kind = Kind.Dir): NodeInfo => ({ ...root, id, name, path: `/Users/x/${name}`, kind, allocated: 30e9, deletable: true, ancestors: [{ id: 0, name: "/Users/x" }] });
const item = (id: number, name: string, kind: Kind = Kind.Dir, files = 1204): ChildItem => ({ id, name, kind, allocated: 30e9, logical: 29e9, files, group: -1, created: null, modified: null });
const items = [item(10, "_bazel_x"), item(20, "app"), item(30, "Docker.raw", Kind.File, 1)];
const row = (id: number): Hover => ({ id, slot: -1, source: "list", pointer: null, row: true });
const status = { scanId: 1, deleteEnabled: true, state: "ready" } as ScanStatus;
const set = { scanId: 1, revision: 1, places: 0, present: 0, allocated: 0, files: 0, kept: 0, members: [], warnings: [] } as never;
const at = (patch: Partial<AppState> = {}): AppState => ({
  ...initialState("light"),
  phase: "ready",
  status,
  deleteSet: set,
  current: root,
  layout: entityLayout(),
  children: { dirId: 0, total: items.length, items, loading: false },
  ...patch,
});

function folderList() {
  const list = document.createElement("ol");
  document.body.append(list);
  const store = createStore(at());
  mountChildList({ title: document.createElement("h2"), summary: document.createElement("p"), list, more: document.createElement("button") }, store, {} as never, 200);
  const line = (id: number) => list.querySelector<HTMLElement>('[data-id="' + id + '"]')!;
  const mark = line(20).querySelector<HTMLButtonElement>(".sign-mark")!;
  const remove = line(20).querySelector<HTMLButtonElement>(".sign-delete")!;
  const hint = () => document.getElementById("sign-hint")!;
  const point = (target: HTMLElement, pointerType = "mouse") =>
    target.dispatchEvent(new PointerEvent("pointerover", { bubbles: true, pointerType }));
  return { store, list, line, mark, remove, hint, point };
}

describe("the folder list and its action hints", () => {
  afterEach(() => {
    vi.restoreAllMocks();
    document.body.replaceChildren();
  });

  it("keeps full folder and file details accessible even when the row cuts a name", () => {
    const { line } = folderList();
    expect(line(20).getAttribute("aria-label")).toBe("app/, 30.0 GB · 1,204 files, Git checkout");
    expect(line(30).getAttribute("aria-label")).toBe("Docker.raw, 30.0 GB · 29 GB file size, Docker disk image");
    expect(line(10).querySelector(".entity")).toBeNull();
  });

  it("does not leave an empty or stale caption when a rule is untitled", () => {
    const { line, store } = folderList();
    const layout = store.get().layout!;
    expect(line(20).querySelector(".entity")?.textContent).toBe("Git checkout");
    const places = new Map(layout.places);
    places.set(20, { ...places.get(20)!, untitled: true });
    store.update({ layout: { ...layout, places } });
    expect(line(20).querySelector(".entity")).toBeNull();
    expect(line(20).getAttribute("aria-label")).toBe("app/, 30.0 GB · 1,204 files");
  });

  it("uses the hovered row for the keys and the path, without claiming a pending or mismatched name", () => {
    const state = at({ hover: row(20), hoverInfo: node(20, "app") });
    expect(keyTarget(state)).toMatchObject({ id: 20, from: "pointer", info: { id: 20 } });
    expect(locatorModel(state)).toMatchObject({ mode: "hover", name: { text: "app" }, size: "30.0 GB" });
    for (const hoverInfo of [null, node(10, "_bazel_x")]) {
      expect(locatorModel({ ...state, hoverInfo })).toBe("pending");
      expect(keyTarget({ ...state, hoverInfo })?.info).toBeNull();
    }
    expect(locatorModel({ ...state, hover: { ...row(20), row: false } })).toMatchObject({ mode: "place" });
    expect(keyTarget({ ...state, selection: 10 })?.id).toBe(10);
  });

  it("shows a single hint, including the shortcut, and switches in place between the two signs", () => {
    const { mark, remove, hint, point, line } = folderList();
    point(mark);
    const first = hint();
    expect(first.getAttribute("role")).toBe("tooltip");
    expect(first.textContent).toBe("Mark to delete · M");
    expect(first.querySelector("kbd")?.textContent).toBe("M");
    point(remove);
    expect(hint()).toBe(first);
    expect(first.textContent).toBe("Delete now… · Ctrl+Backspace");
    expect(first.querySelector("kbd")?.textContent).toBe("Ctrl+Backspace");
    expect(remove.getAttribute("aria-describedby")).toBe(first.id);
    point(line(20));
    expect(first.hidden).toBe(true);
  });

  it("does not open a mouse hint on touch", () => {
    const { mark, hint, point } = folderList();
    point(mark, "touch");
    expect(hint()?.hidden ?? true).toBe(true);
    point(mark, "pen");
    expect(hint().hidden).toBe(false);
  });

  it("keeps a focused hint when the pointer leaves, then hides it on blur and list scroll", () => {
    const { list, mark, hint } = folderList();
    mark.focus();
    list.dispatchEvent(new PointerEvent("pointerleave"));
    expect(hint().hidden).toBe(false);
    mark.blur();
    expect(hint().hidden).toBe(true);
    mark.focus();
    list.dispatchEvent(new Event("scroll"));
    expect(hint().hidden).toBe(true);
  });

  it.each(["deleteState", "setDeleteState"] as const)("updates a stationary hint on %s changes", (key) => {
    const { store, remove, hint, point } = folderList();
    point(remove);
    expect(hint().querySelector("kbd")?.textContent).toBe("Ctrl+Backspace");
    store.update({ status: { ...status, [key]: "removing" } });
    expect(hint().textContent).toBe("Wait for the delete to finish.");
    expect(hint().querySelector("kbd")).toBeNull();
    store.update({ status: { ...status, [key]: "done" } });
    expect(hint().textContent).toBe("Delete now… · Ctrl+Backspace");
  });

  it("shows the hint above its sign or below it at the top, within both viewport edges", () => {
    const { mark, hint, point, list } = folderList();
    point(mark);
    Object.defineProperties(hint(), { offsetWidth: { value: 120 }, offsetHeight: { value: 24 } });
    const bounds = vi.spyOn(mark, "getBoundingClientRect");
    const place = (left: number, top: number) => {
      bounds.mockReturnValue(new DOMRect(left, top, 20, 20));
      list.dispatchEvent(new PointerEvent("pointerleave"));
      point(mark);
      return hint().style.transform;
    };
    expect(place(0, 100)).toBe("translate(4px, 72px)");
    expect(place(200, 1)).toBe("translate(150px, 25px)");
    expect(place(window.innerWidth - 20, 100)).toBe("translate(" + (window.innerWidth - 124) + "px, 72px)");
  });

  it("hides the old hint when the row disappears", () => {
    const { store, remove, hint, point } = folderList();
    point(remove);
    expect(hint().hidden).toBe(false);
    store.update({ children: { dirId: 0, total: 0, items: [], loading: false } });
    expect(remove.isConnected).toBe(false);
    expect(hint().hidden).toBe(true);
  });
});

describe("rows of the folder list", () => {
  afterEach(() => document.body.replaceChildren());

  it("have no native hint, a label for screen readers, and give the hover of a row", () => {
    const list = document.createElement("ol");
    document.body.append(list);
    const hovers: [number, boolean][] = [];
    let cleared = 0;
    const store = createStore(at({ current: { ...root, ancestors: [{ id: 99, name: "/Users" }] } }));
    const controller = { hoverList: (id: number, r: boolean) => hovers.push([id, r]), clearHover: () => cleared++ } as never;
    mountChildList({ title: document.createElement("h2"), summary: document.createElement("p"), list, more: document.createElement("button") }, store, controller, 200);
    const rows = [...list.querySelectorAll<HTMLElement>("li")];
    expect(rows.map((r) => r.title)).toEqual(["", "", "", ""]);
    expect(list.querySelectorAll("[title]:not([title=''])")).toHaveLength(0);
    expect(rows[0]!.getAttribute("aria-label")).toBe("Up to Users");
    expect(rows[2]!.getAttribute("aria-label")).toBe("app/, 30.0 GB · 1,204 files, Git checkout");
    rows[2]!.querySelector(".row-name")!.dispatchEvent(new MouseEvent("mouseover", { bubbles: true }));
    expect(hovers).toEqual([[20, true]]);
    store.update({ hover: row(20) });
    rows[0]!.dispatchEvent(new MouseEvent("mouseover", { bubbles: true }));
    expect(cleared).toBe(1);
  });
});
