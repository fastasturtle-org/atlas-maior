// @vitest-environment happy-dom
import { beforeEach, describe, expect, it } from "vitest";
import { createModal, trapStep } from "../src/views/modal.ts";

describe("trapStep", () => {
  it("wraps from the last control to the first and back", () => {
    expect(trapStep(4, 3, false)).toBe(0);
    expect(trapStep(4, 0, true)).toBe(3);
  });
  it("lets the browser move the focus inside", () => {
    expect(trapStep(4, 1, false)).toBeNull();
    expect(trapStep(4, 2, true)).toBeNull();
  });
  it("pulls the focus in when it is outside", () => {
    expect(trapStep(4, -1, false)).toBe(0);
    expect(trapStep(4, -1, true)).toBe(3);
  });
  it("keeps the focus on the dialog when there is no control", () => {
    expect(trapStep(0, -1, false)).toBe(-1);
  });
});

function rig() {
  document.body.innerHTML = `
    <div id="app"><button id="opener" type="button">go</button></div>
    <div id="menu"></div>
    <div id="a"><section id="box-a" tabindex="-1"><button id="a1" type="button">1</button><button id="a2" type="button">2</button></section></div>
    <div id="b"><section id="box-b" tabindex="-1"><button id="b1" type="button">1</button></section></div>`;
  const get = (id: string) => document.getElementById(id)!;
  return { get, a: createModal(get("a"), get("box-a")), b: createModal(get("b"), get("box-b")) };
}

const tab = (shiftKey: boolean) => {
  const event = new KeyboardEvent("keydown", { key: "Tab", shiftKey, bubbles: true, cancelable: true });
  document.activeElement!.dispatchEvent(event);
  return event;
};

describe("createModal", () => {
  beforeEach(() => {
    document.body.innerHTML = "";
  });

  it("cycles Tab and Shift+Tab inside the box", () => {
    const { get, a } = rig();
    get("opener").focus();
    a.open();
    get("a1").focus();
    expect(tab(true).defaultPrevented).toBe(true);
    expect(document.activeElement).toBe(get("a2"));
    expect(tab(false).defaultPrevented).toBe(true);
    expect(document.activeElement).toBe(get("a1"));
  });

  it("makes the rest inert and gives the focus back on close", () => {
    const { get, a } = rig();
    get("opener").focus();
    a.open();
    expect(get("app").hasAttribute("inert")).toBe(true);
    expect(get("a").hasAttribute("inert")).toBe(false);
    get("a1").focus();
    a.close();
    expect(get("app").hasAttribute("inert")).toBe(false);
    expect(document.activeElement).toBe(get("opener"));
  });

  it("gives the focus to the fallback when the opener is hidden now", () => {
    document.body.innerHTML = `
      <div id="app"><button id="opener" type="button">set</button><section id="map" aria-label="map"></section></div>
      <div id="c"><section id="box-c" tabindex="-1"><button id="c1" type="button">1</button></section></div>`;
    const get = (id: string) => document.getElementById(id)!;
    const c = createModal(get("c"), get("box-c"), () => get("map"));
    get("opener").focus();
    c.open();
    get("c1").focus();
    get("opener").hidden = true;
    c.close();
    expect(document.activeElement).toBe(get("map"));
  });

  it("keeps an inert that was there before", () => {
    const { get, a } = rig();
    get("menu").setAttribute("inert", "");
    a.open();
    a.close();
    expect(get("menu").hasAttribute("inert")).toBe(true);
  });

  it("opens and closes twice without a trace", () => {
    const { get, a } = rig();
    a.open();
    a.open();
    a.close();
    a.close();
    expect(get("app").hasAttribute("inert")).toBe(false);
  });

  it("holds the page inert across a hand-over from one overlay to the next", () => {
    const { get, a, b } = rig();
    get("opener").focus();
    a.open();
    get("a1").focus();
    b.open();
    expect(get("a").hasAttribute("inert")).toBe(true);
    a.close();
    expect(get("app").hasAttribute("inert")).toBe(true);
    expect(get("b").hasAttribute("inert")).toBe(false);
    b.close();
    expect(get("app").hasAttribute("inert")).toBe(false);
    expect(get("a").hasAttribute("inert")).toBe(false);
    expect(document.activeElement).toBe(get("opener"));
  });
});
