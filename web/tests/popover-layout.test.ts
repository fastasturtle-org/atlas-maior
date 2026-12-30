// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import { NO_RULES } from "../src/api/rules.ts";
import { Kind, type NodeInfo, type ScanStatus } from "../src/api/types.ts";
import type { Controller } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { mountWhatIs } from "../src/views/whatis.ts";

const rule = {
  id: "mine/renders",
  group: "mine",
  groupTitle: "My places",
  draft: false,
  title: "Old renders of the 3D scenes that I made for the presentation of the project",
  explain: "Rendered frames of old scenes.",
  source: "user" as const,
  file: "mine.toml",
};

function popover(): HTMLElement {
  const info: NodeInfo = {
    scanId: 1,
    id: 7,
    name: "include",
    path: "/Users/x/include",
    kind: Kind.Dir,
    allocated: 5e8,
    logical: 5e8,
    files: 12,
    dirs: 1,
    created: null,
    modified: null,
    deletable: true,
    protected: null,
    ancestors: [{ id: 0, name: "/Users/x" }],
    rules: { ...NO_RULES, state: "ready", rule },
  };
  const status = { rules: { revision: 1, state: "ready", errors: 0 } } as unknown as ScanStatus;
  const store = createStore<AppState>({ ...initialState("light"), status, current: info });
  const box = document.createElement("section");
  const setWhatIsOpen = (open: boolean) => store.update({ whatIsOpen: open });
  mountWhatIs(box, store, { setWhatIsOpen } as unknown as Controller);
  (box.querySelector(".whatis-more") as HTMLButtonElement).click();
  return box.querySelector(".whatis-popover") as HTMLElement;
}

describe("the What-is popover", () => {
  it("gives the title and the group parts of their own, so CSS can keep the group whole", () => {
    const pop = popover();
    const row = pop.querySelector(".whatis-popover-title")!;
    expect(row.querySelector(".whatis-popover-name")!.textContent!.trim()).toBe(rule.title);
    expect(row.querySelector(".whatis-group")!.textContent).toBe("My places");
  });
});
