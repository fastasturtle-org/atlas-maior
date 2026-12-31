// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { afterEach, describe, expect, it, vi } from "vitest";
import type { SetView } from "../src/api/set.ts";
import { Kind, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import { locatorModel, type LocatorModel } from "../src/model/locator.ts";
import { fitPath, LEADER_ACROSS, LEADER_CLEAR, LEADER_SHOULDER, placeCallouts, type CalloutPlace, type PathPiece, type PieceKind } from "../src/model/pathfit.ts";
import { TimeLeftTracker } from "../src/model/scanprogress.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { editionModel, editionMoment, mountEdition } from "../src/views/edition.ts";
import { mountLocator } from "../src/views/locator.ts";
import { mountStatusBar } from "../src/views/statusbar.ts";
import { mountToolbar } from "../src/views/toolbar.ts";
import { sampleLayout } from "./helpers.ts";
import { formatFigure } from "../src/format/format.ts";

const NOW = new Date(2026, 11, 11, 21, 30).getTime();
const AT_2054 = new Date(2026, 11, 11, 20, 54).getTime();

function node(partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id: 1,
    name: "dir",
    path: "/Users/x/dir",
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

function status(partial: Partial<ScanStatus> = {}): ScanStatus {
  return {
    state: "ready",
    rootPath: "/Users/x",
    scanId: 1,
    scanning: null,
    ready: { files: 4112, dirs: 1542, allocated: 142e9, logical: 140e9, errors: 3, elapsedMs: 42_000, finishedUnixMs: AT_2054 },
    error: null,
    volume: null,
    deleteEnabled: true,
    deleteState: "idle",
    set: null,
    setDeleteState: "idle",
    build: null,
    ...partial,
  };
}

const state = (patch: Partial<AppState> = {}): AppState => ({ ...initialState("light"), ...patch });

const root = node({ id: 0, name: "/Users/x", path: "/Users/x", ancestors: [], allocated: 9e9 });
const dir = node();
const file = node({ id: 3, kind: Kind.File, name: "a.mov", path: "/Users/x/dir/a.mov", allocated: 226e6, ancestors: [{ id: 0, name: "/Users/x" }, { id: 1, name: "dir" }] });
const layout = sampleLayout();
const onMap = (slot: number, id: number) => ({ id, slot, source: "map" as const, pointer: { x: 10, y: 10 } });

describe("path line source", () => {
  const selected = state({ current: root, layout, selection: 1, selectionInfo: dir });

  it("shows the item under the pointer, else the selection, else the shown folder", () => {
    const pointer = locatorModel({ ...selected, hover: onMap(3, 3), hoverInfo: file }) as LocatorModel;
    expect([pointer.mode, pointer.name.text]).toEqual(["hover", "a.mov"]);
    const selection = locatorModel(selected) as LocatorModel;
    expect([selection.mode, selection.name.text]).toEqual(["pinned", "dir"]);
    const folder = locatorModel(state({ current: root, layout })) as LocatorModel;
    expect([folder.mode, folder.name.text]).toEqual(["place", "x"]);
  });

  it("keeps the line it shows while the details of the next item load", () => {
    expect(locatorModel({ ...selected, hover: onMap(3, 3), hoverInfo: null })).toBe("pending");
  });

  it("shows the shown folder in the hover mode over the frame of the map", () => {
    const m = locatorModel({ ...selected, hover: onMap(0, 0), hoverInfo: null }) as LocatorModel;
    expect([m.mode, m.name.text]).toEqual(["hover", "x"]);
  });

  it("gives the date of the last change and the state in the delete set", () => {
    const noon = new Date(2026, 2, 14, 12).getTime() / 1000;
    const dated = locatorModel(state({ current: root, layout, hover: onMap(3, 3), hoverInfo: { ...file, modified: noon } })) as LocatorModel;
    expect(dated.date).toBe("changed 14 Mar 2026");
    const folder = locatorModel(state({ current: root, selection: 1, selectionInfo: { ...dir, modified: noon } })) as LocatorModel;
    expect(folder.date).toBe("last change inside 14 Mar 2026");
    expect((locatorModel(state({ current: root, selection: 1, selectionInfo: dir })) as LocatorModel).date).toBe("");

    const set = (members: SetView["members"]): SetView => ({ scanId: 1, revision: 1, places: 1, present: 1, allocated: 0, files: 0, kept: 0, members, warnings: [] });
    const member = (path: string, kept: string[] = [], allocated = 0) => ({
      entry: 1, path, id: 1, isDir: true, allocated, files: 0, keptAllocated: 0, changed: null,
      kept: kept.map((k) => ({ entry: 2, path: k, id: 3 })) as never,
    });
    const of = (s: SetView, info: NodeInfo) => (locatorModel(state({ current: root, selection: info.id, selectionInfo: info, deleteSet: s })) as LocatorModel).set;
    expect(of(set([member(dir.path)]), dir)).toEqual({ sign: "in", inside: false, words: "marked to delete" });
    expect(of(set([member(dir.path)]), file)).toEqual({ sign: "through", inside: false, words: "marked to delete with its folder" });
    expect(of(set([member(dir.path, [file.path])]), file)).toEqual({ sign: "kept", inside: false, words: "excluded" });
    expect(of(set([]), file)).toBeNull();
    expect(of(set([member(file.path, [], 226e6)]), dir)).toEqual({ sign: "none", inside: true, words: `1 item marked to delete inside, ${formatFigure(226e6)}` });
  });
});

describe("path line fit", () => {
  // 7 px a character, 6.5 when tight; a separator 10 px, 6 when tight; the leaf has a separator too.
  const measure = (text: string, _i: number, tight: boolean) => Array.from(text).length * (tight ? 6.5 : 7) + (tight ? 6 : 10);
  const ellipsis = (tight: boolean) => (tight ? 6.5 + 6 : 7 + 10);
  const HASH = "ab830356f1c2e4d7a9b08e1f5c3d6a2b7e4f90c1d8a3b5e6f7c2d4e1a9b0945507c";
  const pieces = (spec: string): PathPiece[] =>
    spec.split("/").map((t) => {
      const [text, k] = t.split(":") as [string, string | undefined];
      const kinds: Record<string, PieceKind> = { f: "fixed", n: "named", s: "selected" };
      return { text, kind: kinds[k ?? ""] ?? "generic" };
    });
  // /Users/demo/work/intellij-community/.git/lfs/objects/ab/83/<hash>
  const repo = pieces("Users:f/demo:f/work/intellij-community:n/.git:n/lfs/objects/ab/83:f");
  const fit = (available: number, segments = repo, leaf = HASH) => fitPath({ segments, leaf, fixed: 100, available, measure, ellipsis });
  // A run of hidden folders shows one "…".
  const shown = (f: ReturnType<typeof fit>) => `${f.segments.map((t) => t ?? "…").filter((t, i, all) => t !== "…" || all[i - 1] !== "…").join("/")}/${f.leaf}`;

  const CUT = "ab830356…0945507c";
  it.each([
    [2000, false, "Users/demo/work/intellij-community/.git/lfs/objects/ab/83/" + HASH],
    [600, true, "Users/demo/work/intellij-community/.git/lfs/objects/ab/83/" + CUT],
    [580, true, "Users/demo/work/intellij-community/.git/…/objects/ab/83/" + CUT],
    [560, true, "Users/demo/work/intellij-community/.git/…/ab/83/" + CUT],
    [520, true, "Users/demo/…/intellij-community/.git/…/ab/83/" + CUT],
    [500, true, "Users/demo/…/intellij-community/.git/…/83/" + CUT],
  ])("at %i px: tight %s, %s", (available, tight, text) => {
    const f = fit(available);
    expect(f.tight).toBe(tight);
    expect(shown(f)).toBe(text);
  });

  it("keeps the name, size and selected folder on a narrow phone", () => {
    const f = fitPath({
      segments: pieces("Users:f/demo:f/Library:n/Caches:n/JetBrains:n/monorepo-bazelisk-2027:s/objects:f"),
      leaf: "cas-20.bin", fixed: 70, available: 300, compact: true, measure, ellipsis,
    });
    expect(f.fits).toBe(true);
    expect(f.segments[5]).toMatch(/^mon.*2027$/);
    expect(f.leaf).toBe("cas-20.bin");
  });

  it("uses full names with space to spare and shortens the crowded line", () => {
    const long = "AbstractTransactionalRepositoryIntegrationTestWithEmbeddedDatabaseAndMockedClockAndMore.java";
    const f = fit(2000, pieces("Users:f/demo:f/very-long-monorepo-checkout-name-2026:n/src/main"), long);
    expect(f.tight).toBe(false);
    expect(f.segments[2]).toBe("very-long-monorepo-checkout-name-2026");
    // There is enough room for both full names.
    expect(f.leaf).toBe(long);
    const narrow = fit(1000, pieces("Users:f/demo:f/very-long-monorepo-checkout-name-2026:n/src/main"), long);
    // 40 % of 900 px: 360 px, 50 characters with the separator.
    expect(narrow.leaf).toBe("AbstractTransactionalRepositoryIntegratio…ore.java");
    expect(Array.from(narrow.leaf).length).toBe(50);
    expect(narrow.tight).toBe(false);
  });

  it("cuts the name of the item further, in the middle, only when nothing else is left to hide", () => {
    const f = fit(420, repo, "a-long-report-of-the-second-quarter-2026.pdf");
    expect(f.segments.filter((t) => t === null).length).toBe(4);
    expect(f.leaf).toBe("a-long-r…2026.pdf");
    expect(f.fits).toBe(false);
  });

  it("never hides a folder that a rule names, the selected folder, the first folders or the folder of the item", () => {
    const f = fit(10);
    expect(f.fits).toBe(false);
    expect(f.segments).toEqual(["Users", "demo", null, "intellij-community", ".git", null, null, null, "83"]);
    const selected = fit(10, pieces("Users:f/demo:f/projects/node_modules:s/typescript/lib:f"), "lib.es2015.d.ts");
    expect(selected.segments).toEqual(["Users", "demo", null, "node_modules", null, "lib"]);
  });
});

describe("callouts of the path line", () => {
  // The leader with its shoulder and the room to the title: 16.5 px from the anchor.
  const LEAD = LEADER_ACROSS + LEADER_SHOULDER + LEADER_CLEAR;
  const c = (left: number, right: number, w: number) => ({ left, right, w });
  const sides = (p: CalloutPlace[]) => p.map((x) => `${x.tier}${x.shown ? "" : " rule only"}`);

  it("puts the leader on the middle of the rule and the title after the shoulder", () => {
    expect(placeCallouts([c(100, 160, 80)], 1000, 10)).toEqual([{ tier: "below", anchor: 130, x: 130 + LEAD, shown: true, covers: [] }]);
  });

  it("puts the first title under the path, the second over it, by turns in the order of the path", () => {
    // dirtree / target: two rule folders next to each other.
    expect(sides(placeCallouts([c(0, 50, 80), c(60, 100, 120)], 1000, 10))).toEqual(["below", "above"]);
    // Far apart, the second still goes over the path: its side comes only from its place among the rule folders.
    expect(sides(placeCallouts([c(0, 50, 80), c(600, 640, 80)], 1000, 10))).toEqual(["below", "above"]);
    expect(sides(placeCallouts([c(0, 50, 80), c(300, 340, 80), c(600, 640, 80)], 1000, 10))).toEqual(["below", "above", "below"]);
  });

  it("keeps the side of every title while the set of rule folders is the same, whatever the widths", () => {
    const set = (k: number) => [c(0, 50 * k, 80), c(60 * k, 100 * k, 120), c(110 * k, 140 * k, 60)];
    const tiers = (k: number) => placeCallouts(set(k), 1000, 10).map((p) => p.tier);
    expect(tiers(0.5)).toEqual(tiers(1));
    expect(tiers(3)).toEqual(tiers(1));
  });

  it("never moves or hides a title when only the folders after it change", () => {
    const a = placeCallouts([c(0, 50, 80), c(60, 100, 120)], 1000, 10);
    const b = placeCallouts([c(0, 50, 80), c(60, 100, 120), c(105, 130, 60), c(400, 460, 90)], 1000, 10);
    expect(b.slice(0, 2)).toEqual(a);
  });

  it("keeps only the rule of a folder whose title has no room on its side; titles never meet", () => {
    // gotools / go / build: the title of build would meet the title of gotools under the path.
    const p = placeCallouts([c(0, 50, 80), c(60, 80, 200), c(90, 130, 70)], 1000, 10);
    expect(sides(p)).toEqual(["below", "above", "below rule only"]);
    // A title that would run past the end of the line keeps only its rule too.
    expect(placeCallouts([c(950, 990, 60)], 1000, 10)[0]!.shown).toBe(false);
  });

  it("lists the shown titles that a title with no room hides while it shows on pointer", () => {
    const p = placeCallouts([c(0, 50, 80), c(60, 80, 200), c(90, 130, 70), c(140, 160, 60)], 1000, 10);
    expect(sides(p)).toEqual(["below", "above", "below rule only", "above rule only"]);
    expect(p[2]!.covers).toEqual([0]);
    expect(p[3]!.covers).toEqual([1]);
    expect(p[0]!.covers).toEqual([]);
    // Only the titles of its own side: one over the path is never hidden for a title under it.
    expect(p[2]!.covers).not.toContain(1);
  });
});

describe("page title", () => {
  it("is Atlas Maior before the first folder, then the shown folder and Atlas Maior", () => {
    expect(readFileSync(join(__dirname, "../index.html"), "utf8")).toContain("<title>Atlas Maior</title>");
    const store = createStore(state({ current: null }));
    const nav = document.createElement("nav");
    document.body.append(nav);
    mountLocator(nav, store, { navigateTo: async () => undefined } as never);
    expect(document.title).toBe("Atlas Maior");
    store.update({ current: dir, layout });
    expect(document.title).toBe("dir · Atlas Maior");
    nav.remove();
  });
});

describe("path line view", () => {
  it("draws the path, the name and the size in one line of fixed slots, with no state icon", () => {
    const store = createStore(state({ current: root, layout }));
    const nav = document.createElement("nav");
    document.body.append(nav);
    mountLocator(nav, store, { navigateTo: async () => undefined } as never);
    const line = nav.querySelector<HTMLElement>(".locator")!;
    const slots = () => [...line.children].map((c) => c.className.split(" ")[0]);
    const before = slots();
    expect(before).toEqual(["loc-set", "loc-path", "loc-name", "loc-size", "loc-callouts"]);
    expect(line.querySelector<HTMLElement>(".loc-set")!.hidden).toBe(true);
    expect(line.querySelector("svg")).toBeNull();
    store.update({ hover: onMap(3, 3), hoverInfo: file });
    expect(line.dataset.mode).toBe("hover");
    expect(slots()).toEqual(before);
    store.update({ selection: 1, selectionInfo: dir });
    expect(line.dataset.mode).toBe("hover");
    nav.remove();
  });
});

describe("hover details in the path line", () => {
  afterEach(() => {
    vi.useRealTimers();
    document.body.replaceChildren();
  });

  function mount(patch: Partial<AppState> = {}) {
    vi.useFakeTimers();
    const store = createStore(state({ current: root, layout, ...patch }));
    const nav = document.createElement("nav");
    document.body.append(nav);
    mountLocator(nav, store, {} as never);
    const line = nav.querySelector<HTMLElement>(".locator")!;
    const fields = () => [
      line.dataset.mode,
      line.querySelector(".loc-name-text")!.textContent,
      line.querySelector(".loc-size")!.textContent,
    ];
    return { store, fields, line };
  }

  it.each(["map", "list"] as const)("changes the name and size together when %s details arrive", (source) => {
    const { store, fields, line } = mount();
    const hover = (id: number) => source === "map" ? onMap(id, id) : { source, id, row: true, slot: -1, pointer: null };
    expect(fields()).toEqual(["place", "x", formatFigure(root.allocated)]);
    store.update({ hover: hover(dir.id) });
    expect(fields()).toEqual(["place", "x", formatFigure(root.allocated)]);
    store.update({ hoverInfo: dir });
    const first = ["hover", dir.name, formatFigure(dir.allocated)];
    expect(fields()).toEqual(first);
    // A reply for the previous row cannot put that item's bytes beside the new name.
    store.update({ hover: hover(file.id), hoverInfo: null });
    vi.advanceTimersByTime(500);
    expect(fields()).toEqual(first);
    store.update({ hoverInfo: dir });
    expect(fields()).toEqual(first);
    store.update({ hoverInfo: file });
    expect(fields()).toEqual(["hover", file.name, formatFigure(file.allocated)]);
    expect(line.title).toBe(file.path);
    expect(document.querySelector("#tooltip, .tooltip")).toBeNull();
  });

  it("keeps the previous name across a short gap and restores the selection after 80 ms", () => {
    const { store, fields } = mount({ selection: dir.id, selectionInfo: dir });
    const hovered = { hover: onMap(3, 3), hoverInfo: file };
    const away = { hover: null, hoverInfo: null };
    store.update(hovered);
    store.update(away);
    vi.advanceTimersByTime(40);
    store.update(hovered);
    vi.advanceTimersByTime(100);
    expect(fields()).toEqual(["hover", file.name, formatFigure(file.allocated)]);
    store.update(away);
    vi.advanceTimersByTime(79);
    expect(fields()[0]).toBe("hover");
    vi.advanceTimersByTime(1);
    expect(fields()).toEqual(["pinned", dir.name, formatFigure(dir.allocated)]);
  });

  it("does not keep a stale label after navigation during the grace period", () => {
    const { store, fields } = mount();
    store.update({ hover: onMap(3, 3), hoverInfo: file });
    store.update({ hover: null, hoverInfo: null });
    store.update({ current: dir });
    expect(fields()).toEqual(["place", dir.name, formatFigure(dir.allocated)]);
    vi.advanceTimersByTime(100);
    expect(fields()[1]).toBe(dir.name);
  });

  it("names a group by its parent and the area on the map, never the parent's size", () => {
    const { store, fields, line } = mount();
    store.update({ hover: onMap(5, -1), hoverInfo: dir });
    expect(fields()).toEqual(["hover", "small items", "5.1% of map"]);
    expect(line.querySelector(".loc-name-text")!.hasAttribute("data-id")).toBe(false);
    expect(line.title).toBe(dir.path);
  });

  it.each([
    "pack-d4f4b42701401676a37890f76b2a8e11bb37792a.pack",
    "a-very-long-name-that-has-no-spaces-at-all-0123456789abcdef.pack",
  ])("keeps the complete name and size for %s", (name) => {
    const { store, fields, line } = mount();
    const path = dir.path + "/" + name;
    store.update({ hover: onMap(3, 3), hoverInfo: { ...file, name, path, allocated: 4096 } });
    expect(fields()).toEqual(["hover", name, "4.10\u2009KB"]);
    expect(line.title).toBe(path);
    expect(line.querySelector<HTMLElement>(".loc-name-text")!.dataset.full).toBe(name);
  });
});

describe("edition line", () => {
  it("names the day of the scan", () => {
    expect(editionMoment(AT_2054, NOW)).toBe("today 20:54");
    expect(editionMoment(new Date(2026, 11, 10, 9, 5).getTime(), NOW)).toBe("yesterday 09:05");
    expect(editionMoment(new Date(2026, 10, 3, 9, 5).getTime(), NOW)).toBe("3 Nov 09:05");
    expect(editionMoment(new Date(2025, 10, 3, 9, 5).getTime(), NOW)).toBe("3 Nov 2025 09:05");
  });

  it("gives sheet I the scan time and no Rescan (it is in the top row)", () => {
    expect(editionModel(state({ status: status() }), NOW)).toEqual({ number: "I", text: "scanned today 20:54", run: "", failed: false, hint: "", action: null });
  });

  it("reports the CLI reader result without a speed claim or a reader action", () => {
    const ready = status().ready!;
    const used = status({ ready: { ...ready, reader: "mft", fallback: null } });
    expect(editionModel(state({ status: used }), NOW)).toMatchObject({
      run: "file table", failed: false, action: null, hint: expect.stringContaining("Rescan uses the regular scan"),
    });
    const normal = status({ ready: { ...ready, reader: "walk", fallback: "declined" } });
    expect(editionModel(state({ status: normal }), NOW)).toMatchObject({
      run: "regular scan", failed: false, action: null, hint: expect.stringContaining("declined"),
    });
    const missing = status({ ready: { ...ready, reader: "walk", fallback: "reader_missing" } });
    expect(editionModel(state({ status: missing }), NOW)?.hint).toContain("maior-ntfs.exe");
    const limited = status({ ready: { ...ready, reader: "walk", fallback: "memory_limit" } });
    expect(editionModel(state({ status: limited }), NOW)?.hint).toContain("memory");
    const unknown = status({ ready: { ...ready, reader: "walk", fallback: "/private/path" } });
    expect(editionModel(state({ status: unknown }), NOW)?.hint).toBe("The requested reader was unavailable.");
    for (const fallback of ["declined", "unsupported_volume", "same_account_required", "reader_missing"]) {
      const result = status({ ready: { ...ready, reader: "walk", fallback } });
      expect(editionModel(state({ status: result }), NOW)?.hint).not.toMatch(/fast scan/i);
    }
  });

  it("keeps the old time during a new scan, with its progress, the time left and Stop", () => {
    const scanning = { files: 1000, dirs: 400, allocated: 5e9, elapsedMs: 10_000, expected: { items: 3500, source: "last_scan" as const } };
    const s = status({ state: "scanning", scanning });
    const m = editionModel(state({ status: s, timeLeft: new TimeLeftTracker().observe(s) }), NOW)!;
    expect(m.text).toBe("scanned today 20:54");
    expect(m.run).toMatch(/^new scan 40\u2009% · about \d:\d\d left$/);
    expect(m.action).toBe("stop");
    const rough = editionModel(state({ status: status({ state: "scanning", scanning: { ...scanning, expected: null } }) }), NOW)!;
    expect(rough.run).toBe("new scan 1,000 files");
  });

  it("says that a scan failed or was stopped, with no Rescan", () => {
    const failed = editionModel(state({ status: status({ state: "failed", error: "disk gone" }) }), NOW)!;
    expect(failed).toMatchObject({ run: "scan failed", failed: true, hint: "Scan failed: disk gone", action: null });
    expect(editionModel(state({ status: status({ cancelled: true }) }), NOW)!.run).toBe("scan stopped");
  });

  it("gives sheet II the scan of the set and no Rescan", () => {
    expect(editionModel(state({ status: status(), sheet: "set" }), NOW)).toMatchObject({ number: "II", text: "scanned today 20:54", action: null });
  });

  it("is not there before the first tree", () => {
    expect(editionModel(state({ status: status({ state: "scanning", ready: null }) }), NOW)).toBeNull();
    expect(editionModel(state({ status: null }), NOW)).toBeNull();
  });
});

describe("one home of Rescan and of the scan time", () => {
  const html = readFileSync(join(__dirname, "../index.html"), "utf8");
  const body = html.slice(html.indexOf("<body>") + 6, html.indexOf("</body>"));

  it("keeps scan controls at the top and the path at the bottom", () => {
    document.body.innerHTML = body;
    const page = document.body;
    const get = <T extends HTMLElement>(id: string) => page.querySelector<T>(`#${id}`)!;
    const store = createStore(state({ phase: "ready", status: status({ ready: { ...status().ready!, finishedUnixMs: Date.now() } }), current: root }));
    let parents = 0;
    const opened: (string | number)[] = [];
    const controller = { goToParent: () => parents++, navigateTo: (id: number) => opened.push(id), showSheet: (s: string) => opened.push(s) } as never;
    mountToolbar({ root: get("scan-root"), review: get("review-marks"), up: get("up"), rescan: get("rescan"), commands: get("commands"), panel: get("panel-toggle"), more: get("more") }, store, controller, true);
    mountLocator(get("path"), store, controller);
    mountEdition(get("edition"), store, controller);
    mountStatusBar({ scan: get("status-scan"), map: get("status-map"), message: get("status-message"), bar: get("status"), sheet: get("sheet-status") }, store);

    const topbar = page.querySelector(".topbar")!;
    expect([...topbar.querySelectorAll(".actions > button")].map((b) => b.id)).toEqual(["rescan", "commands", "panel-toggle", "more"]);
    const up = get<HTMLButtonElement>("up");
    expect(up.hidden).toBe(true);
    store.update({ current: node() });
    expect(up.hidden).toBe(false);
    expect(up.title).toContain("x");
    const path = get<HTMLButtonElement>("scan-root");
    const review = get<HTMLButtonElement>("review-marks");
    expect(path.querySelector("bdi")!.textContent).toBe("/Users/x");
    expect(review.hidden).toBe(true);
    store.update({ selection: file.id, selectionInfo: file, deleteSet: { places: 2, present: 2, members: [], allocated: 93e9 } as unknown as SetView });
    expect(path.querySelector("bdi")!.textContent).toBe("/Users/x");
    expect(review.hidden).toBe(false);
    path.click();
    review.click();
    expect(opened).toEqual([0, "set"]);
    store.update({ selection: null, selectionInfo: null, deleteSet: null });
    up.click();
    expect(parents).toBe(1);
    store.update({ current: root });
    expect(up.hidden).toBe(true);
    expect(page.querySelector("#status #path")).toBe(get("path"));
    expect(topbar.querySelector("#edition")).toBe(get("edition"));
    expect(get("panel-toggle").classList.contains("is-drawer-only")).toBe(true);
    expect(get("more").classList.contains("is-overflow-menu")).toBe(true);
    expect(get("commands").querySelector(".find-label")!.textContent).toBe("Find");
    expect(get("rescan").textContent).toBe("Rescan");
    expect(get("rescan").title).toBe("Rescan (⇧R)");
    for (const gone of ["reveal", "labels"]) expect(page.querySelector(`#${gone}`)).toBeNull();
    expect(topbar.querySelector('[data-icon="locate"]')).toBeNull();

    const withText = (pattern: RegExp) =>
      [...page.querySelectorAll<HTMLElement>("*")].filter((e) => e.childElementCount === 0 && pattern.test(e.textContent ?? "") && !e.closest("[hidden]"));
    expect(withText(/^Rescan$/).map((e) => e.className)).toEqual(["find-label"]);
    // The head of the bottom sheet shows only on a phone, which has no edition line.
    expect(withText(/\b\d\d:\d\d\b/).filter((e) => !e.closest("#sheet-status")).map((e) => e.className)).toEqual(["edition-text"]);
    expect(get("status").textContent).not.toMatch(/scanned|Rescan/);
    document.body.innerHTML = "";
  });
});
