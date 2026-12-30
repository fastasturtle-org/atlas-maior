import { el } from "./dom.ts";

/** A key drawn as a small cap: "up" and "down" are the arrows, any other text is the key itself. */
export function keyCap(key: string): HTMLElement {
  const text = key === "up" ? "↑" : key === "down" ? "↓" : key;
  return el("span", { class: "key-cap", text, attrs: { "aria-hidden": "true" } });
}
