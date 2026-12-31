// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { toSetView } from "../src/api/set.ts";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { formatFigure } from "../src/format/format.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountChildList } from "../src/views/childlist.ts";
import { byId } from "../src/views/dom.ts";
import { mountEdition } from "../src/views/edition.ts";
import { mountFreeSpace } from "../src/views/freespace.ts";
import { fillIcons } from "../src/views/icons.ts";
import { mountLegend } from "../src/views/legend.ts";
import { mountLocator } from "../src/views/locator.ts";
import { mountPlace } from "../src/views/place.ts";
import { mountRail, mountSheetSwitch } from "../src/views/rail.ts";
import { mountSetList } from "../src/views/setlist.ts";
import { mountStatusBar } from "../src/views/statusbar.ts";
import { mountToolbar } from "../src/views/toolbar.ts";
import { mountWhatIs } from "../src/views/whatis.ts";
import { makeServer } from "./helpers.ts";

const flush = () => new Promise<void>((resolve) => setImmediate(resolve));
const settle = async () => {
  for (let i = 0; i < 30; i++) await flush();
};

/** Parts that the dock layout does not show (CSS): the head of the bottom sheet, the drawer and phone controls, the layers. */
const NOT_IN_DOCK = ".panel-head, .is-drawer-only, .is-sheet-only, .is-overflow-menu, #screen, #menu, #commands-root, #matches-root";

/** The elements that show, as the dock layout draws them: not hidden, not inside a part of another layout. */
function shown(root: ParentNode, selector: string): HTMLElement[] {
  return [...root.querySelectorAll<HTMLElement>(selector)].filter((e) => !e.closest("[hidden]") && !e.closest(NOT_IN_DOCK));
}

/** The shown elements whose own text has the words (text nodes right inside, not of their children). */
function homesOf(words: RegExp): string[] {
  return shown(document.body, "*")
    .filter((e) => words.test([...e.childNodes].filter((n) => n.nodeType === 3).map((n) => n.textContent).join("")))
    .map(partOf);
}

/** The part of the page that holds an element: the first of these around it. */
const PARTS = ["rail", "path", "edition", "legend", "place", "list", "status", "review-root"];
function partOf(e: Element): string {
  for (let a: Element | null = e; a; a = a.parentElement) if (PARTS.includes(a.id)) return a.id;
  return e.closest("[id]")?.id ?? "?";
}

describe("one home for each fact", () => {
  let controller: Controller | null = null;
  beforeEach(() => vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] }));
  afterEach(() => {
    controller?.stop();
    vi.useRealTimers();
    document.body.replaceChildren();
  });

  async function page() {
    const { server, api } = makeServer({ delete: { answer: "confirm", confirmMs: 1000, removeMs: 1000 } });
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
    const mac = true;
    mountToolbar(
      { rescan: byId(body, "rescan"), commands: byId(body, "commands"), panel: byId(body, "panel-toggle"), more: byId(body, "more") },
      store,
      c,
      mac,
    );
    mountRail(byId(body, "rail"), store, c, () => {}, mac);
    mountLocator(byId(body, "path"), store, c);
    mountChildList({ title: byId(body, "list-title"), summary: byId(body, "list-summary"), list: byId(body, "list"), more: byId(body, "list-more") }, store, c, 200);
    mountPlace(byId(body, "place"), store, c, mac);
    mountWhatIs(byId(body, "whatis"), store, c);
    mountLegend(
      { mode: byId(body, "key-mode"), classes: byId(body, "key-classes"), signs: byId(body, "key-signs"), scale: byId(body, "key-scale"), band: byId(body, "legend"), names: byId(body, "names") },
      store,
      c,
    );
    mountFreeSpace(byId(body, "status-free"), store);
    mountStatusBar({ scan: byId(body, "status-scan"), map: byId(body, "status-map"), message: byId(body, "status-message"), bar: byId(body, "status"), sheet: byId(body, "sheet-status") }, store);
    mountEdition(byId(body, "edition"), store, c);
    mountSheetSwitch(byId(body, "sheet-switch"), store, c, mac);
    mountSetList(byId(body, "review-root"), store, c);
    c.resize(900, 700, 1);
    await c.start();
    server.finishScan();
    await c.poll();
    await settle();
    return { server, store, controller: c };
  }

  it("omits the forecast only while the current marks include hard links", async () => {
    const { store } = await page();
    const set = { scan_id: 1, revision: 1, places: 1, present: 1, allocated: 8192, files: 1, kept: 0, members: [] };
    const bar = byId(document.body, "status-free");
    store.update({ deleteSet: toSetView({ ...set, hard_links: true }) });
    expect(shown(bar, ".after-text")).toHaveLength(0);
    expect(bar.title).toContain("while another name points to it");
    store.update({ deleteSet: toSetView(set) });
    expect(shown(bar, ".after-text")).toHaveLength(1);
    expect(bar.title).not.toContain("hard links");
  });

  it("has each fact and button of the list in one place on sheet I, and nothing of the gone list", async () => {
    const t = await page();
    for (const item of t.store.get().children!.items.slice(1, 3)) await t.controller.set.toggle(item.id);
    await settle();
    t.controller.showSheet("disk");
    await settle();
    // A place of its own in the place block: its files and folders are its facts, not the counts of the tree.
    t.controller.select(t.store.get().children!.items[0]!.id);
    await settle();
    const state = t.store.get();
    expect(state.selectionInfo?.id).toBe(state.selection);
    expect(state.deleteSet!.present).toBeGreaterThan(0);
    const one = (words: RegExp, home: string) => {
      expect(homesOf(words), String(words)).toEqual([home]);
    };
    // The scan time: the edition line. Rescan: the top row (owner, 2026-12-13).
    one(/^Rescan$/, "rescan");
    one(/scanned /, "edition");
    // The disk capacity stays in the path row. The card owns the counts.
    expect(shown(document.body, ".disk-bar").map(partOf)).toEqual(["status"]);
    one(/^Free /, "status");
    one(/^after deleting/, "status");
    expect(homesOf(/^Can be freed/)).toEqual([]);
    // The size of the set: tab II.
    const setSize = formatFigure(state.deleteSet!.allocated);
    one(new RegExp(`^${setSize.replace(".", "\\.")}$`), "rail");
    // Only the age scale has swatches. Their accessible names carry the byte shares.
    expect(shown(document.body, "#key-classes button")).toHaveLength(0);
    t.controller.setColour("age");
    const swatches = shown(document.body, "#key-classes button");
    expect(swatches.length).toBeGreaterThan(0);
    expect(swatches.every((button) => partOf(button) === "legend")).toBe(true);
    expect(swatches.some((button) => button.getAttribute("aria-label")?.includes("%"))).toBe(true);
    t.controller.setColour("place");
    // Reveal and the theme switch.
    expect(shown(document.body, "button").filter((b) => /reveal/i.test(`${b.textContent} ${b.title}`)).map(partOf)).toEqual(["place"]);
    expect(shown(document.body, "button").filter((b) => /(night|day) theme/i.test(`${b.title} ${b.getAttribute("aria-label") ?? ""}`)).map(partOf)).toEqual(["rail"]);
    // Names and the colour mode: the legend band.
    expect(shown(document.body, "button").filter((b) => /names on the map/i.test(b.title)).map(partOf)).toEqual(["legend"]);
    // The gone list.
    expect(document.querySelector(".status-hint, .mix, .mix-bar, .place .disk, .key .head, #panel .key")).toBeNull();
    expect(homesOf(/Right-click a block|the set frees|What is this/)).toEqual([]);
    expect(shown(document.body, "#sheet-switch button").length).toBe(0);
    expect(document.body.textContent).not.toMatch(/Top-level folder|Selection\b/);
  });

  it("shows the size of the shown root on tab I, in the place block, in the path line and in the disk breakdown", async () => {
    const t = await page();
    const root = formatFigure(t.store.get().current!.allocated);
    const homes = homesOf(new RegExp(`^${root.replace(".", "\\.")}$`));
    expect(homes.sort()).toEqual(["path", "place", "rail", "status"]);
  });
});
