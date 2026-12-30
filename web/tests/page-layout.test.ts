// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";

const page = new DOMParser().parseFromString(readFileSync("index.html", "utf8"), "text/html");

describe("the parts of the page", () => {
  it("keeps controls above the map and its scale in the panel", () => {
    const body = page.getElementById("body")!;
    const band = page.getElementById("legend")!;
    expect(band.parentElement).toBe(page.querySelector(".topbar"));
    expect(body.querySelector("#legend")).toBeNull();
    for (const id of ["key-mode", "names", "key-classes", "key-signs"]) {
      expect(page.getElementById(id)!.closest("#legend")).toBe(band);
    }
    expect(page.getElementById("names")!.textContent).toBe("NamesL");
  });

  it("places the scale below the index without a second folder list", () => {
    const column = page.querySelector("#panel .panel-body")!;
    expect([...column.children].map((c) => c.id || c.className)).toEqual(["place", "index", "key-scale"]);
    expect(page.getElementById("where")).toBeNull();
    expect(page.querySelector("#panel .key, #panel #key-classes")).toBeNull();
  });

  it("has one home for the free space: the status line", () => {
    expect(page.getElementById("status-free")!.closest("#status")).not.toBeNull();
    expect(page.querySelectorAll(".disk-bar").length).toBe(0);
  });
});

describe("the head of the bottom sheet", () => {
  const css = readFileSync("src/styles/layout.css", "utf8");

  it("keeps the panel head free of availability estimates", () => {
    expect(page.querySelector("#sheet-freed, #status-freed")).toBeNull();
    expect(page.querySelector("#sheet-head #sheet-status")).not.toBeNull();
  });
});
