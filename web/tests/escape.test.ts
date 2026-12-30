import { describe, expect, it } from "vitest";
import { escapeStep } from "../src/views/keys.ts";

const base = { commandsOpen: false, menu: null, matchesOpen: false, whatIsOpen: false, panelOpen: false, shell: "dock" as const };

describe("escapeStep", () => {
  it("closes the top layer first", () => {
    expect(escapeStep({ ...base, commandsOpen: true, menu: {} as never, panelOpen: true, shell: "drawer" }, false)).toBe("commands");
    expect(escapeStep({ ...base, menu: {} as never, matchesOpen: true, panelOpen: true, shell: "drawer" }, false)).toBe("menu");
  });
  it("closes the recognized items list before the panel", () => {
    expect(escapeStep({ ...base, matchesOpen: true, panelOpen: true, shell: "drawer" }, false)).toBe("matches");
  });
  it("closes the popover of What is this before the drawer and the selection, after the command box", () => {
    expect(escapeStep({ ...base, whatIsOpen: true, panelOpen: true, shell: "drawer" }, false)).toBe("whatis");
    expect(escapeStep({ ...base, whatIsOpen: true }, false)).toBe("whatis");
    expect(escapeStep({ ...base, whatIsOpen: true, commandsOpen: true }, false)).toBe("commands");
  });
  it("closes an open drawer before it clears the selection", () => {
    expect(escapeStep({ ...base, panelOpen: true, shell: "drawer" }, false)).toBe("panel");
    expect(escapeStep({ ...base, panelOpen: false, shell: "drawer" }, false)).toBe("selection");
  });
  it("sends an open bottom sheet to peek before it clears the selection", () => {
    expect(escapeStep({ ...base, panelOpen: true, shell: "sheet" }, false)).toBe("panel");
    expect(escapeStep({ ...base, panelOpen: false, shell: "sheet" }, false)).toBe("selection");
  });
  it("keeps the docked panel: it only clears the selection", () => {
    expect(escapeStep({ ...base, panelOpen: true, shell: "dock" }, false)).toBe("selection");
  });
  it("leaves a text field alone", () => {
    expect(escapeStep(base, true)).toBe("none");
  });
});
