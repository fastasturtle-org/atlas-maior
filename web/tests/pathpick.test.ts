// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { Kind, type NodeInfo } from "../src/api/types.ts";
import { keepsChain, locatorModel, locatorSubject, type LocatorModel, type LocatorSubject } from "../src/model/locator.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountLocator } from "../src/views/locator.ts";
import { formatFigure } from "../src/format/format.ts";

function node(partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id: 0,
    name: "/Users/x",
    path: "/Users/x",
    kind: Kind.Dir,
    allocated: 9_000_000,
    logical: 9_000_000,
    files: 10,
    dirs: 3,
    created: null,
    modified: null,
    deletable: false,
    protected: null,
    ancestors: [],
    ...partial,
  };
}

const root = node();
const dev = node({ id: 1, name: "dev", path: "/Users/x/dev", ancestors: [{ id: 0, name: "/Users/x" }] });
const app = node({ id: 2, name: "app", path: "/Users/x/dev/app", ancestors: [...dev.ancestors, { id: 1, name: "dev" }] });
const file = node({ id: 3, name: "a.bin", kind: Kind.File, path: "/Users/x/dev/app/a.bin", ancestors: [...app.ancestors, { id: 2, name: "app" }] });

function state(patch: Partial<AppState> = {}): AppState {
  return { ...initialState("light"), phase: "ready", current: root, ...patch };
}

describe("what a click on the path line does", () => {
  it("selects a node in the shown folder and opens a folder above it", () => {
    const m = locatorModel(state({ current: dev, selection: 3, selectionInfo: file })) as LocatorModel;
    expect(m.segments.map((s) => [s.text, s.act])).toEqual([
      ["Users", null],
      ["x", "go"],
      ["dev", "select"],
      ["app", "select"],
    ]);
    expect(m.name).toMatchObject({ text: "a.bin", act: "select", selected: true });
    // With nothing selected the shown folder has no click.
    const place = locatorModel(state({ current: dev })) as LocatorModel;
    expect(place.name.act).toBeNull();
    // Sheet II shows the scan root: every folder but the shown one opens, as before.
    const set = locatorModel(state({ current: dev, sheet: "set", selection: 3, selectionInfo: file })) as LocatorModel;
    expect(set.segments.map((s) => s.act)).toEqual([null, "go", null, "go"]);
  });

  it("keeps the chain of an item while the new subject lies on it", () => {
    const shown = locatorSubject(state({ selection: 3, selectionInfo: file })) as LocatorSubject;
    const next = (patch: Partial<AppState>) => locatorSubject(state(patch)) as LocatorSubject;
    // The pointer left the map, a folder of the line was selected, the selection was cleared.
    expect(keepsChain(state(), shown, next({ selection: 2, selectionInfo: app }))).toBe(true);
    expect(keepsChain(state(), shown, next({}))).toBe(true);
    // A selection elsewhere, the shown folder alone, a new tree: the line shows the new subject.
    const other = node({ id: 9, name: "b", path: "/Users/x/b", ancestors: [{ id: 0, name: "/Users/x" }] });
    expect(keepsChain(state(), shown, next({ selection: 9, selectionInfo: other }))).toBe(false);
    expect(keepsChain(state(), next({}), next({ selection: 1, selectionInfo: dev }))).toBe(false);
    expect(keepsChain(state({ current: { ...root, scanId: 2 } }), shown, next({}))).toBe(false);
  });
});

describe("the path line under the pointer", () => {
  function mount(patch: Partial<AppState>, sizes?: Parameters<typeof mountLocator>[3]) {
    const store = createStore(state(patch));
    const calls: string[] = [];
    const nav = document.createElement("nav");
    document.body.replaceChildren(nav);
    mountLocator(nav, store, {
      select: (id: number | null) => {
        calls.push(`select ${id}`);
        store.update({ selection: id, selectionInfo: id === null ? null : [dev, app, file].find((n) => n.id === id)! });
      },
      navigateTo: async (id: number) => void calls.push(`open ${id}`),
      hoverList: (id: number) => void calls.push(`outline ${id}`),
      clearHover: () => void calls.push("clear"),
    } as never, sizes);
    const button = (text: string) => [...nav.querySelectorAll<HTMLElement>("button")].find((b) => b.textContent === text)!;
    return { store, calls, button, nav };
  }

  it("one click selects, a double click or Enter enters; a folder above opens on one click", () => {
    const { calls, button } = mount({ current: dev, selection: 3, selectionInfo: file });
    expect(button("app").title).toBe("Click to select, double click to open");
    expect(button("app").classList.contains("is-pick")).toBe(true);
    button("app").click();
    button("app").dispatchEvent(new MouseEvent("dblclick", { bubbles: true }));
    button("app").dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true }));
    button("x").click();
    // The shown folder selects nothing: its place is the place of the block.
    button("dev").click();
    expect(calls).toEqual(["select 2", "open 2", "open 2", "open 0", "select null"]);
  });

  it("outlines a folder of the line on the map while the pointer is on it", () => {
    const { calls, button } = mount({ current: dev, selection: 3, selectionInfo: file });
    button("app").dispatchEvent(new PointerEvent("pointerover", { bubbles: true }));
    button("x").dispatchEvent(new PointerEvent("pointerover", { bubbles: true }));
    expect(calls).toEqual(["outline 2"]);
  });
});

describe("the size of a level of the path line", () => {
  it("shows on pointer and on focus, under the name, and moves no name", () => {
    const store = createStore(state({ current: dev, selection: 3, selectionInfo: file }));
    const nav = document.createElement("nav");
    document.body.replaceChildren(nav);
    mountLocator(nav, store, { hoverList: () => undefined, clearHover: () => undefined } as never, {
      size: (_s, id) => (id + 1) * 1_000_000,
      onChange: () => undefined,
    });
    const level = (text: string) => [...nav.querySelectorAll<HTMLElement>("[data-level]")].find((b) => b.textContent === text)!;
    const shown = () => nav.querySelector(".loc-level-size, .loc-callout-size")?.textContent ?? null;
    const path = nav.querySelector(".loc-path")!.innerHTML;
    expect(shown()).toBeNull();
    level("app").dispatchEvent(new PointerEvent("pointerover", { bubbles: true }));
    expect(shown()).toBe(formatFigure(3_000_000));
    expect(nav.querySelector(".loc-path")!.innerHTML).toBe(path);
    // A level above the shown folder has its size too.
    level("x").dispatchEvent(new PointerEvent("pointerover", { bubbles: true }));
    expect(shown()).toBe(formatFigure(1_000_000));
    nav.dispatchEvent(new PointerEvent("pointerleave"));
    expect(shown()).toBeNull();
    level("app").dispatchEvent(new FocusEvent("focusin", { bubbles: true }));
    expect(shown()).toBe(formatFigure(3_000_000));
    level("app").dispatchEvent(new FocusEvent("focusout", { bubbles: true }));
    expect(shown()).toBeNull();
    // The item: its size is already after it in the line.
    level("a.bin").dispatchEvent(new PointerEvent("pointerover", { bubbles: true }));
    expect(shown()).toBeNull();
    expect(nav.querySelector(".loc-path")!.innerHTML).toBe(path);
  });
});

describe("the look of the names that a click selects", () => {
  const css = readFileSync("src/styles/skin.css", "utf8").replace(/\/\*[\s\S]*?\*\//g, "");
  const rules = [...css.matchAll(/([^{}]+)\{([^{}]*)\}/g)].map((m) => ({ selector: m[1]!.trim(), body: m[2]! }));

  it("has no underline at rest, only on hover and keyboard focus", () => {
    const rest = rules.filter((r) => r.selector.split(",").some((s) => s.includes("is-pick") && !/:hover|:focus-visible/.test(s)));
    expect(rest.length).toBeGreaterThan(0);
    for (const r of rest) expect(r.body, r.selector).not.toMatch(/text-decoration[a-z-]*\s*:|dotted/);
    const lit = rules.find((r) => r.selector.includes(".loc-seg.is-pick:focus-visible"));
    expect(lit?.body).toContain("text-decoration-color: var(--c-text)");
  });

  it("takes the full ink while the pointer is on the line", () => {
    const line = rules.find((r) => r.selector === ".locator:hover .loc-seg.is-pick");
    expect(line?.body).toContain("color: var(--c-text)");
  });

  it("marks the selected level in the selection red, medium weight, with no underline", () => {
    const sel = rules.filter((r) => r.selector.split(",").some((x) => /\.is-selected\b/.test(x) && /\.loc-(seg|name-text)\b/.test(x)));
    expect(sel.length).toBeGreaterThan(0);
    // No line of its own: at most a transparent one, over the underline that a link takes under the pointer.
    for (const r of sel) expect(r.body.replace("text-decoration-color: transparent;", ""), r.selector).not.toMatch(/text-decoration/);
    const mark = sel.find((r) => r.selector.includes(".locator .loc-seg.is-selected"));
    expect(mark?.body).toContain("color: var(--c-accent)");
    expect(mark?.body).toContain("font-weight: var(--fw-medium)");
    expect(mark?.body).toContain("text-decoration-color: transparent");
    // The full ink of the names under the pointer does not take the red away.
    expect(mark?.selector).toContain(".locator:hover .loc-seg.is-pick.is-selected");
  });

  it("gives a name with a rule no underline of its own on pointer and focus", () => {
    const named = rules.find((r) => r.selector.includes(".loc-seg.is-named.is-link:hover"));
    expect(named?.selector).toContain(".loc-seg.is-named.is-pick:focus-visible");
    expect(named?.body).toContain("text-decoration-color: transparent");
  });

  it("has no red underline under the name of the side panel", () => {
    expect(rules.filter((r) => r.selector.includes("place-name")).map((r) => r.body).join("")).not.toMatch(/text-decoration|--c-accent/);
  });
});
