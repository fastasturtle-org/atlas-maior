// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import { Kind, type ChildItem, type NodeInfo } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import { buildLayout } from "../src/model/layout.ts";
import type { MapLabel } from "../src/render/labels.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountChildList } from "../src/views/childlist.ts";
import { el } from "../src/views/dom.ts";

const item = (id: number, name: string, kind: Kind = Kind.Dir): ChildItem => ({ id, name, kind, allocated: 10, logical: 10, files: 1, group: 0, created: null, modified: null });
const folder = (id: number, name: string, ancestors: NodeInfo["ancestors"]): NodeInfo => ({
  scanId: 1,
  id,
  name,
  path: `/r/${name}`,
  kind: Kind.Dir,
  allocated: 100,
  logical: 100,
  files: 3,
  dirs: 2,
  created: null,
  modified: null,
  deletable: false,
  protected: null,
  ancestors,
});

function rig(labels?: () => MapLabel[]) {
  const parts = { labels, title: el("h2"), summary: el("div"), list: el("ol"), more: el("button") as HTMLButtonElement };
  parts.list.tabIndex = 0;
  document.body.replaceChildren(parts.list);
  const children = (dirId: number, items: ChildItem[]) => ({ dirId, total: items.length, items, loading: false });
  const top = folder(1, "top", [{ id: 0, name: "/r" }]);
  const store = createStore<AppState>({
    ...initialState("light", "auto"),
    panelOpen: true,
    current: top,
    children: children(1, [item(10, "a"), item(11, "b"), item(12, "c", Kind.File)]),
  });
  const selected: (number | null)[] = [];
  const controller = {
    select: (id: number | null) => {
      selected.push(id);
      store.update({ selection: id });
    },
    navigateTo: () => undefined,
    goUp: () => undefined,
  } as unknown as Controller;
  mountChildList(parts, store, controller, 200);
  const into = (current: NodeInfo, items: ChildItem[]) => store.update({ current, children: children(current.id, items), selection: null });
  return { parts, store, top, selected, into, children };
}

describe("focus of the index across a change of folder", () => {
  it("keeps folder rows through camera moves but follows visible names in the map index", () => {
    let slot = 1;
    const { parts, store } = rig(() => [{
      type: "tab", slot, level: 1, text: slot === 1 ? "a" : "b", font: "", figFont: "",
      fig: null, box: { x: 0, y: 0, w: 60, h: 20 },
    }]);
    const layout = buildLayout({
      scanId: 1, rootId: 1, width: 200, height: 100, truncated: false,
      rects: [
        [1, -1, 0, Kind.Dir, -1, 0, 0, 200, 100],
        [10, 1, 1, Kind.Dir, -1, 0, 0, 100, 100],
        [11, 1, 1, Kind.Dir, -1, 100, 0, 100, 100],
      ],
      labels: { 10: "a", 11: "b" }, values: { 10: 10, 11: 10 },
    });
    store.update({ layout, folderContents: true });
    const row = parts.list.querySelector<HTMLElement>('[data-id="11"]')!;
    row.focus();
    parts.list.scrollTop = 42;
    for (let i = 1; i <= 30; i++) store.update({ camera: { zoom: 2, x: i / 100, y: 0 } });
    store.update({ zoomNames: { source: layout, scale: 2, labels: layout.labels, values: layout.values } });
    expect(parts.list.querySelector('[data-id="11"]')).toBe(row);
    expect(document.activeElement).toBe(row);
    expect(parts.list.scrollTop).toBe(42);
    store.update({ folderContents: false });
    expect(parts.list.querySelector('[data-id="10"]')).not.toBeNull();
    expect(parts.list.querySelector('[data-id="11"]')).toBeNull();
    slot = 2;
    store.update({ camera: { zoom: 2, x: 0.5, y: 0 } });
    expect(parts.list.querySelector('[data-id="10"]')).toBeNull();
    expect(parts.list.querySelector('[data-id="11"]')).not.toBeNull();
  });

  it("stays in the list after going into a folder", () => {
    const { parts, into } = rig();
    (parts.list.querySelector('[data-id="10"]') as HTMLElement).focus();
    into(folder(10, "a", [{ id: 0, name: "/r" }, { id: 1, name: "top" }]), [item(20, "x"), item(21, "y")]);
    expect(document.activeElement).toBe(parts.list);
  });

  it("goes back to the folder we came from when going up, and selects it", () => {
    const { parts, store, top, selected, into } = rig();
    const a = folder(10, "a", [{ id: 0, name: "/r" }, { id: 1, name: "top" }]);
    into(a, [item(20, "x")]);
    (parts.list.querySelector("[data-up]") as HTMLElement).focus();
    into(top, [item(10, "a"), item(11, "b")]);
    const row = parts.list.querySelector('[data-id="10"]') as HTMLElement;
    expect(document.activeElement).toBe(row);
    expect(selected.at(-1)).toBe(10);
    expect(store.get().selection).toBe(10);
  });

  it("stays in the list when the new folder holds no row of the old one", () => {
    const { parts, into } = rig();
    (parts.list.querySelector('[data-id="11"]') as HTMLElement).focus();
    into(folder(50, "elsewhere", [{ id: 0, name: "/r" }]), [item(60, "q")]);
    expect(document.activeElement).toBe(parts.list);
  });

  it("does not take the focus when it was somewhere else", () => {
    const { parts, into } = rig();
    const outside = document.createElement("button");
    document.body.append(outside);
    outside.focus();
    into(folder(10, "a", [{ id: 0, name: "/r" }, { id: 1, name: "top" }]), [item(20, "x")]);
    expect(document.activeElement).toBe(outside);
    expect(parts.list.contains(document.activeElement)).toBe(false);
  });

  it("keeps the focused row when more rows load in the same folder", () => {
    const { parts, store, top, children } = rig();
    const row = parts.list.querySelector('[data-id="11"]') as HTMLElement;
    row.focus();
    store.update({ children: children(top.id, [item(10, "a"), item(11, "b"), item(12, "c", Kind.File), item(13, "d")]) });
    expect((document.activeElement as HTMLElement).dataset.id).toBe("11");
  });
});
