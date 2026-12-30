// @vitest-environment happy-dom
import { describe, expect, it, vi } from "vitest";
import { NO_RULES, toNodeRules, type NodeRules } from "../src/api/rules.ts";
import { Kind, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import { belowRoot, whatIsModel } from "../src/model/rules.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { bindKeys } from "../src/views/keys.ts";
import { mountWhatIs } from "../src/views/whatis.ts";

function node(partial: Partial<NodeInfo> = {}): NodeInfo {
  return {
    scanId: 1,
    id: 7,
    name: "node_modules",
    path: "/Users/x/app/node_modules",
    kind: Kind.Dir,
    allocated: 500_000_000,
    logical: 400_000_000,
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

const nmRule = {
  id: "developer-tools/node-modules",
  group: "developer-tools",
  groupTitle: "Developer tools",
  draft: false,
  title: "Packages of a Node project",
  explain: "Packages installed for this project.",
};

function withRules(rules: Partial<NodeRules>): NodeInfo {
  return node({ rules: { ...NO_RULES, state: "ready", ...rules } });
}

describe("recognition", () => {
  it("explains the item without a category, advice or command", () => {
    const model = whatIsModel(withRules({ rule: nmRule }));
    expect(model).toEqual({ kind: "rule", title: nmRule.title, ruleId: nmRule.id, explain: nmRule.explain, group: nmRule.groupTitle, draft: false, source: "" });
  });
  it("uses the nearest recognized ancestor for context", () => {
    const info = withRules({ inside: { id: 5, title: "Git checkout", rule: "tools/git" } });
    expect(whatIsModel(info)).toMatchObject({ kind: "inside", title: "Inside Git checkout", explain: "" });
  });
  it("retains a real disk name when the ancestor rule is untitled", () => {
    const info = withRules({ inside: { id: 5, title: "App caches", rule: "tools/cache", untitled: true } });
    info.ancestors.push({ id: 5, name: "Editor" });
    expect(whatIsModel(info).title).toBe("Inside Editor");
  });
  it("leaves unrecognized files and pending matches distinct", () => {
    expect(whatIsModel(node()).kind).toBe("off");
    expect(whatIsModel(withRules({})).kind).toBe("none");
    expect(whatIsModel(withRules({ state: "matching" })).kind).toBe("waiting");
    expect(toNodeRules({})).toEqual(NO_RULES);
  });
  it("shows paths relative to the actual folder on both platforms", () => {
    expect(belowRoot("/Users/x/doc", "/Users/x")).toBe("doc");
    expect(belowRoot("C:/dev/project", "C:/")).toBe("dev/project");
    expect(belowRoot("/var/foo", "/var/f")).toBe("/var/foo");
    expect(belowRoot("/var", "/var")).toBe("/var");
  });
});

describe("the block 'What is this'", () => {
  const mount = (state: Partial<AppState>) => {
    const store = createStore({ ...initialState("light"), ...state });
    const box = document.createElement("section");
    const controller = {
      setWhatIsOpen: (open: boolean) => store.update({ whatIsOpen: open }),
      select: vi.fn((id: number | null) => store.update({ selection: id })),
      setPanelOpen: vi.fn((open: boolean) => store.update({ panelOpen: open })),
      setCommandsOpen: vi.fn((open: boolean) => store.update({ commandsOpen: open })),
    } as unknown as Controller;
    mountWhatIs(box, store, controller);
    return { box, store, controller };
  };
  const status = { rules: { revision: 1, state: "ready", errors: 0 } } as unknown as ScanStatus;

  it("keeps the name, description and origin in the details panel", () => {
    const t = mount({ status, current: withRules({ rule: { ...nmRule, file: "build.toml", source: "user" } }) });
    expect(t.box.querySelector(".whatis-name")!.textContent).toBe(nmRule.title);
    expect(t.box.querySelector(".whatis-explain")!.textContent).toBe(nmRule.explain);
    t.box.querySelector<HTMLButtonElement>(".whatis-more")!.click();
    expect(t.box.querySelector(".whatis-source")!.textContent).toBe("build.toml");
    expect(t.box.querySelector("select,code,.level-swatch,.whatis-suggest")).toBeNull();
    expect(t.box.querySelector(".whatis-popover")!.textContent).not.toMatch(/delete|remove|restore|safe/i);
    t.box.querySelector<HTMLButtonElement>(".whatis-close")!.click();
    expect(t.store.get().whatIsOpen).toBe(false);
  });

  it("keeps the same slots when there is no match and closes stale details", () => {
    const t = mount({ status, current: withRules({ rule: nmRule }) });
    t.box.querySelector<HTMLButtonElement>(".whatis-more")!.click();
    const before = t.box.querySelector(".whatis-line");
    t.store.update({ current: withRules({}) });
    expect(t.box.querySelector(".whatis-line")).toBe(before);
    expect(t.box.classList.contains("is-blank")).toBe(true);
    expect(t.store.get().whatIsOpen).toBe(false);
  });

  it("one Esc closes only the popover, and the key goes back to more", () => {
    const place = node({ id: 9, rules: { ...NO_RULES, state: "ready", rule: nmRule } });
    const t = mount({ status, current: place, selection: 9, selectionInfo: place, panelOpen: true, shell: "drawer" });
    document.body.replaceChildren(t.box);
    const target = new EventTarget() as Window;
    bindKeys(target, t.store, t.controller, () => {}, false);
    const esc = () => target.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" }));
    const more = t.box.querySelector(".whatis-more") as HTMLButtonElement;
    const popover = t.box.querySelector(".whatis-popover") as HTMLElement;
    more.click();
    expect(popover.hidden).toBe(false);
    (popover.querySelector("button") as HTMLButtonElement).focus();
    esc();
    expect(popover.hidden).toBe(true);
    expect(t.store.get().selection).toBe(9);
    expect(t.store.get().panelOpen).toBe(true);
    expect(document.activeElement).toBe(more);
    esc();
    expect(t.store.get().panelOpen).toBe(false);
    expect(t.store.get().selection).toBe(9);
    more.click();
    t.store.update({ commandsOpen: true });
    esc();
    expect(t.store.get().commandsOpen).toBe(false);
    expect(popover.hidden).toBe(false);
    esc();
    expect(popover.hidden).toBe(true);
  });

  it("is hidden on a server without rules", () => {
    const { box } = mount({ status: { rules: null } as unknown as ScanStatus, current: node() });
    expect(box.hidden).toBe(true);
  });

});
