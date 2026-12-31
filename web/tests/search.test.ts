import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { searchBody, searchWords } from "../mock/search.ts";
import type { MockNode } from "../mock/tree.ts";
import { itemPath, toSearchPage, type SearchItem, type SearchPage } from "../src/api/search.ts";
import { ApiError } from "../src/api/errors.ts";
import { Kind } from "../src/api/types.ts";
import { Controller, DEFAULT_TIMING, type HashHistory } from "../src/app/controller.ts";
import { countLetters, normalQuery, SEARCH_OFF, SearchSession, type SearchView } from "../src/app/search.ts";
import { nameParts, pathLabels, searchSection, shownFolder } from "../src/model/search.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { makeServer } from "./helpers.ts";

const flush = () => new Promise<void>((resolve) => setImmediate(resolve));

function item(partial: Partial<SearchItem> = {}): SearchItem {
  return {
    id: 5,
    name: "Report.pdf",
    kind: Kind.File,
    parentId: 2,
    parentPath: "/Users/x/docs",
    allocated: 2_500_000,
    modified: null,
    ...partial,
  };
}

function page(items: SearchItem[], total = items.length, scanId = 1): SearchPage {
  return { scanId, total, truncated: total > items.length, items };
}

/** A fetch whose answers the test hands out one by one, in any order. */
function pendingFetch() {
  const calls: { query: string; signal: AbortSignal; resolve: (p: SearchPage) => void; reject: (e: unknown) => void }[] = [];
  const fetch = (query: string, signal: AbortSignal) =>
    new Promise<SearchPage>((resolve, reject) => {
      calls.push({ query, signal, resolve, reject });
      signal.addEventListener("abort", () => reject(new DOMException("aborted", "AbortError")));
    });
  return { calls, fetch };
}

function session() {
  const { calls, fetch } = pendingFetch();
  const views: SearchView[] = [];
  const errors: unknown[] = [];
  const s = new SearchSession(fetch, (v) => views.push(v), (e) => errors.push(e));
  return { s, calls, views, errors, last: () => views.at(-1) ?? SEARCH_OFF };
}

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout"] });
});

afterEach(() => {
  vi.useRealTimers();
});

describe("search session", () => {
  it("asks once after a pause in typing", async () => {
    const t = session();
    t.s.setQuery("re");
    vi.advanceTimersByTime(60);
    t.s.setQuery("rep");
    vi.advanceTimersByTime(119);
    expect(t.calls).toHaveLength(0);
    vi.advanceTimersByTime(1);
    expect(t.calls.map((c) => c.query)).toEqual(["rep"]);
    t.calls[0]!.resolve(page([item()]));
    await flush();
    expect(t.last()).toMatchObject({ phase: "done", query: "rep", scanId: 1, total: 1 });
  });

  it("asks nothing for fewer than 2 characters, and spaces do not count", () => {
    const t = session();
    for (const q of ["", "a", "  a ", "é"]) t.s.setQuery(q);
    vi.advanceTimersByTime(1000);
    expect(t.calls).toHaveLength(0);
    expect(t.last().phase).toBe("off");
    t.s.setQuery(" ab ");
    t.s.setQuery("ab");
    vi.advanceTimersByTime(120);
    expect(t.calls.map((c) => c.query)).toEqual(["ab"]);
    expect(normalQuery("  a   b ")).toBe("a b");
  });

  it("counts letters as the server does: composed, and a combining mark is no letter", () => {
    expect(countLetters("e\u0301")).toBe(1);
    expect(countLetters("\u00e9")).toBe(1);
    expect(countLetters("e\u0301e")).toBe(2);
    expect(countLetters("ab")).toBe(2);
    const t = session();
    t.s.setQuery("e\u0301");
    vi.advanceTimersByTime(1000);
    expect(t.calls).toHaveLength(0);
    t.s.setQuery("e\u0301e");
    vi.advanceTimersByTime(120);
    expect(t.calls).toHaveLength(1);
  });

  it("aborts the older request and never shows its answer after a newer one", async () => {
    const t = session();
    t.s.setQuery("ab");
    vi.advanceTimersByTime(120);
    t.s.setQuery("abc");
    expect(t.calls[0]!.signal.aborted).toBe(true);
    vi.advanceTimersByTime(120);
    t.calls[1]!.resolve(page([item({ id: 2, name: "abc" })]));
    await flush();
    t.calls[0]!.resolve(page([item({ id: 1, name: "ab" })]));
    await flush();
    expect(t.last()).toMatchObject({ phase: "done", query: "abc" });
    expect(t.last().items.map((i) => i.name)).toEqual(["abc"]);
    expect(t.errors).toEqual([]);
  });

  it("drops a late answer even when the request was not aborted in time", async () => {
    const answers: ((p: SearchPage) => void)[] = [];
    const views: SearchView[] = [];
    const s = new SearchSession(
      (_q) => new Promise<SearchPage>((resolve) => answers.push(resolve)),
      (v) => views.push(v),
    );
    s.setQuery("ab");
    vi.advanceTimersByTime(120);
    s.setQuery("abc");
    vi.advanceTimersByTime(120);
    answers[1]!(page([item({ name: "abc" })]));
    await flush();
    answers[0]!(page([item({ name: "ab" })]));
    await flush();
    expect(views.at(-1)?.query).toBe("abc");
    expect(views.at(-1)?.items[0]?.name).toBe("abc");
  });

  it("keeps the old rows while it waits, and says Searching only after 200 ms", async () => {
    const t = session();
    t.s.setQuery("ab");
    vi.advanceTimersByTime(120);
    t.calls[0]!.resolve(page([item()]));
    await flush();
    t.s.setQuery("abc");
    expect(t.last()).toMatchObject({ phase: "waiting", query: "ab" });
    expect(t.last().items).toHaveLength(1);
    vi.advanceTimersByTime(120 + 199);
    expect(t.last().phase).toBe("waiting");
    vi.advanceTimersByTime(1);
    expect(t.last()).toMatchObject({ phase: "slow", query: "abc", items: [] });
    t.calls[1]!.resolve(page([]));
    await flush();
    expect(t.last()).toMatchObject({ phase: "done", query: "abc", items: [] });
  });

  it("shows no Searching row for a fast answer", async () => {
    const t = session();
    t.s.setQuery("abc");
    vi.advanceTimersByTime(120 + 50);
    t.calls[0]!.resolve(page([item()]));
    await flush();
    vi.advanceTimersByTime(1000);
    expect(t.views.map((v) => v.phase)).not.toContain("slow");
  });

  it("reports a failure and stops on reset", async () => {
    const t = session();
    t.s.setQuery("abc");
    vi.advanceTimersByTime(120);
    t.calls[0]!.reject(new Error("down"));
    await flush();
    expect(t.last().phase).toBe("failed");
    expect(t.errors).toHaveLength(1);
    t.s.setQuery("abcd");
    vi.advanceTimersByTime(120);
    t.s.reset();
    expect(t.calls[1]!.signal.aborted).toBe(true);
    expect(t.last()).toBe(SEARCH_OFF);
    vi.advanceTimersByTime(1000);
    expect(t.calls).toHaveLength(2);
  });
});

describe("search rows", () => {
  it("marks every place where a word matches, in any ASCII case", () => {
    expect(nameParts("Report-2026.pdf", "rep 2026")).toEqual([
      { text: "Rep", match: true },
      { text: "ort-", match: false },
      { text: "2026", match: true },
      { text: ".pdf", match: false },
    ]);
    expect(nameParts("aXa", "a")).toEqual([
      { text: "a", match: true },
      { text: "X", match: false },
      { text: "a", match: true },
    ]);
    expect(nameParts("abcd", "abc bcd")).toEqual([{ text: "abcd", match: true }]);
    expect(nameParts("Été", "été")).toEqual([{ text: "Été", match: true }]);
  });

  it("marks Cyrillic, Greek and accented letters in any case, composed or not", () => {
    expect(nameParts("Привет мир", "ПРИ мИР")).toEqual([
      { text: "При", match: true },
      { text: "вет ", match: false },
      { text: "мир", match: true },
    ]);
    expect(nameParts("\u0418\u0306 x", "\u0439")).toEqual([
      { text: "\u0418\u0306", match: true },
      { text: " x", match: false },
    ]);
    expect(nameParts("\u0419x", "\u0438\u0306")).toEqual([
      { text: "\u0419", match: true },
      { text: "x", match: false },
    ]);
    expect(nameParts("cafe\u0301 cafe", "CAFÉ")).toEqual([
      { text: "cafe\u0301", match: true },
      { text: " cafe", match: false },
    ]);
    expect(nameParts("café cafe", "cafe")).toEqual([
      { text: "café ", match: false },
      { text: "cafe", match: true },
    ]);
    expect(nameParts("ΟΔΥΣΣΕΑΣ", "οδυσσεας")).toEqual([{ text: "ΟΔΥΣΣΕΑΣ", match: true }]);
    expect(nameParts("a😀b", "b")).toEqual([
      { text: "a😀", match: false },
      { text: "b", match: true },
    ]);
  });

  it("cuts a long path at its start and keeps the folders nearest to the item", () => {
    const elidePath = (path: string, max: number) => pathLabels([{ name: "x", folder: path }], (t) => t.length <= max)[0]!.text;
    expect(elidePath("/Users/x/work/a/b/c/d/e/f", 24)).toBe("…/x/work/a/b/c/d/e/f");
    expect(elidePath("/Users/x/work/a/b/c/d/e/f", 12)).toBe("…/b/c/d/e/f");
    expect(elidePath("/Users/x/work/a/b/c/d/e/f", 5)).toBe("…/e/f");
    expect(elidePath("/Users/x/work/a/b/c/d/e/f", 4)).toBe("…/f");
    expect(elidePath("/Users/x/work/a/b/c/d/e/f", 100)).toBe("/Users/x/work/a/b/c/d/e/f");
    expect(elidePath("/Users/x", 3)).toBe("…/x");
    expect(elidePath("/Users/x", 8)).toBe("/Users/x");
    expect(elidePath("/a/b", 40)).toBe("/a/b");
    expect(elidePath("/", 1)).toBe("/");
    expect(elidePath(".", 1)).toBe(".");
    expect(elidePath("src/main/kotlin", 11)).toBe("…/kotlin");
    expect(elidePath("src/main/kotlin", 14)).toBe("…/main/kotlin");
    for (let max = 3; max < 60; max++) {
      const text = elidePath("/Users/x/work/projects/library/src/main/kotlin", max);
      expect(text.length <= max || text === "…/kotlin").toBe(true);
      expect(text.endsWith("/kotlin")).toBe(true);
    }
  });

  it("shows a folder relative to the scan root, else absolute", () => {
    expect(shownFolder("/Users/x/work/a/b", "/Users/x/work")).toBe("a/b");
    expect(shownFolder("/Users/x/work", "/Users/x/work")).toBe(".");
    expect(shownFolder("/Users/x/work/", "/Users/x/work/")).toBe(".");
    expect(shownFolder("/Users/x/work2/a", "/Users/x/work")).toBe("/Users/x/work2/a");
    expect(shownFolder("/Users/x", "/Users/x/work")).toBe("/Users/x");
    expect(shownFolder("/a/b", "/")).toBe("a/b");
    expect(shownFolder("/", "/")).toBe(".");
    expect(shownFolder("/a/b", null)).toBe("/a/b");
  });

  describe("pathLabels", () => {
    const fit = (chars: number) => (text: string) => text.length <= chars;
    const label = (rows: { name: string; folder: string }[], chars: number) => pathLabels(rows, fit(chars));

    it("cuts every path to the room", () => {
      expect(label([{ name: "a", folder: "x/y/z/w" }], 6)).toEqual([{ text: "…/z/w", wrap: false }]);
      expect(label([{ name: "a", folder: "x/y" }], 8)).toEqual([{ text: "x/y", wrap: false }]);
      expect(label([{ name: "a", folder: "." }], 8)).toEqual([{ text: ".", wrap: false }]);
      expect(label([{ name: "a", folder: "/" }], 8)).toEqual([{ text: "/", wrap: false }]);
      expect(label([{ name: "a", folder: "x/longlonglong" }], 8)).toEqual([{ text: "…/longlonglong", wrap: true }]);
    });

    it("lengthens rows with the same name and the same cut text until they differ", () => {
      const rows = ["a/b/libtess", "c/b/libtess", "a/d/libtess", "libtess"].map((folder) => ({ name: "libtess", folder }));
      expect(label(rows, 11).map((l) => l.text)).toEqual(["a/b/libtess", "c/b/libtess", "a/d/libtess", "libtess"]);
      expect(label(rows, 8)).toEqual([
        { text: "a/b/libtess", wrap: true },
        { text: "c/b/libtess", wrap: true },
        { text: "…/d/libtess", wrap: true },
        { text: "libtess", wrap: false },
      ]);
    });

    it("leaves different names alone, and equal names with equal folders", () => {
      const rows = [
        { name: "a", folder: "xx/y/z" },
        { name: "b", folder: "pp/y/z" },
        { name: "c", folder: "xx/y/z" },
      ];
      expect(label(rows, 5).map((l) => l.text)).toEqual(["…/y/z", "…/y/z", "…/y/z"]);
      const same = [
        { name: "a", folder: "xx/y/z" },
        { name: "a", folder: "xx/y/z" },
      ];
      expect(label(same, 5).map((l) => l.text)).toEqual(["…/y/z", "…/y/z"]);
    });

    it("never gives equal texts to equal names with different folders", () => {
      let seed = 7;
      const next = (n: number) => {
        seed = (seed * 1103515245 + 12345) % 2147483648;
        return seed % n;
      };
      const parts = ["a", "b", "c", "lib", "src"];
      for (let round = 0; round < 300; round++) {
        const rows = Array.from({ length: 2 + next(8) }, () => {
          const folder = Array.from({ length: 1 + next(5) }, () => parts[next(parts.length)]!).join("/");
          return { name: next(2) ? "x" : "y", folder: next(4) === 0 ? `/${folder}` : next(5) === 0 ? "." : folder };
        });
        const chars = 2 + next(14);
        const labels = label(rows, chars);
        for (let i = 0; i < rows.length; i++) {
          for (let j = i + 1; j < rows.length; j++) {
            if (rows[i]!.name === rows[j]!.name && rows[i]!.folder !== rows[j]!.folder) {
              expect(labels[i]!.text, JSON.stringify({ rows, chars })).not.toBe(labels[j]!.text);
            }
          }
        }
      }
    });
  });

  it("gives rows, a quiet line for more, and lines for slow and empty answers", () => {
    const items = Array.from({ length: 60 }, (_, i) => item({ id: i, allocated: 1000 - i }));
    const done: SearchView = { phase: "done", query: "rep", scanId: 3, items, total: 1234 };
    const section = searchSection(done);
    expect(section.rows).toHaveLength(50);
    expect(section.rows[0]).toMatchObject({ key: "found:3:0", path: "/Users/x/docs", size: "1.00\u2009KB" });
    expect(section.more).toBe("and 1,184 more");
    expect(searchSection({ ...done, items: items.slice(0, 3), total: 3 }).more).toBeNull();
    expect(searchSection({ ...SEARCH_OFF, phase: "slow", query: "rep" }).note).toBe("Searching…");
    expect(searchSection({ ...SEARCH_OFF, phase: "done", query: "zz" }).note).toBe("Nothing found");
    expect(searchSection({ ...SEARCH_OFF, phase: "failed" })).toEqual({ rows: [], note: null, more: null });
    expect(searchSection(SEARCH_OFF).rows).toEqual([]);
  });

  it("reads the wire answer and joins the path of an item", () => {
    const p = toSearchPage({
      scan_id: 4,
      total: 9,
      truncated: true,
      items: [{ id: 1, name: "a", kind: 1, parent_id: 0, parent_path: "/", allocated: 5 }],
    });
    expect(p).toEqual({
      scanId: 4,
      total: 9,
      truncated: true,
      items: [{ id: 1, name: "a", kind: 1, parentId: 0, parentPath: "/", allocated: 5, modified: null }],
    });
    expect(itemPath(p.items[0]!)).toBe("/a");
    expect(itemPath(item())).toBe("/Users/x/docs/Report.pdf");
  });
});

describe("mock search", () => {
  it("splits, folds and orders as the server", () => {
    expect(searchWords("  Ab  cD ")).toEqual(["ab", "cd"]);
    expect(searchWords(" a ")).toBeNull();
    expect(searchWords("x".repeat(257))).toBeNull();
    const t = makeServer();
    t.server.finishScan();
    const tree = t.server.currentTree!;
    const body = searchBody(1, tree.root, ["src"], 5) as { total: number; items: { name: string; allocated: number }[] };
    expect(body.total).toBeGreaterThan(0);
    const exact = body.items.filter((i) => i.name.toLowerCase() === "src");
    expect(body.items.slice(0, exact.length)).toEqual(exact);
  });
});

function history(): HashHistory {
  let hash = "";
  return { hash: () => hash, push: (h) => (hash = h), replace: (h) => (hash = h) };
}

async function ready(options: Parameters<typeof makeServer>[0] = {}) {
  const { server, api } = makeServer(options);
  const store = createStore(initialState("light"));
  const controller = new Controller(api, store, history(), DEFAULT_TIMING);
  controller.resize(800, 600, 1);
  await controller.start();
  server.finishScan();
  await controller.poll();
  return { server, api, store, controller, tree: () => server.currentTree! };
}

function deepFile(root: MockNode): MockNode {
  const dir = [...root.children].find((d) => d.kind === Kind.Dir && d.children.some((c) => c.kind === Kind.Dir && c.children.some((f) => f.kind === Kind.File)))!;
  const sub = dir.children.find((c) => c.kind === Kind.Dir && c.children.some((f) => f.kind === Kind.File))!;
  return sub.children.find((f) => f.kind === Kind.File)!;
}

describe("going to a search result", () => {
  let stops: (() => void)[] = [];
  afterEach(() => {
    for (const stop of stops) stop();
    stops = [];
  });

  it("says no connection, not the raw browser text, when the call does not reach the server", async () => {
    const t = await ready();
    stops.push(() => t.controller.stop());
    vi.spyOn(t.api, "search").mockRejectedValueOnce(new TypeError("Failed to fetch"));
    await expect(t.controller.searchNames("ab", new AbortController().signal)).rejects.toThrow();
    expect(t.store.get().notice).toBe("No connection to the server.");
  });

  it("searches the whole scan through the controller", async () => {
    const t = await ready();
    stops.push(() => t.controller.stop());
    const file = deepFile(t.tree().root);
    const found = await t.controller.searchNames(file.name, new AbortController().signal);
    expect(found.scanId).toBe(1);
    expect(found.items.map((i) => i.id)).toContain(file.id);
  });

  it("shows nothing for a refused query (400): no toast, the error goes on to the session", async () => {
    const t = await ready();
    stops.push(() => t.controller.stop());
    vi.spyOn(t.api, "search").mockRejectedValueOnce(new ApiError(400, "bad_parameter", "'q' must have 2 characters to 256 bytes"));
    await expect(t.controller.searchNames("ab", new AbortController().signal)).rejects.toBeInstanceOf(ApiError);
    expect(t.store.get().notice).toBeNull();
  });

  it("opens a folder as the map", async () => {
    const t = await ready();
    stops.push(() => t.controller.stop());
    const folder = deepFile(t.tree().root).parent!;
    const found = (await t.api.search(folder.name, 50)).items.find((i) => i.id === folder.id)!;
    await t.controller.goToFound(found, 1);
    expect(t.store.get().current?.id).toBe(folder.id);
    expect(t.store.get().selection).toBeNull();
  });

  it("opens the folder of a file and selects the file", async () => {
    const t = await ready();
    stops.push(() => t.controller.stop());
    const file = deepFile(t.tree().root);
    const found = (await t.api.search(file.name, 200)).items.find((i) => i.id === file.id)!;
    await t.controller.goToFound(found, 1);
    await flush();
    const s = t.store.get();
    expect(s.current?.id).toBe(file.parent!.id);
    expect(s.selection).toBe(file.id);
    expect(s.selectionInfo?.id).toBe(file.id);
  });

  it("never applies a delayed search choice to a different navigation", async () => {
    const t = await ready();
    stops.push(() => t.controller.stop());
    const file = deepFile(t.tree().root);
    const found = (await t.api.search(file.name, 200)).items.find((i) => i.id === file.id)!;
    const info = await t.api.node(file.id);
    let release!: () => void;
    const gate = new Promise<void>((ready) => { release = ready; });
    vi.spyOn(t.api, "node").mockImplementationOnce(async () => { await gate; return info; });
    const opening = t.controller.goToFound(found, 1);
    await flush();
    const other = t.tree().root.children.find((n) => n.kind === Kind.Dir && n.id !== file.parent!.id)!;
    await t.controller.navigateTo(other.id);
    release();
    await opening;
    expect(t.store.get().current?.id).toBe(other.id);
    expect(t.store.get().selection).toBeNull();
  });

  it("finds a result of an older tree again by its path", async () => {
    const t = await ready();
    stops.push(() => t.controller.stop());
    const file = deepFile(t.tree().root);
    const found = (await t.api.search(file.name, 200)).items.find((i) => i.id === file.id)!;
    await t.controller.rescan();
    t.server.finishScan();
    await t.controller.poll();
    expect(t.api.scanId).toBe(2);
    await t.controller.goToFound(found, 1);
    await flush();
    const now = t.tree().byPath.get(file.path)!;
    expect(now.id).not.toBe(file.id);
    expect(t.store.get().selection).toBe(now.id);
  });

  it("says the item is gone when a rescan removed it, and changes nothing else", async () => {
    const probe = makeServer();
    probe.server.finishScan();
    const file = deepFile(probe.server.currentTree!.root);
    const t = await ready({ omitInScan: { 2: [file.parent!.path] } });
    stops.push(() => t.controller.stop());
    const found = (await t.api.search(file.name, 200)).items.find((i) => i.name === file.name && i.parentPath === file.parent!.path)!;
    await t.controller.rescan();
    t.server.finishScan();
    await t.controller.poll();
    const before = t.store.get().current;
    await t.controller.goToFound(found, 1);
    expect(t.store.get().notice).toBe("That item is not in the last scan any more.");
    expect(t.store.get().current).toBe(before);
    expect(t.store.get().selection).toBeNull();
  });
});
