// @vitest-environment happy-dom
import { describe, expect, it, vi } from "vitest";
import type { Controller } from "../src/app/controller.ts";
import { initialState } from "../src/state/app-state.ts";
import { createStore } from "../src/state/store.ts";
import { bindKeys, keyAction, SHORTCUTS, type Action } from "../src/views/keys.ts";
import { shortcutKey } from "../src/views/layoutkey.ts";

// The Russian layout (ЙЦУКЕН) on the places of the US letters.
const RUSSIAN: Record<string, string> = {
  q: "й", w: "ц", e: "у", r: "к", t: "е", y: "н", u: "г", i: "ш", o: "щ", p: "з", a: "ф", s: "ы", d: "в",
  f: "а", g: "п", h: "р", j: "о", k: "л", l: "д", z: "я", x: "ч", c: "с", v: "м", b: "и", n: "т", m: "ь",
};

type Mods = { altKey?: boolean; metaKey?: boolean; ctrlKey?: boolean; shiftKey?: boolean };
const press = (key: string, code: string, mods: Mods = {}, mac = false) =>
  keyAction({ key, code, altKey: false, metaKey: false, ctrlKey: false, shiftKey: false, ...mods }, mac);

describe("shortcutKey", () => {
  it("takes the printed Latin letter or digit, lower case", () => {
    expect(shortcutKey({ key: "l", code: "KeyL" })).toBe("l");
    expect(shortcutKey({ key: "R", code: "KeyR" })).toBe("r");
    expect(shortcutKey({ key: "1", code: "Digit1" })).toBe("1");
    expect(shortcutKey({ key: "1", code: "Numpad1" })).toBe("1");
    // Dvorak: the printed letter, not the place.
    expect(shortcutKey({ key: "l", code: "KeyP" })).toBe("l");
    expect(shortcutKey({ key: "n", code: "KeyL" })).toBe("n");
  });

  it("takes the place of a letter key that prints a letter of another script", () => {
    expect(shortcutKey({ key: "д", code: "KeyL" })).toBe("l");
    expect(shortcutKey({ key: "К", code: "KeyR" })).toBe("r");
    expect(shortcutKey({ key: "λ", code: "KeyL" })).toBe("l");
  });

  it("takes the place of a letter key that prints an Option symbol or no character", () => {
    expect(shortcutKey({ key: "¬", code: "KeyL" })).toBe("l");
    expect(shortcutKey({ key: "Dead", code: "KeyE" })).toBe("e");
    expect(shortcutKey({ key: "Unidentified", code: "KeyK" })).toBe("k");
  });

  it("keeps ASCII punctuation on a letter key", () => {
    expect(shortcutKey({ key: ";", code: "KeyZ" })).toBe(";");
    expect(shortcutKey({ key: ",", code: "KeyW" })).toBe(",");
  });

  it("takes the place of a digit key that prints no digit", () => {
    expect(shortcutKey({ key: "&", code: "Digit1" })).toBe("1");
    expect(shortcutKey({ key: "ě", code: "Digit2" })).toBe("2");
    expect(shortcutKey({ key: "!", code: "Digit1" })).toBe("1");
  });

  it("keeps named keys and punctuation of other keys", () => {
    for (const [key, code] of [
      ["Escape", "Escape"],
      ["Enter", "Enter"],
      ["Backspace", "Backspace"],
      ["Delete", "Delete"],
      ["ArrowUp", "ArrowUp"],
      ["Tab", "Tab"],
      [" ", "Space"],
      ["ж", "Semicolon"],
      ["/", "Slash"],
      ["k", ""],
    ] as const) {
      expect(shortcutKey({ key, code })).toBe(key);
    }
  });
});

describe("keyAction in other layouts", () => {
  it("acts in the US layout as before", () => {
    expect(press("l", "KeyL")).toBe("labels");
    expect(press("R", "KeyR", { shiftKey: true })).toBe("rescan");
  });

  it("acts on plain and shifted letters in the Russian layout", () => {
    expect(press("д", "KeyL")).toBe("labels");
    expect(press("К", "KeyR", { shiftKey: true })).toBe("rescan");
    expect(press("к", "KeyR")).toBe("reveal");
    expect(press("ь", "KeyM")).toBe("set");
  });

  it("acts on Mod and a letter in the Russian layout", () => {
    expect(press("л", "KeyK", { metaKey: true }, true)).toBe("commands");
    expect(press("л", "KeyK", { ctrlKey: true }, false)).toBe("commands");
    expect(press("л", "KeyK", { ctrlKey: true }, true)).toBeNull();
    expect(press("я", "KeyZ", { metaKey: true }, true)).toBe("undo");
    expect(press("я", "KeyZ", { ctrlKey: true }, false)).toBe("undo");
    // Some browsers on a Mac give the Latin letter with Command held.
    expect(press("k", "KeyK", { metaKey: true }, true)).toBe("commands");
  });

  it("follows the printed letter in Dvorak", () => {
    expect(press("l", "KeyP")).toBe("labels");
    expect(press("n", "KeyL")).toBeNull();
    expect(press(";", "KeyZ", { metaKey: true }, true)).toBeNull();
    expect(press(";", "KeyZ", { ctrlKey: true })).toBeNull();
  });

  it("takes the digit keys of AZERTY and keeps Shift apart", () => {
    expect(press("&", "Digit1")).toBe("sheet1");
    expect(press("é", "Digit2")).toBe("sheet2");
    expect(press("!", "Digit1", { shiftKey: true })).toBeNull();
    expect(press("1", "Digit1", { shiftKey: true })).toBeNull();
  });

  it("does nothing on an Option symbol or a dead key", () => {
    expect(press("¬", "KeyL", { altKey: true }, true)).toBeNull();
    expect(press("Dead", "KeyE", { altKey: true }, true)).toBeNull();
  });

  it("keeps the named keys", () => {
    expect(press("Escape", "Escape")).toBe("escape");
    expect(press("Backspace", "Backspace")).toBe("up");
    expect(press("Backspace", "Backspace", { metaKey: true }, true)).toBe("delete");
    expect(press("Enter", "Enter")).toBe("open");
    expect(press("ArrowUp", "ArrowUp", { altKey: true })).toBe("up");
    expect(press("ArrowLeft", "ArrowLeft")).toBe("up");
  });

  it("reaches every letter shortcut of the table in the Russian layout, on a Mac and elsewhere", () => {
    const letters = (Object.entries(SHORTCUTS) as [Action, (typeof SHORTCUTS)[Action]][]).filter(([, s]) => /^[a-z]$/.test(s.key));
    expect(letters.length).toBeGreaterThan(8);
    for (const mac of [true, false]) {
      for (const [action, s] of letters) {
        const cyrillic = RUSSIAN[s.key]!;
        const mods = { shiftKey: !!s.shift, altKey: !!s.alt, metaKey: !!s.mod && mac, ctrlKey: !!s.mod && !mac };
        expect(press(s.shift ? cyrillic.toUpperCase() : cyrillic, `Key${s.key.toUpperCase()}`, mods, mac), `${action} mac=${mac}`).toBe(action);
      }
    }
  });
});

describe("keys of the page in the Russian layout", () => {
  document.body.innerHTML = `<input id="field" type="text" /><div id="map" tabindex="0"></div>`;
  const store = createStore(initialState("light"));
  const controller = { toggleLabels: vi.fn(), setCommandsOpen: vi.fn() } as unknown as Controller;
  bindKeys(window, store, controller, () => {}, true);
  const send = (id: string, key: string, code: string, init: KeyboardEventInit = {}) => {
    const event = new KeyboardEvent("keydown", { key, code, bubbles: true, cancelable: true, ...init });
    document.getElementById(id)!.dispatchEvent(event);
    return event;
  };

  it("lets a Cyrillic letter go into a text field and runs no action", () => {
    const event = send("field", "д", "KeyL");
    expect(event.defaultPrevented).toBe(false);
    expect(controller.toggleLabels).not.toHaveBeenCalled();
  });

  it("runs the action of the key off a text field", () => {
    const event = send("map", "д", "KeyL");
    expect(event.defaultPrevented).toBe(true);
    expect(controller.toggleLabels).toHaveBeenCalledTimes(1);
  });

  it("opens the command box with Mod and the key K, also from a text field", () => {
    send("field", "л", "KeyK", { metaKey: true });
    expect(controller.setCommandsOpen).toHaveBeenCalledWith(true);
  });
});
