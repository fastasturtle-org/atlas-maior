// @vitest-environment happy-dom
import { describe, expect, it } from "vitest";
import type { Controller } from "../src/app/controller.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { createStore, type Store } from "../src/state/store.ts";
import { dragWidth, edgeKeyWidth, mountShell, panelWidthLimits, sheetStops } from "../src/views/shell.ts";

const LIMITS = panelWidthLimits(1400);

describe("dragWidth", () => {
  it("follows the pointer by the move from the grab point", () => {
    // Grabbed at x=1000 with a width of 340: a move of 30 px to the left is 30 px wider.
    expect(dragWidth(340, 1000, 970, LIMITS)).toBe(370);
    expect(dragWidth(340, 1000, 1020, LIMITS)).toBe(320);
  });
  it("does not jump at the grab: no move, no change", () => {
    expect(dragWidth(340, 1013, 1013, LIMITS)).toBe(340);
  });
  it("stays inside the limits", () => {
    expect(dragWidth(340, 1000, 0, LIMITS)).toBe(LIMITS.max);
    expect(dragWidth(340, 1000, 2000, LIMITS)).toBe(LIMITS.min);
  });
});

function makeStorage() {
  const map = new Map<string, string>();
  return { getItem: (k: string) => map.get(k) ?? null, setItem: (k: string, v: string) => void map.set(k, v), map };
}

interface Rig {
  store: Store<AppState>;
  app: HTMLElement;
  body: HTMLElement;
  panel: HTMLElement;
  edge: HTMLElement;
  storage: ReturnType<typeof makeStorage>;
  list: HTMLElement;
  opener: HTMLButtonElement;
}

function mountRig(width: number, storage = makeStorage()): Rig {
  window.innerWidth = width;
  window.innerHeight = 900;
  document.body.innerHTML = `
    <div id="app"><button id="opener" type="button">open</button>
      <main id="body">
        <section id="map"></section>
        <div id="edge" role="separator" tabindex="0"></div>
        <aside id="panel"><div id="grabber" tabindex="0"></div><div id="head"></div>
          <button id="close" type="button">x</button>
          <section class="set-sheet"><button type="button" id="delete">Delete</button></section>
          <div class="panel-body"><ol id="list" role="listbox" tabindex="0"></ol></div></aside>
      </main>
    </div>`;
  const q = (id: string) => document.getElementById(id)!;
  const store = createStore<AppState>(initialState("light", "auto"));
  const controller = {
    setShell: (shell: AppState["shell"], panelOpen: boolean) => store.update({ shell, panelOpen }),
    setPanelOpen: (panelOpen: boolean) => store.update({ panelOpen }),
  } as unknown as Controller;
  mountShell(
    { app: q("app"), body: q("body"), panel: q("panel"), edge: q("edge"), grabber: q("grabber"), sheetHead: q("head") },
    store,
    controller,
    storage,
  );
  return { store, app: q("app"), body: q("body"), panel: q("panel"), edge: q("edge"), storage, list: q("list"), opener: q("opener") as HTMLButtonElement };
}

function pointer(type: string, clientX: number): PointerEvent {
  return new PointerEvent(type, { clientX, pointerId: 1, bubbles: true });
}

describe("panel edge", () => {
  it("drags without a jump at the grab", () => {
    const rig = mountRig(1400);
    rig.edge.setPointerCapture = () => undefined;
    expect(rig.store.get().shell).toBe("dock");
    const start = Number.parseFloat(rig.app.style.getPropertyValue("--panel-w"));
    // The grab point is anywhere on the 28 px edge: only the move counts.
    rig.edge.dispatchEvent(pointer("pointerdown", 1000));
    expect(rig.app.style.getPropertyValue("--panel-w")).toBe(`${start}px`);
    rig.edge.dispatchEvent(pointer("pointermove", 980));
    expect(rig.app.style.getPropertyValue("--panel-w")).toBe(`${start + 20}px`);
    rig.edge.dispatchEvent(pointer("pointerup", 980));
    expect(rig.storage.map.get("maior.panel.width")).toBe(String(start + 20));
  });

  it("sets and keeps the values of the separator", () => {
    const rig = mountRig(1400);
    const limits = panelWidthLimits(1400);
    const now = () => Number(rig.edge.getAttribute("aria-valuenow"));
    expect(rig.edge.getAttribute("aria-valuemin")).toBe(String(limits.min));
    expect(rig.edge.getAttribute("aria-valuemax")).toBe(String(limits.max));
    expect(now()).toBe(Number.parseFloat(rig.app.style.getPropertyValue("--panel-w")));
    rig.edge.dispatchEvent(new KeyboardEvent("keydown", { key: "ArrowLeft", bubbles: true }));
    expect(now()).toBe(Number.parseFloat(rig.app.style.getPropertyValue("--panel-w")));
    rig.edge.dispatchEvent(new KeyboardEvent("keydown", { key: "End", bubbles: true }));
    expect(now()).toBe(limits.max);
    rig.edge.dispatchEvent(new KeyboardEvent("keydown", { key: "Home", bubbles: true }));
    expect(now()).toBe(limits.min);
  });
});

describe("delete off", () => {
  it("marks the page, so that sheet II keeps the column of sheet I", () => {
    const rig = mountRig(1400);
    rig.store.update({ status: { deleteEnabled: false } as AppState["status"] });
    expect(rig.app.dataset.delete).toBe("off");
    rig.store.update({ status: { deleteEnabled: true } as AppState["status"] });
    expect(rig.app.dataset.delete).toBe("on");
  });
});

describe("edgeKeyWidth", () => {
  it("steps with the arrows and in bigger steps with the page keys", () => {
    expect(edgeKeyWidth("ArrowLeft", 300, LIMITS)).toBe(316);
    expect(edgeKeyWidth("ArrowRight", 300, LIMITS)).toBe(284);
    expect(edgeKeyWidth("PageUp", 300, LIMITS)).toBe(364);
    expect(edgeKeyWidth("PageDown", 340, LIMITS)).toBe(LIMITS.min);
  });
  it("goes to the limits with Home and End", () => {
    expect(edgeKeyWidth("Home", 340, LIMITS)).toBe(LIMITS.min);
    expect(edgeKeyWidth("End", 340, LIMITS)).toBe(LIMITS.max);
  });
  it("stays inside the limits and ignores other keys", () => {
    expect(edgeKeyWidth("PageUp", LIMITS.max - 4, LIMITS)).toBe(LIMITS.max);
    expect(edgeKeyWidth("a", 300, LIMITS)).toBeNull();
  });
});

it("keeps the dock preference when the current session is cleared", () => {
  const rig = mountRig(1440);
  rig.store.update({ panelOpen: false });
  rig.store.update({ panelOpen: true });
  rig.store.finish({ ...rig.store.get(), phase: "no-token", panelOpen: false });
  expect(rig.storage.map.get("maior.panel.open")).toBe("1");
});

describe("review height", () => {
  it("skips the half stop if the header and review controls would fill it", () => {
    expect(sheetStops(418, 134, true)).toEqual({ peek: 134, half: 410, full: 410 });
    expect(sheetStops(418, 134).half).toBe(209);
    expect(sheetStops(808, 134, true).half).toBe(404);
  });
});

describe("bottom sheet focus", () => {
  it.each(["list", "delete"])("moves focus away from %s at peek and restores access on expansion", (id) => {
    const rig = mountRig(640);
    const button = document.getElementById(id)!;
    const grabber = document.getElementById("grabber")!;
    expect(button.closest("[inert]")).not.toBeNull();
    expect(grabber.closest("[inert]")).toBeNull();
    rig.store.update({ panelOpen: true });
    expect(button.closest("[inert]")).toBeNull();
    button.focus();
    rig.store.update({ panelOpen: false });
    expect(document.activeElement).toBe(grabber);
    expect(button.closest("[inert]")).not.toBeNull();
    rig.store.update({ shell: "dock", panelOpen: true });
    expect(button.closest("[inert]")).toBeNull();
  });

  it("does not steal focus from outside the panel", () => {
    const rig = mountRig(640);
    rig.store.update({ panelOpen: true });
    rig.opener.focus();
    rig.store.update({ panelOpen: false });
    expect(document.activeElement).toBe(rig.opener);
  });
});

describe("drawer focus", () => {
  it("moves the focus into the drawer when it opens and back when it closes", () => {
    const rig = mountRig(800);
    expect(rig.store.get().shell).toBe("drawer");
    rig.opener.focus();
    rig.store.update({ panelOpen: true });
    expect(document.activeElement).toBe(rig.list);
    rig.store.update({ panelOpen: false });
    expect(document.activeElement).toBe(rig.opener);
  });

  it("gives the focus back when Escape on the drawer closes it", () => {
    const rig = mountRig(800);
    rig.opener.focus();
    rig.store.update({ panelOpen: true });
    rig.list.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
    expect(rig.store.get().panelOpen).toBe(false);
    expect(document.activeElement).toBe(rig.opener);
  });

  it("leaves a layer above the drawer to the one Esc order: the popover of What is this closes first", () => {
    const rig = mountRig(800);
    rig.store.update({ panelOpen: true, whatIsOpen: true });
    rig.list.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
    expect(rig.store.get().panelOpen).toBe(true);
  });

  it("does not move the focus in the dock", () => {
    const rig = mountRig(1400);
    rig.opener.focus();
    rig.store.update({ panelOpen: false });
    rig.store.update({ panelOpen: true });
    expect(document.activeElement).toBe(rig.opener);
  });
});
