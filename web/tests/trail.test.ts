// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import { cutHash, cutMiddle, cutToWidth, fitName, graphemes, isHashName } from "../src/format/names.ts";
import { keyTarget } from "../src/model/keytarget.ts";
import { narrowTarget, trailSteps, widenTarget, type TrailState } from "../src/model/trail.ts";
import { hoverKeyHints } from "../src/views/keyhints.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { bindKeys, mapKeyFocus } from "../src/views/keys.ts";
import { plateMode, platePosition, upPosition } from "../src/views/stepplate.ts";
import { mountTooltip } from "../src/views/tooltip.ts";
import { sampleLayout } from "./helpers.ts";

/** /Users/x is the scan root (0); the shown folder is dev (7): dev/a (8)/b (9)/c (10)/f.txt (11). */
const chain = [
  { id: 0, name: "/Users/x" },
  { id: 7, name: "dev" },
  { id: 8, name: "a" },
  { id: 9, name: "b" },
  { id: 10, name: "c" },
];
function info(id: number, partial: Partial<NodeInfo> = {}): NodeInfo {
  const at = chain.findIndex((c) => c.id === id);
  const ancestors = at >= 0 ? chain.slice(0, at) : chain;
  const name = at >= 0 ? chain[at]!.name : "f.txt";
  return {
    scanId: 1, id, name, path: `/Users/x/${[...ancestors.slice(1).map((a) => a.name), name].join("/")}`,
    kind: at >= 0 ? Kind.Dir : Kind.File, allocated: 1000 * (12 - id), logical: 0, files: 1, dirs: 0,
    created: null, modified: null, deletable: true, protected: null, ancestors, ...partial,
  };
}
const dev = info(7);
const leaf = info(11);
const at = (patch: Partial<TrailState>): TrailState => ({ current: dev, layout: null, selection: null, selectionInfo: null, trail: leaf, hover: null, hoverInfo: null, ...patch });

describe("the trail", () => {
  it("lists the folders below the shown folder down to the item, the outermost first", () => {
    expect(trailSteps(dev, leaf).map((s) => s.id)).toEqual([8, 9, 10, 11]);
    expect(trailSteps(dev, leaf).at(-1)).toMatchObject({ name: "f.txt", isDir: false });
    expect(trailSteps(info(9), leaf).map((s) => s.id)).toEqual([10, 11]);
    expect(trailSteps(dev, { ...leaf, scanId: 2 })).toEqual([]);
    expect(trailSteps(info(10), info(8))).toEqual([]);
    expect(trailSteps(dev, dev)).toEqual([]);
  });

  it("widens along the trail up to the folder below the shown one, and narrows back to the item", () => {
    expect(widenTarget(at({ selection: 11 }))).toEqual({ id: 10, trail: null });
    expect(widenTarget(at({ selection: 9 }))).toEqual({ id: 8, trail: null });
    expect(widenTarget(at({ selection: 8 }))).toBeNull();
    expect(narrowTarget(at({ selection: 8 }))).toBe(9);
    expect(narrowTarget(at({ selection: 10 }))).toBe(11);
    expect(narrowTarget(at({ selection: 11 }))).toBeNull();
    expect(narrowTarget(at({ selection: null }))).toBeNull();
  });

  it("widens a selection off the trail by its own details, which start a new trail", () => {
    const sel = info(10);
    expect(widenTarget(at({ trail: null, selection: 10, selectionInfo: sel }))).toEqual({ id: 9, trail: sel });
    expect(widenTarget(at({ trail: null, selection: 10, selectionInfo: null }))).toBeNull();
  });

  it("with no selection widens to the folder that holds the block under the pointer", () => {
    // sampleLayout: root 0 holds dir 1 and file 2; dir 1 holds files 3, 4 and small items (slot 5).
    const layout = sampleLayout();
    const root = { ...info(0), ancestors: [], id: 0, name: "/Users/x" };
    const dir = { ...info(1), id: 1, name: "dir", ancestors: [{ id: 0, name: "/Users/x" }] };
    const file3 = { ...info(3), id: 3, name: "f3", kind: Kind.File, ancestors: [{ id: 0, name: "/Users/x" }, { id: 1, name: "dir" }] };
    const hover = (slot: number, id: number) => ({ id, slot, source: "map" as const });
    const base = { current: root, layout, trail: null, selection: null };
    expect(widenTarget(at({ ...base, hover: hover(3, 3), hoverInfo: file3 }))).toEqual({ id: 1, trail: file3 });
    expect(widenTarget(at({ ...base, hover: hover(5, -1), hoverInfo: dir }))).toEqual({ id: 1, trail: dir });
    expect(widenTarget(at({ ...base, hover: hover(1, 1), hoverInfo: dir }))).toBeNull();
    expect(widenTarget(at({ ...base, hover: hover(3, 3), hoverInfo: null }))).toBeNull();
    expect(widenTarget(at({ ...base, hover: { ...hover(3, 3), source: "list" }, hoverInfo: file3 }))).toBeNull();
  });
});

describe("hash-like names", () => {
  it.each([
    ["ab830356f1c2e4d7a9b08e1f5c3d6a2b7e4f90c1d8a3b5e6f7c2d4e1a9b0945507c", "ab830356…0945507c"],
    ["0a1b2c3d-4e5f-6789-abcd-ef0123456789", "0a1b2c3d…23456789"],
    ["5e1f09a7c3d2b4e6f8a0c2e4.pack", "5e1f09a7…f8a0c2e4.pack"],
    ["ab830356f1c2e4d7a9b08e1f5c3d6a2b7e4f90c1/", "ab830356…7e4f90c1/"],
    ["dGhpcyBpcyBhIHRlc3Q9PT0xMjM0NTY3OA", "dGhpcyBp…M0NTY3OA"],
    ["Supercalifragilisticexpialidocious", "Supercalifragilisticexpialidocious"],
    ["node_modules", "node_modules"],
    ["IMG_8767.mov", "IMG_8767.mov"],
    ["3f9a0c21d8e4b7aa", "3f9a0c21d8e4b7aa"],
  ])("%s → %s", (name, cut) => {
    expect(cutHash(name)).toBe(cut);
  });

  it("knows a hash by its hex digits or a mixed run of letters and digits, not by its length", () => {
    expect(isHashName("a-very-long-name-that-has-no-spaces-at-all")).toBe(false);
    expect(isHashName("App-bxfyzmlqkdjhgcaohrhfnqyhnqkb")).toBe(false);
    expect(isHashName("very-long-monorepo-checkout-name-2026")).toBe(false);
    expect(isHashName("deadbeefdeadbeefdeadbeef")).toBe(true);
    expect(isHashName("3f9a0c21d8e4b7aa")).toBe(true);
  });
});

describe("long names cut in the middle", () => {
  it("keeps eight characters at the start and at the end, with the extension", () => {
    expect(cutMiddle("AbstractTransactionalRepositoryIntegrationTest.java", 24)).toBe("AbstractTransac…est.java");
    expect(cutMiddle("very-long-monorepo-checkout-name-2026", 24)).toBe("very-long-monor…ame-2026");
    expect(cutMiddle("a.min.chunk.with-a-very-long-extension.bundlejs", 17)).toBe("a.min.ch…ion.bundlejs");
    expect(cutMiddle("short.txt", 24)).toBe("short.txt");
    expect(cutMiddle("abcdefghijklmnopqrstuvwxyz", 5)).toBe("abcdefgh…stuvwxyz");
  });

  it("counts graphemes: no emoji or accent is split", () => {
    const family = "\u{1F469}\u200D\u{1F469}\u200D\u{1F467}\u200D\u{1F466}";
    const name = `${family}${family} summer photos of the family ${family}.jpg`;
    const cut = cutMiddle(name, 17);
    expect(graphemes(cut).length).toBe(17);
    expect(cut.startsWith(`${family}${family}`)).toBe(true);
    expect(cut.endsWith(`${family}.jpg`)).toBe(true);
    const accents = "cafe\u0301-".repeat(6) + "end.txt";
    expect(graphemes(cutMiddle(accents, 17)).every((g) => g !== "\u0301")).toBe(true);
    expect(cutMiddle("Отчёт о проделанной работе за второй квартал.docx", 24)).toBe("Отчёт о продела…тал.docx");
    expect(graphemes(cutMiddle("東京オリンピック開会式の写真アルバムと動画の全記録.zip", 17)).length).toBe(17);
  });

  it("cuts to a width, never below eight characters on each side", () => {
    const width = (s: string) => graphemes(s).length * 10;
    expect(cutToWidth("abcdefghijklmnopqrstuvwxyz.txt", 300, width)).toBe("abcdefghijklmnopqrstuvwxyz.txt");
    expect(cutToWidth("abcdefghijklmnopqrstuvwxyz.txt", 200, width)).toBe("abcdefghijk…wxyz.txt");
    expect(cutToWidth("abcdefghijklmnopqrstuvwxyz.txt", 20, width)).toBe("abcdefgh…wxyz.txt");
  });

  it("fits a fixed column down to the extension without splitting graphemes", () => {
    const name = "AbstractTransactionalRepositoryIntegrationTest.java";
    const fit = (s: string, width: number) => fitName(s, t => graphemes(t).length <= width);
    expect(fit(name, 24)).toBe("AbstractTransac…est.java");
    expect(fit(name, 11)).toBe("Abstr….java");
    expect(fit(name, 6)).toBe("….java");
    expect(fit(name, 1)).toBe("…");
    expect(fit(name, 0)).toBe("");
    expect(fit("short.txt", 9)).toBe("short.txt");
    expect(fit("🧑‍💻a\u0301-archive.zip", 7)).toBe("🧑‍💻a\u0301….zip");
    expect(fit("aa11bb22cc33dd44ee55ff66.bundlejs", 12)).toBe("aa….bundlejs");
    expect(fit("длинная папка/", 8)).toBe("длин…ка/");
  });
});

describe("Up and Down go to the map only from the map, the path line or the page", () => {
  afterEach(() => document.body.replaceChildren());

  it("leaves the keys to the index, the menu, text fields and the command box", () => {
    document.body.innerHTML = `<section id="map"><button id="plate">x</button></section><ol id="list" tabindex="0"></ol><input id="field"><nav id="path"><button id="row" tabindex="-1"></button></nav>`;
    const store = createStore<AppState>({ ...initialState("light"), selection: 3 });
    const calls: string[] = [];
    bindKeys(window, store, { widen: () => calls.push("widen"), narrow: () => calls.push("narrow") } as never, () => undefined, true);
    const press = (target: Element | null, key: string) => (target ?? document.body).dispatchEvent(new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true }));
    press(null, "ArrowUp");
    press(document.getElementById("plate"), "ArrowDown");
    press(document.getElementById("row"), "ArrowUp");
    press(document.getElementById("list"), "ArrowUp");
    press(document.getElementById("field"), "ArrowDown");
    expect(calls).toEqual(["widen", "narrow", "widen"]);
    store.update({ menu: { kind: "more", x: 0, y: 0 } });
    press(null, "ArrowUp");
    store.update({ menu: null, commandsOpen: true });
    press(null, "ArrowUp");
    expect(calls).toEqual(["widen", "narrow", "widen"]);
    expect(mapKeyFocus(null)).toBe(true);
    expect(mapKeyFocus(document.getElementById("list"))).toBe(false);
  });
});

describe("the plate of the folder above", () => {
  const surface = { w: 800, h: 600 };
  const plate = { w: 120, h: 20 };
  it("stands above the block, left edges aligned, and never covers it", () => {
    expect(platePosition({ x: 300, y: 200, w: 5, h: 6 }, plate, surface)).toEqual({ x: 299, y: 179, side: "above" });
  });
  it("goes beside the block at the top edge, and stays inside the map", () => {
    expect(platePosition({ x: 300, y: 4, w: 5, h: 6 }, plate, surface)).toEqual({ x: 308, y: 4, side: "beside" });
    expect(platePosition({ x: 790, y: 4, w: 6, h: 6 }, plate, surface)).toEqual({ x: 667, y: 4, side: "beside" });
    expect(platePosition({ x: 760, y: 300, w: 6, h: 6 }, plate, surface).x).toBe(678);
  });
});

describe("the name tag of the selection", () => {
  const box = { x: 10, y: 20, w: 80, h: 16 };
  it("keeps only Up when the block shows its own name and size", () => {
    expect(plateMode([{ slot: 4, type: "file", full: true, box }], 4)).toBe("button");
    expect(plateMode([{ slot: 4, type: "tab", full: true, box }], 4)).toBe("button");
  });
  it("keeps partial folder captions visible when offering Up", () => {
    expect(plateMode([{ slot: 3, type: "tab", full: true, box }, { slot: 4, type: "tab", full: false, box }], 4)).toBe("button");
  });
  it("picks a free corner before covering a two-line checkout caption", () => {
    const anchor = { x: 10, y: 20, w: 80, h: 100 };
    const at = upPosition(anchor, { w: 20, h: 20 }, { w: 800, h: 600 }, [{ slot: 2, box: { ...box, h: 32 } }]);
    expect(at).toEqual({ x: 66, y: 96, side: "corner" });
  });
  it("stands beside a block with no label", () => {
    expect(plateMode([{ slot: 3, type: "file", full: true, box }], 4)).toBe("outside");
    expect(plateMode([{ slot: 4, type: "figure", full: false, box }], 4)).toBe("outside");
  });
});

describe("the key line of the tooltip", () => {
  afterEach(() => vi.useRealTimers());

  it("comes with the tooltip, at once on each block, and not with a selection", () => {
    vi.useFakeTimers();
    const layout = sampleLayout();
    const store = createStore<AppState>({ ...initialState("light"), layout });
    const tip = document.createElement("div");
    mountTooltip(tip, store, 0, undefined, () => [], { keys: () => [{ key: "↑", word: "dir/", fig: "1 GB" }], onChange: () => undefined });
    const hintShown = () => !tip.querySelector<HTMLElement>(".tip-hint")!.hidden;
    store.update({ hover: { id: 3, slot: 3, source: "map", pointer: { x: 5, y: 5 } }, hoverInfo: info(11, { id: 3 }) });
    vi.advanceTimersByTime(0);
    expect(tip.hidden).toBe(false);
    expect(hintShown()).toBe(true);
    store.update({ hover: { id: 4, slot: 4, source: "map", pointer: { x: 9, y: 5 } }, hoverInfo: info(11, { id: 4 }) });
    expect(hintShown()).toBe(true);
    expect(tip.querySelector(".tip-hint")!.textContent).toBe("↑dir/1 GB");
    store.update({ selection: 4 });
    expect(hintShown()).toBe(false);
  });
});

describe("the target of M, Mod+Backspace and Up", () => {
  const layout = sampleLayout();
  const file3 = { ...info(11), id: 3, name: "f3", path: "/Users/x/dir/f3", ancestors: [{ id: 0, name: "/Users/x" }, { id: 1, name: "dir" }] };
  const base = { ...initialState("light"), current: { ...info(0), id: 0, ancestors: [] }, layout } as AppState;
  const onMap = (slot: number, id: number) => ({ id, slot, source: "map" as const, pointer: { x: 1, y: 1 } });
  it.each([
    ["the selection, whatever the pointer is on", { selection: 4, hover: onMap(3, 3), hoverInfo: file3 }, 4, "selection"],
    ["the block under the pointer", { hover: onMap(3, 3), hoverInfo: file3 }, 3, "pointer"],
    ["a row of the index under the pointer", { hover: { id: 2, slot: 2, source: "list" as const, pointer: null } }, 2, "pointer"],
    ["the shown folder", {}, 0, "shown"],
  ])("is %s", (_what, patch, id, from) => {
    expect(keyTarget({ ...base, ...patch })).toMatchObject({ id, from });
  });

  it("is none over small items, and none while the details of the block under the pointer are not here", () => {
    expect(keyTarget({ ...base, hover: onMap(5, -1), hoverInfo: { ...info(1), id: 1 } })).toBeNull();
    expect(keyTarget({ ...base, hover: onMap(3, 3), hoverInfo: null })).toBeNull();
    expect(keyTarget({ ...base, hover: onMap(3, 3), hoverInfo: { ...file3, id: 4 } })).toBeNull();
  });

  it("sends M and Mod+Backspace to the item under the pointer only with no selection", () => {
    const calls: string[] = [];
    const controller = {
      markKeyTarget: () => calls.push("mark pointer"),
      deleteKeyTarget: async () => void calls.push("delete pointer"),
      set: { toggle: async (id: number | null) => void calls.push(`mark ${id}`) },
      itemDelete: { start: async (id: number) => void calls.push(`delete ${id}`) },
    } as never;
    const store = createStore<AppState>({ ...base, status: { deleteEnabled: true } as never, hover: onMap(3, 3), hoverInfo: file3 });
    const target = new EventTarget() as Window;
    bindKeys(target, store, controller, () => undefined, true);
    const press = (key: string, mods: KeyboardEventInit = {}) => target.dispatchEvent(new KeyboardEvent("keydown", { key, cancelable: true, ...mods }));
    press("m");
    press("Backspace", { metaKey: true });
    store.update({ selection: 9, selectionInfo: { ...info(10), id: 9, deletable: true } });
    press("m");
    press("Backspace", { metaKey: true });
    store.update({ selection: null, hover: onMap(5, -1), hoverInfo: { ...info(1), id: 1 } });
    press("m");
    expect(calls).toEqual(["mark pointer", "delete pointer", "mark 9", "delete 9"]);
  });
});

describe("the keys line of the tooltip", () => {
  const layout = sampleLayout();
  const dir = { ...info(1), id: 1, name: "dir", path: "/Users/x/dir", ancestors: [{ id: 0, name: "/Users/x" }] };
  const file3 = { ...info(11), id: 3, name: "f3", path: "/Users/x/dir/f3", deletable: true, ancestors: [{ id: 0, name: "/Users/x" }, { id: 1, name: "dir" }] };
  const member = (path: string, kept: string[] = []) => ({
    entry: 1, path, id: 1, isDir: true, allocated: 0, files: 0, keptAllocated: 0, changed: null,
    kept: kept.map((k) => ({ entry: 2, path: k, id: 3 })),
  });
  const set = (members: ReturnType<typeof member>[]) => ({ scanId: 1, revision: 1, places: members.length, present: members.length, allocated: 0, files: 0, kept: 0, members, warnings: [] }) as never;
  const at = (patch: Partial<AppState>) =>
    ({
      ...initialState("light"),
      current: { ...info(0), id: 0, ancestors: [] },
      layout,
      status: { deleteEnabled: true } as never,
      deleteSet: set([]),
      hover: { id: 3, slot: 3, source: "map", pointer: { x: 1, y: 1 } },
      hoverInfo: file3,
      ...patch,
    }) as AppState;
  const line = (state: AppState, mac = true) => hoverKeyHints(state, mac, () => 1_000_000).map((k) => `${k.key} ${k.word}${k.fig ? ` ${k.fig}` : ""}`).join(" · ");

  it.each([
    ["a plain file", {}, "M mark · ⌘⌫ delete · ↑ dir/ 1.00\u2009MB"],
    ["a marked file", { deleteSet: set([member("/Users/x/dir/f3")]) }, "M unmark · ⌘⌫ delete · ↑ dir/ 1.00\u2009MB"],
    ["a file inside a marked folder", { deleteSet: set([member("/Users/x/dir")]) }, "M exclude · ⌘⌫ delete · ↑ dir/ 1.00\u2009MB"],
    ["an item the server may not delete", { hoverInfo: { ...file3, deletable: false, protected: "a top-level folder of the disk" } }, "↑ dir/ 1.00\u2009MB"],
    ["any item while delete is off", { status: { deleteEnabled: false } as never }, "↑ dir/ 1.00\u2009MB"],
    ["any item with a selection", { selection: 1, selectionInfo: dir }, ""],
    ["a block of small items", { hover: { id: -1, slot: 5, source: "map", pointer: null }, hoverInfo: dir }, "↑ dir/ 1.00\u2009MB"],
  ])("for %s: %s", (_what, patch, text) => {
    expect(line(at(patch as Partial<AppState>))).toBe(text);
  });

  it("writes the delete key of the platform", () => {
    expect(line(at({}), false)).toBe("M mark · Ctrl+Backspace delete · Up dir/ 1.00\u2009MB");
  });
});
