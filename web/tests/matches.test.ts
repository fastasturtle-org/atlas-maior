// @vitest-environment happy-dom
import { afterEach, describe, expect, it, vi } from "vitest";
import type { Controller } from "../src/app/controller.ts";
import type { RuleInfo, RulePlace, RulesView } from "../src/api/rules.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountMatches } from "../src/views/matches.ts";

const rule: RuleInfo = {
  id: "local/objects", title: "Compiled objects", group: "local", groupTitle: "Project files",
  explain: "Object files for local builds.", draft: false, source: "user", file: "local.toml",
};
const view: RulesView = {
  scanId: 7, revision: 3, current: true, state: "ready", matchMs: 1,
  folder: { id: 2, path: "C:/work" }, errors: [], settingsError: null,
  groups: [{
    id: "local", title: "Project files", description: "", builtin: false, draft: false,
    file: "local.toml", replacesBuiltin: false, places: 2,
    rules: [{ id: rule.id, title: rule.title, explain: rule.explain, places: 2, allocated: 100e6, off: false }],
  }],
};
const item: RulePlace = {
  id: 42, path: "C:/work/demo/out", name: "out", isDir: true, files: 14, allocated: 98e6, rule,
};

function mount(patch: Partial<RulesView> = {}) {
  document.body.innerHTML = '<button id="open">Open</button><div id="matches-root" hidden></div>';
  const opener = document.getElementById("open")!;
  opener.focus();
  const root = document.getElementById("matches-root")!;
  const store = createStore<AppState>({ ...initialState("light"), rules: { ...view, ...patch } });
  const actions = {
    closeMatches: () => store.update({ matchesOpen: false }),
    goTo: vi.fn(), more: vi.fn(), setOff: vi.fn(), reload: vi.fn(),
  };
  mountMatches(root, store, { rules: actions } as unknown as Controller);
  store.update({ matchesOpen: true, matchSections: [{ group: "local", items: [item], total: 2, loading: false }] });
  const button = (selector: string) => root.querySelector<HTMLButtonElement>(selector)!;
  return { root, store, actions, opener, button };
}

afterEach(() => {
  document.querySelector<HTMLElement>(".review-close")?.click();
  document.body.replaceChildren();
});

describe("recognized items", () => {
  it("leaves Escape to the page and dismisses only a click outside the dialog", () => {
    const { button, root, opener } = mount();
    const key = vi.fn();
    document.body.addEventListener("keydown", key, { once: true });
    button(".review-close").dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
    expect(key).toHaveBeenCalledOnce();
    root.querySelector<HTMLElement>(".review-title")!.click();
    expect(root.hidden).toBe(false);
    root.click();
    expect(root.hidden).toBe(true);
    expect(document.activeElement).toBe(opener);
  });

  it("uses the current scope, measured size and a real path with a semantic caption", () => {
    const { button, root, actions } = mount();
    expect(root.querySelector(".match-scope")?.textContent).toBe("C:\\work");
    expect(root.querySelector(".match-path")?.textContent).toBe("demo\\out\\");
    expect(root.querySelector(".match-reason")?.textContent).toBe(rule.title);
    expect(root.querySelector(".match-size")?.textContent).toBe("98.0\u2009MB");
    expect(button(".match-go").title).toBe("C:\\work\\demo\\out");
    button(".match-go").click();
    expect(actions.goTo).toHaveBeenCalledWith(item);
    expect(root.querySelector(".set-sign, .delete-now, code, select")).toBeNull();
    expect(root.textContent).not.toMatch(/delete|safe|restore|free space|suggest|cleanup/i);
  });

  it("keeps the name of the recognized folder visible without repeating its scope", () => {
    const { button, root, store } = mount({ folder: { id: 2, path: "C:/work/demo/out" } });
    expect(root.querySelector(".match-scope")?.textContent).toBe("C:\\work\\demo\\out");
    expect(root.querySelector(".match-path")?.textContent).toBe("out\\");
    expect(button(".match-go").title).toBe("C:\\work\\demo\\out");
    store.update({ matchSections: [{ group: "local", items: [{ ...item, path: "C:/" }], total: 1, loading: false }] });
    expect(root.querySelector(".match-path")?.textContent).toBe("C:\\");
  });

  it("uses the scanning host's separators for Unix names", () => {
    const { root, store } = mount({ folder: { id: 2, path: "/var" } });
    store.update({ matchSections: [{ group: "local", items: [{ ...item, path: "/var/cache/out" }], total: 1, loading: false }] });
    expect(root.querySelector(".match-scope")?.textContent).toBe("/var");
    expect(root.querySelector(".match-path")?.textContent).toBe("cache/out/");
  });

  it("requests only the next page of the selected group", () => {
    const { button, actions, store, root } = mount();
    button(".match-more").click();
    expect(actions.more).toHaveBeenCalledWith("local");
    store.update({ matchSections: [{ group: "local", items: [item, { ...item, id: 55, path: "C:/work/app/out" }], total: 2, loading: false }] });
    expect(root.querySelectorAll(".match-go")).toHaveLength(2);
    expect(root.querySelector(".match-more")).toBeNull();
  });

  it.each([true, false])("moves focus to the next page only while Show more still has it (%s)", (stay) => {
    const { button, store } = mount();
    const section = store.get().matchSections[0]!;
    button(".match-more").focus();
    button(".match-more").click();
    store.update({ matchSections: [{ ...section, loading: true }] });
    expect(document.activeElement).toBe(button(".match-more"));
    if (!stay) button(".review-close").focus();
    store.update({ matchSections: [{ ...section, items: [item, { ...item, id: 76 }] }] });
    expect(document.activeElement).toBe(button(stay ? '[data-key="item-76"]' : ".review-close"));
  });

  it("keeps a switch reachable as results change and restores focus on close", () => {
    const { root, store, actions, button, opener } = mount();
    button(".review-actions [aria-pressed]").click();
    const check = () => root.querySelector<HTMLInputElement>("input")!;
    expect(check().checked).toBe(true);
    check().focus();
    check().click();
    expect(actions.setOff).toHaveBeenCalledWith(rule.id, true);
    store.update({ rules: { ...view, revision: 4, groups: [{ ...view.groups[0]!, places: 0,
      rules: [{ ...view.groups[0]!.rules[0]!, off: true, places: 0 }] }] } });
    expect(check().checked).toBe(false);
    expect(document.activeElement).toBe(check());
    button(".review-close").click();
    expect(root.hidden).toBe(true);
    expect(document.activeElement).toBe(opener);
  });

  it("keeps inactive groups in settings and escapes invalid user data", () => {
    const { root, button } = mount({
      errors: [{ key: "path", line: 6, column: 8, file: "mine.toml", message: "<img src=broken>\u202e" }],
      groups: [{ ...view.groups[0]!, places: 0, rules: [{ ...view.groups[0]!.rules[0]!, off: true, places: 0 }] }],
    });
    expect(root.textContent).toContain("No recognized items");
    expect(root.querySelector("img")).toBeNull();
    expect(root.textContent).not.toContain("\u202e");
    button(".review-actions [aria-pressed]").click();
    expect(root.querySelector<HTMLInputElement>("input")?.checked).toBe(false);
    expect(root.textContent).toContain("Object files for local builds.");
  });
});
