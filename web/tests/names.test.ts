// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import { layoutTreemap } from "../mock/layout.ts";
import { HOSTILE_NAMES } from "../mock/scenarios.ts";
import { generateTree } from "../mock/tree.ts";
import { itemPath } from "../src/api/search.ts";
import type { SetDeleteProgress, SetMember, SetView } from "../src/api/set.ts";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import { SEARCH_OFF, type SearchView } from "../src/app/search.ts";
import { DECEPTIVE_MARK, deceptiveCode, displayName, middleElide, nodeName, safeText } from "../src/format/names.ts";
import { chainRows } from "../src/model/chain.ts";
import { buildLayout } from "../src/model/layout.ts";
import { locatorModel, nodeTrail, type LocatorModel } from "../src/model/locator.ts";
import { removalView } from "../src/model/removal.ts";
import { belowRoot } from "../src/model/rules.ts";
import { searchSection } from "../src/model/search.ts";
import { folderCaption, LABEL_MIN_H, LABEL_MIN_W, placeLabels } from "../src/render/labels.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { chainRowText } from "../src/views/chainmenu.ts";
import { rowModel, upRowName } from "../src/views/childlist.ts";
import { commandList } from "../src/views/commands.ts";
import { createStore } from "../src/state/store.ts";
import { foundCells } from "../src/views/found.ts";
import { emptyModel } from "../src/views/mapview.ts";
import { mountLocator } from "../src/views/locator.ts";
import { deleteLine } from "../src/views/placemodel.ts";
import { titleBlockModel } from "../src/views/titleblock.ts";
import { mountSetList } from "../src/views/setlist.ts";
import { setListModel } from "../src/views/setlistmodel.ts";
import { sampleLayout } from "./helpers.ts";

const M = DECEPTIVE_MARK;
/** A name with a right-to-left override, a zero-width space, a division slash and a bell. */
const HOSTILE = "a\u202eb\u200bc\u2215d\u0007e";
const SAFE = `a${M}b${M}c${M}d${M}e`;
/** Characters that must never reach the page. */
const HIDDEN = /[\u0000-\u001f\u007f-\u009f\u00ad\u200b-\u200f\u2028-\u202e\u2044\u2060-\u206f\u2215\u29f8\ufeff\uff0f]/u;

describe("middleElide", () => {
  it("keeps the ends of a long name", () => {
    const width = (s: string) => s.length;
    expect(middleElide("node_modules", 20, width)).toBe("node_modules");
    expect(middleElide("node_modules", 7, width)).toBe("nod…les");
    expect(middleElide("abcdef", 1, width)).toBe("a…f");
  });
});

describe("safeText", () => {
  const classes: [string, string[]][] = [
    ["bidi overrides and embeddings", ["\u202a", "\u202b", "\u202c", "\u202d", "\u202e"]],
    ["bidi isolates", ["\u2066", "\u2067", "\u2068", "\u2069"]],
    ["zero-width and direction marks", ["\u200b", "\u200c", "\u200d", "\u200e", "\u200f", "\u2060", "\ufeff"]],
    ["C0 controls", ["\u0000", "\u0007", "\n", "\t", "\r", "\u001b", "\u001f"]],
    ["C1 controls and delete", ["\u007f", "\u0085", "\u009f"]],
    ["slash look-alikes", ["\u2215", "\u2044", "\u29f8", "\uff0f", "\u2571"]],
    ["invisible fillers", ["\u00ad", "\u034f", "\u061c", "\u115f", "\u1160", "\u180e", "\u3164", "\uffa0", "\u2028", "\u2029", "\u206a", "\ufff9"]],
    ["tag characters", ["\u{e0001}", "\u{e0041}", "\u{e007f}"]],
  ];
  for (const [label, chars] of classes) {
    it(`marks ${label}`, () => {
      for (const c of chars) {
        expect(deceptiveCode(c.codePointAt(0)!)).toBe(true);
        expect(safeText(`x${c}y`)).toBe(`x${M}y`);
      }
    });
  }

  it("marks each character, and leaves no bidi control, zero-width or control character", () => {
    expect(safeText(HOSTILE)).toBe(SAFE);
    expect(safeText("\u202e\u202e")).toBe(`${M}${M}`);
    expect(safeText(HOSTILE)).not.toMatch(HIDDEN);
  });

  it("keeps joiners only inside emoji, including variation selectors and skin tones", () => {
    for (const name of ["family 👩‍👩‍👧‍👦.txt", "👩🏽‍💻", "❤️‍🔥", "🏳️‍🌈"]) expect(safeText(name)).toBe(name);
    expect(safeText("\u202e👩🏽‍💻\u200d.txt")).toBe(`${M}👩🏽‍💻${M}.txt`);
    expect(safeText("a\u200d💻👩\u200db")).toBe(`a${M}💻👩${M}b`);
    expect(safeText("a🏽\u200d💻")).toBe(`a🏽${M}💻`);
    expect(safeText("👩\u200b💻")).toBe(`👩${M}💻`);
    expect(safeText("\u200d👩\u200d")).toBe(`${M}👩${M}`);
  });

  it("keeps an emoji whole at a cut or a search highlight", () => {
    const family = "👩‍👩‍👧‍👦";
    expect(middleElide(family + "abcdef", 3, (s) => s.replace(family, "x").length)).toBe(family + "…f");
    const item = { id: 9, name: family + ".txt", kind: Kind.File, parentId: 1, parentPath: "/p", allocated: 5, modified: null };
    const view: SearchView = { ...SEARCH_OFF, phase: "done", query: "👧", scanId: 1, items: [item], total: 1 };
    expect(searchSection(view).rows[0]!.name).toEqual([{ text: family, match: true }, { text: ".txt", match: false }]);
  });

  it("keeps real names as they are", () => {
    for (const name of ["plain.txt", "Кириллица и пробелы", "emoji 📦🚀", "שלום עולם", "مرحبا بالعالم", "café decomposed", "a b/c", "100% done #?", "日本語 한국어", "back\\slash", "<b>bold</b>"]) {
      expect(safeText(name)).toBe(name);
    }
    // Hebrew and Arabic letters stay; only the hidden characters around them go.
    expect(safeText("\u202eשלום\u200f.txt")).toBe(`${M}שלום${M}.txt`);
    expect(safeText("مرحبا\u061cعالم")).toBe(`مرحبا${M}عالم`);
  });

  it("names the same way for the root and for the others", () => {
    expect(displayName(`/Users/${HOSTILE}`, true)).toBe(SAFE);
    expect(displayName(HOSTILE, false)).toBe(SAFE);
    expect(displayName("/Users/שלום", true)).toBe("שלום");
    expect(nodeName({ name: HOSTILE, ancestors: [{}] })).toBe(SAFE);
  });
});

function node(partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id: 7,
    name: HOSTILE,
    path: `/Users/x/${HOSTILE}`,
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

const state = (patch: Partial<AppState> = {}): AppState => ({ ...initialState("light"), ...patch });

/** What each view makes of one hostile name: a table of the display form of the places that the page names. */
describe("the views show the display form", () => {
  const root = node({ id: 0, name: "/Users/x", path: "/Users/x", ancestors: [] });
  const hostile = node();

  it("the locator: path segments, name and hint", () => {
    const parent = node({ id: 5, name: `p${HOSTILE}`, path: `/Users/x/p${HOSTILE}`, ancestors: [{ id: 0, name: "/Users/x" }] });
    const item = node({ id: 8, kind: Kind.File, path: `${parent.path}/${HOSTILE}`, ancestors: [{ id: 0, name: "/Users/x" }, { id: 5, name: parent.name }] });
    const m = locatorModel(state({ current: root, selection: 8, selectionInfo: item })) as LocatorModel;
    expect(m.name.text).toBe(SAFE);
    expect(m.segments.map((s) => s.text)).toEqual(["Users", "x", `p${SAFE}`]);
    expect(m.path).toBe(`/Users/x/p${SAFE}/${SAFE}`);
    expect(nodeTrail(item).map((t) => t.text)).toEqual(["Users", "x", `p${SAFE}`, SAFE]);
    const pre = locatorModel(state({ phase: "waiting", status: { rootPath: `/Users/${HOSTILE}` } as never })) as LocatorModel;
    expect(pre.name.text).toBe(SAFE);
    expect(pre.path).toBe(`/Users/${SAFE}`);
  });

  it("the stored map label and the visible folder caption", () => {
    const layout = buildLayout({ scanId: 1, rootId: 0, width: 200, height: 100, truncated: false, rects: [[0, -1, 0, 1, -1, 0, 0, 200, 100], [1, 0, 1, 1, -1, 2, 16, 120, 82]], labels: { "0": "root", "1": HOSTILE } });
    expect(layout.labels.get(1)).toBe(SAFE);
    expect(folderCaption(layout, 1)).toBe(SAFE);
  });

  it("the canvas text of a whole tree has no hidden character and keeps the Hebrew name", () => {
    const tree = generateTree({ rootPath: "/Users/x", nodes: 3000, seed: 5, names: HOSTILE_NAMES });
    const map = layoutTreemap(tree.root, 1124, 852, { minPx: 3, maxRects: 50000, metric: "allocated", collapse: true, labelW: LABEL_MIN_W, labelH: LABEL_MIN_H });
    const layout = buildLayout({ scanId: 1, rootId: 0, width: 1124, height: 852, ...map });
    const raw = Object.values(map.labels);
    expect(raw.some((t) => HIDDEN.test(t))).toBe(true);
    expect(raw.some((t) => t.includes("שלום עולם"))).toBe(true);
    const texts = [...layout.labels.values()];
    expect(texts.length).toBe(raw.length);
    for (const t of texts) expect(t).not.toMatch(HIDDEN);
    expect(texts.some((t) => t.includes("שלום עולם"))).toBe(true);
    const plan = placeLabels(layout, (_font, text) => [...text].length * 6, { serif: "serif", sans: "sans" });
    for (const l of plan.labels) {
      if (l.type === "file") for (const line of l.lines) expect(line).not.toMatch(HIDDEN);
      else if (l.type === "tab" || l.type === "region" || l.type === "figure") expect(l.text).not.toMatch(HIDDEN);
    }
    expect(plan.labels.length).toBeGreaterThan(0);
  });

  it("keeps the hovered name and the full path hint free of hidden characters", () => {
    const layout = sampleLayout();
    const info = node({ id: 1 });
    const nav = document.createElement("nav");
    const store = createStore(state({ layout, current: root }));
    mountLocator(nav, store, {} as Controller);
    store.update({ hover: { id: 1, slot: 1, source: "map", pointer: { x: 0, y: 0 } }, hoverInfo: info });
    expect(nav.querySelector(".loc-name-text")!.textContent).toBe(SAFE);
    expect(nav.querySelector(".locator")!.getAttribute("title")).toBe(root.path + "/" + SAFE);
  });

  it("the index: rows, the up row and the title hint", () => {
    expect(rowModel({ id: 1, name: HOSTILE, kind: Kind.File, allocated: 1, logical: 1, files: 1 } as never, 10).name).toBe(SAFE);
    const s = state({ current: node({ ancestors: [{ id: 0, name: `/Users/${HOSTILE}` }] }) });
    expect(upRowName(s)).toBe(SAFE);
  });

  it("the path bar and its hint", () => {
    const nav = document.createElement("nav");
    mountLocator(nav, createStore(state({ shell: "sheet", current: hostile })), {} as Controller);
    expect(nav.querySelector(".loc-name-text")!.textContent).toBe(SAFE);
    expect(nav.querySelector(".locator")!.getAttribute("title")).toBe(`/Users/x/${SAFE}`);
  });

  it("the chain menu", () => {
    const layout = sampleLayout();
    const current = node({ id: 1, name: "dir", path: "/Users/x/dir", ancestors: [{ id: 0, name: "/Users/x" }] });
    const info = node({ id: 3, name: HOSTILE, kind: Kind.File, path: `/Users/x/dir/${HOSTILE}`, ancestors: [{ id: 0, name: "/Users/x" }, { id: 1, name: `d${HOSTILE}` }] });
    const rows = chainRows(layout, current, info)!;
    expect(rows.map((r) => r.name)).toEqual(["dir", SAFE]);
    expect(chainRowText(rows[1]!, 10).name).toBe(SAFE);
  });

  it("the commands: open and reveal, set, and the Go to rows", () => {
    const children = { items: [{ id: 3, name: HOSTILE, kind: Kind.Dir, allocated: 5, logical: 5, files: 1 }] } as never;
    const s = state({ phase: "ready", current: root, selection: 7, selectionInfo: hostile, children, status: { state: "ready", revealEnabled: true } as never });
    const labels = commandList(s, {} as Controller, () => undefined, createStore(s)).map((c) => c.label);
    expect(labels).toContain(`Open ${SAFE}`);
    expect(labels).toContain(`Reveal ${SAFE} in Finder`);
    expect(labels).toContain(`${SAFE}/`);
    for (const l of labels) expect(l).not.toMatch(HIDDEN);
  });

  it("the search rows of the command box", () => {
    const item = { id: 9, name: HOSTILE, kind: Kind.File, parentId: 1, parentPath: `/Users/x/p${HOSTILE}`, allocated: 5, modified: null };
    const view: SearchView = { ...SEARCH_OFF, phase: "done", query: "b", scanId: 1, items: [item], total: 1 };
    const section = searchSection(view);
    expect(section.rows[0]!.name.map((p) => p.text).join("")).toBe(SAFE);
    expect(section.rows[0]!.name.some((p) => p.match)).toBe(true);
    const cells = foundCells(section.rows[0]!, { text: `/Users/x/p${SAFE}`, wrap: false });
    const text = cells.map((c) => (c as Element).textContent).join("|");
    expect(text).toContain(SAFE);
    expect(text).not.toMatch(HIDDEN);
    const main = cells[1] as Element;
    expect(main.getAttribute("title")).toBe(safeText(itemPath(item)));
    expect(itemPath(item)).toBe(`/Users/x/p${HOSTILE}/${HOSTILE}`);
  });

  it("uses safe display text for recognized item paths", () => {
    const path = `/Users/x/${HOSTILE}/node_modules`;
    expect(safeText(belowRoot(path, "/Users/x"))).toBe(`${SAFE}/node_modules`);
  });

  it("the review shows safe group names, rows, excluded items and results but preserves the exact paths", () => {
    const member = (over: Partial<SetMember>): SetMember => ({ entry: 1, path: `/r/${HOSTILE}`, id: 2, isDir: true, allocated: 1, files: 1, keptAllocated: 0, changed: null, kept: [{ entry: 2, path: `/r/${HOSTILE}/k${HOSTILE}`, id: 3, allocated: 1, files: 1, changed: null, unsure: null }], ...over });
    const set = { scanId: 1, revision: 1, places: 1, present: 1, allocated: 1, files: 1, kept: 1, members: [member({})], warnings: [`left out ${HOSTILE}`] } as SetView;
    const progress = {
      state: "done",
      scanId: 1,
      total: { places: 1, files: 1, bytes: 1 },
      removed: { files: 1, bytes: 1 },
      current: null,
      members: [{ path: `/r/${HOSTILE}`, state: "failed", reason: null, estimate: { files: 1, bytes: 1 }, removed: { files: 0, bytes: 0 }, errors: 1, messages: [`cannot remove ${HOSTILE}`] }],
      errors: 1,
      problem: null,
      result: null,
      rescan: false,
      elapsedMs: 0,
    } as unknown as SetDeleteProgress;
    const s = state({ phase: "ready", sheet: "set", status: { rootPath: "/r", scanId: 1, deleteEnabled: true } as never, deleteSet: set, setDeletion: { phase: "done", progress, message: null } });
    const m = setListModel(s, "place");
    const row = m.groups[0]!.rows[0]!;
    expect(row.name).toBe(`${SAFE}/`);
    expect(row.kept[0]!.name).toBe(`k${SAFE}`);
    expect(row.path).toBe(set.members[0]!.path);
    expect(row.kept[0]!.path).toBe(set.members[0]!.kept[0]!.path);
    expect(m.warnings).toEqual([`left out ${SAFE}`]);
    expect(m.outcome!.causes[0]).toMatchObject({ words: `cannot remove ${SAFE}`, system: `cannot remove ${SAFE}` });
    const root = document.createElement("section");
    mountSetList(root, createStore(s), {} as Controller);
    expect(root.textContent).toContain(SAFE);
    expect(root.textContent).not.toMatch(HIDDEN);
    for (const button of root.querySelectorAll("button")) {
      expect(button.title).not.toMatch(HIDDEN);
      expect(button.getAttribute("aria-label") ?? "").not.toMatch(HIDDEN);
    }
    const nested = { ...s, deleteSet: { ...set, members: [member({ path: `/r/${HOSTILE}/file`, kept: [] })] } };
    expect(setListModel(nested, "place").groups[0]!.head).toBe(`${SAFE}/`);
  });

  it("the delete messages of one item, and the plate on the map", () => {
    const progress = { state: "removing", id: 1, scanId: 1, path: `/r/${HOSTILE}`, total: { files: 3, bytes: 1000 }, removed: { files: 1, bytes: 100 }, current: null, errors: 0, messages: [], problem: null, result: null, rescan: false, elapsedMs: 0 } as never;
    const deletion = { phase: "removing", name: HOSTILE, path: `/r/${HOSTILE}`, progress, message: null } as never;
    expect(deleteLine(deletion).name).toBe(SAFE);
    expect(deleteLine({ ...(deletion as object), phase: "failed", message: `no ${HOSTILE}` } as never).before).toBe(`Deletion interrupted. no ${SAFE}`);
    expect(deleteLine({ ...(deletion as object), phase: "refused", message: `no ${HOSTILE}` } as never).before).toBe(`Not deleted: no ${SAFE}`);
    const failed = deleteLine({ ...(deletion as object), phase: "failed", progress: { ...(progress as object), errors: 1, messages: [`bad ${HOSTILE}`] } } as never);
    expect(failed.details).toEqual([`bad ${SAFE}`]);
    const s = state({ layout: sampleLayout(), current: { id: 0, scanId: 1, ancestors: [{ id: 90, name: "/" }] } as unknown as NodeInfo, viewport: { width: 800, height: 400, pixelRatio: 1 }, deletion });
    const view = removalView({ ...s, deletion: { ...(deletion as object), progress: { ...(progress as object), id: 1 } } as never }, null);
    expect(`${view?.plate?.name ?? ""}${view?.line ?? ""}`).not.toMatch(HIDDEN);
  });

  it("the empty folder text and the first scan screen", () => {
    const current = node({ id: 1, allocated: 0, path: `/Users/x/${HOSTILE}` });
    const m = emptyModel(state({ phase: "ready", current, children: { dirId: 1, loading: false, total: 0, items: [] } as never }))!;
    expect(m.detail).toBe(`/Users/x/${SAFE}`);
    const block = titleBlockModel(state({ phase: "waiting", status: { state: "cancelled", cancelled: true, rootPath: `/${HOSTILE}`, scanId: null, ready: null } as never }))!;
    expect(`${block.folder}${block.name}${block.path}${block.note}`).not.toMatch(HIDDEN);
  });
});

describe("the true bytes stay", () => {
  it("the display form is a new string; the names and paths of the data are not changed", () => {
    const info = node();
    safeText(info.path);
    safeText(info.name);
    expect(info.path).toBe(`/Users/x/${HOSTILE}`);
    expect(info.name).toBe(HOSTILE);
    const item = { id: 9, name: HOSTILE, kind: Kind.File, parentId: 1, parentPath: "/p", allocated: 5, modified: null };
    searchSection({ ...SEARCH_OFF, phase: "done", query: "a", scanId: 1, items: [item], total: 1 });
    expect(itemPath(item)).toBe(`/p/${HOSTILE}`);
    expect(item.name).toBe(HOSTILE);
  });
});
