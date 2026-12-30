import { describe, expect, it } from "vitest";
import { BuildWatch, decideReload, RELOADED_KEY } from "../src/app/build.ts";

describe("decideReload", () => {
  it("takes the first id as its own", () => {
    expect(decideReload(null, "a", null)).toEqual({ known: "a", reload: false });
  });

  it("does nothing for the same id", () => {
    expect(decideReload("a", "a", null)).toEqual({ known: "a", reload: false });
  });

  it("reloads for a new id", () => {
    expect(decideReload("a", "b", null)).toEqual({ known: "a", reload: true });
    expect(decideReload("a", "b", "a")).toEqual({ known: "a", reload: true });
  });

  it("never reloads without an id", () => {
    expect(decideReload("a", null, null)).toEqual({ known: "a", reload: false });
    expect(decideReload("a", undefined, null)).toEqual({ known: "a", reload: false });
    expect(decideReload("a", "", null)).toEqual({ known: "a", reload: false });
    expect(decideReload(null, null, null)).toEqual({ known: null, reload: false });
  });

  it("reloads at most once for an id", () => {
    expect(decideReload("a", "b", "b")).toEqual({ known: "b", reload: false });
  });
});

describe("BuildWatch", () => {
  function setup(stored: Record<string, string> = {}) {
    const data = new Map(Object.entries(stored));
    const storage = {
      getItem: (k: string) => data.get(k) ?? null,
      setItem: (k: string, v: string) => void data.set(k, v),
    };
    let reloads = 0;
    return { watch: new BuildWatch(storage, () => reloads++), data, reloads: () => reloads };
  }

  it("reloads once when the id changes and remembers it", () => {
    const t = setup();
    t.watch.see("a");
    t.watch.see("a");
    expect(t.reloads()).toBe(0);
    t.watch.see("b");
    expect(t.reloads()).toBe(1);
    expect(t.data.get(RELOADED_KEY)).toBe("b");
    t.watch.see("b");
    expect(t.reloads()).toBe(1);
  });

  it("does not reload again for an id it reloaded for, in the next page", () => {
    const t = setup({ [RELOADED_KEY]: "b" });
    t.watch.see("a");
    t.watch.see("b");
    expect(t.reloads()).toBe(0);
  });

  it("ignores answers without an id", () => {
    const t = setup();
    t.watch.see("a");
    t.watch.see(null);
    t.watch.see(undefined);
    expect(t.reloads()).toBe(0);
    t.watch.see("a");
    expect(t.reloads()).toBe(0);
  });
});
