import { describe, expect, it, vi } from "vitest";
import {
  colourFromUrl,
  forgetToken,
  hashForPath,
  ITEM_ATTEMPT_KEY,
  loadToken,
  parentPath,
  pathFromHash,
  readToken,
  rememberDeletionReport,
  takeDeletionReport,
  withColour,
  withoutToken,
} from "../src/state/location.ts";
import { changed, createStore } from "../src/state/store.ts";

describe("createStore", () => {
  it("merges patches and tells listeners the previous state", () => {
    const store = createStore({ a: 1, b: "x" });
    const seen: [number, number][] = [];
    store.subscribe((s, prev) => seen.push([s.a, prev.a]));
    store.update({ a: 2 });
    store.update((s) => ({ a: s.a + 1 }));
    expect(store.get()).toEqual({ a: 3, b: "x" });
    expect(seen).toEqual([
      [2, 1],
      [3, 2],
    ]);
  });

  it("does not notify when nothing changed", () => {
    const store = createStore({ a: 1 });
    const listener = vi.fn();
    store.subscribe(listener);
    store.update({ a: 1 });
    expect(listener).not.toHaveBeenCalled();
  });

  it("applies an update from a listener after the current round, in order", () => {
    const store = createStore({ a: 0, b: 0 });
    const log: string[] = [];
    store.subscribe((s) => {
      log.push(`first a=${s.a} b=${s.b}`);
      if (s.a === 1 && s.b === 0) store.update({ b: 1 });
    });
    store.subscribe((s, prev) => log.push(`second a=${s.a} b=${s.b} prev.b=${prev.b}`));
    store.update({ a: 1 });
    expect(log).toEqual(["first a=1 b=0", "second a=1 b=0 prev.b=0", "first a=1 b=1", "second a=1 b=1 prev.b=0"]);
  });

  it("stops notifying after unsubscribe", () => {
    const store = createStore({ a: 0 });
    const listener = vi.fn();
    const off = store.subscribe(listener);
    off();
    store.update({ a: 1 });
    expect(listener).not.toHaveBeenCalled();
  });

  it("delivers a final state once even during a notification, then ignores late work", () => {
    const store = createStore({ value: "first" });
    const seen: string[] = [];
    store.subscribe(({ value }) => {
      if (value === "current") store.finish({ value: "closed" });
      if (value === "closed") store.update({ value: "too late" });
    });
    store.subscribe(({ value }) => seen.push(value));
    store.update({ value: "current" });
    const late = vi.fn(() => ({ value: "late" }));
    store.update(late);
    store.finish({ value: "again" });
    expect(late).not.toHaveBeenCalled();
    expect(seen).toEqual(["current", "closed"]);
    expect(store.get().value).toBe("closed");
  });
});

describe("changed", () => {
  it("tells whether any of the named fields is another value", () => {
    const list = [1];
    const a = { list, n: 1, s: "x" };
    expect(changed(a, { ...a }, "list", "n", "s")).toBe(false);
    expect(changed(a, { ...a, list: [1] }, "n", "list")).toBe(true);
    expect(changed(a, { ...a, s: "y" }, "n")).toBe(false);
  });
});

describe("location", () => {
  it("reads and clears the whole credential fragment, retaining view settings", () => {
    const value = "aB0_-".repeat(12);
    const url = new URL(`http://127.0.0.1:5000/?theme=dark&token=old#token=${value}`);
    expect(readToken(url)).toBe(value);
    expect(withoutToken(url)).toBe("/?theme=dark");
    expect(readToken(new URL("http://127.0.0.1:5000/#token=short"))).toBeNull();
    expect(readToken(new URL(`http://127.0.0.1:5000/#token=${value};2`))).toBeNull();
    for (const hash of ["#/a/token=x", "#@h-0011223344/", "#;2", "#/work/a%23token%3Db"]) {
      const folder = new URL(`http://127.0.0.1:5000/${hash}`);
      expect(readToken(folder)).toBeNull();
      expect(withoutToken(folder)).toBe("/" + hash);
    }
  });

  it("keeps development query scenarios independent of folder navigation", () => {
    const url = new URL("http://127.0.0.1:5000/?token=abc123&x=1#/Users/x/dev");
    expect(readToken(url)).toBe("abc123");
    expect(withoutToken(url)).toBe("/?x=1#/Users/x/dev");
    expect(readToken(new URL("http://127.0.0.1:5000/"))).toBeNull();
  });

  it("keeps the path in the hash and reads it back", () => {
    const root = "/Users/x";
    for (const path of ["/Users/x/dev", "/Users/x/a b/#c?d%e", "/Users/x/Ünïcødé/日本"]) {
      const hash = hashForPath(path, root);
      expect(hash.startsWith("#/Users/x/")).toBe(true);
      expect(pathFromHash(hash)).toBe(path);
    }
    expect(hashForPath(root, root)).toBe("");
    const drive = "C:/Users/x/dev";
    expect(pathFromHash(hashForPath(drive, "C:/Users/x"))).toBe(drive);
  });

  it("ignores hashes that are not paths", () => {
    expect(pathFromHash("")).toBeNull();
    expect(pathFromHash("#")).toBeNull();
    expect(pathFromHash("#abc")).toBeNull();
    expect(pathFromHash("#/bad%E0%A4%A")).toBeNull();
  });

  it("keeps the colour mode in the address", () => {
    expect(colourFromUrl(new URL("http://127.0.0.1:5000/?colour=age"))).toBe("age");
    // The Rules colour mode is gone: an old address falls back to type.
    expect(colourFromUrl(new URL("http://127.0.0.1:5000/?colour=rules"))).toBe("place");
    expect(withColour(new URL("http://127.0.0.1:5000/"), "age")).toBe("/?colour=age");
    expect(colourFromUrl(new URL("http://127.0.0.1:5000/?colour=x"))).toBe("place");
    expect(colourFromUrl(new URL("http://127.0.0.1:5000/"))).toBe("place");
    const url = new URL("http://127.0.0.1:5000/?theme=dark#/Users/x/dev");
    const aged = withColour(url, "age");
    expect(aged).toBe("/?theme=dark&colour=age#/Users/x/dev");
    expect(withColour(new URL(`http://127.0.0.1:5000${aged}`), "place")).toBe("/?theme=dark#/Users/x/dev");
  });

  it("finds parent paths", () => {
    expect(parentPath("/Users/x/dev")).toBe("/Users/x");
    expect(parentPath("/Users/x/dev/")).toBe("/Users/x");
    expect(parentPath("/Users")).toBe("/");
    expect(parentPath("/")).toBeNull();
    // Windows: the server writes "C:/Users/x".
    expect(parentPath("C:/Users/x")).toBe("C:/Users");
    expect(parentPath("C:/Users")).toBe("C:/");
    expect(parentPath("C:/")).toBeNull();
  });
});

describe("token storage", () => {
  function memoryStorage() {
    const data = new Map<string, string>();
    return {
      data,
      getItem: (k: string) => data.get(k) ?? null,
      setItem: (k: string, v: string) => void data.set(k, v),
      removeItem: (k: string) => void data.delete(k),
    };
  }
  const page = (query = "") => new URL(`http://127.0.0.1:5000/${query}#/Users/x/dev`);

  it("replaces a stored token with a new fragment and reloads a host path", () => {
    const store = memoryStorage();
    for (const token of ["x".repeat(32), "y".repeat(256)]) {
      const url = new URL(`http://localhost:5000/#token=${token}`);
      expect(loadToken(url, store)).toBe(token);
      expect(loadToken(new URL("http://localhost:5000/#@h-0011223344/home/test;2"), store)).toBe(token);
    }
  });

  it("stores the token from the address and reads it back after a reload", () => {
    const storage = memoryStorage();
    expect(loadToken(page("?token=abc"), storage)).toBe("abc");
    expect(loadToken(page(), storage)).toBe("abc");
  });

  it("lets a token in the address replace the stored one", () => {
    const storage = memoryStorage();
    loadToken(page("?token=old"), storage);
    rememberDeletionReport(storage, { kind: "item", logFailed: true });
    storage.setItem(ITEM_ATTEMPT_KEY, "previous attempt");
    loadToken(page("?token=old"), storage);
    expect(storage.getItem(ITEM_ATTEMPT_KEY)).toBe("previous attempt");
    expect(storage.getItem("maior.interrupted")).not.toBeNull();
    expect(loadToken(page("?token=new"), storage)).toBe("new");
    expect(takeDeletionReport(storage)).toBeNull();
    expect(storage.getItem(ITEM_ATTEMPT_KEY)).toBeNull();
    expect(loadToken(page(), storage)).toBe("new");
  });

  it("forgets the token", () => {
    const storage = memoryStorage();
    loadToken(page("?token=abc"), storage);
    rememberDeletionReport(storage, { kind: "item", logFailed: true });
    storage.setItem(ITEM_ATTEMPT_KEY, "pending");
    forgetToken(storage);
    expect(takeDeletionReport(storage)).toBeNull();
    expect(storage.getItem(ITEM_ATTEMPT_KEY)).toBeNull();
    expect(loadToken(page(), storage)).toBeNull();
  });

  it("carries only a bounded summary to a replacement helper", () => {
    const store = memoryStorage();
    const summary = { kind: "set", logFailed: true, removed: 1, total: 3, bytes: 42 } as const;
    const privateResult = { ...summary, path: "/test", token: "secret", problem: "disk error", attempt: 9 };
    rememberDeletionReport(store, privateResult);
    expect(JSON.parse(store.getItem("maior.interrupted")!)).toEqual(summary);
    expect(takeDeletionReport(store)).toEqual(summary);
    expect(takeDeletionReport(store)).toBeNull();
    for (const bad of [{ kind: "/private" }, { bytes: "/private" }, { total: -1 }, { removed: 4 },
      { logFailed: 1 }, { removed: 0.1 }, { total: 1e99 }]) {
      store.setItem("maior.interrupted", JSON.stringify({ ...summary, ...bad }));
      expect(takeDeletionReport(store)).toBeNull();
    }
    store.setItem("maior.interrupted", "unknown");
    expect(takeDeletionReport(store)).toEqual({ kind: "unknown", logFailed: false });
  });

  it("still works when storage is not available", () => {
    const broken = {
      getItem: () => {
        throw new Error("denied");
      },
      setItem: () => {
        throw new Error("denied");
      },
      removeItem: () => {
        throw new Error("denied");
      },
    };
    rememberDeletionReport(broken, { kind: "item", logFailed: true });
    expect(takeDeletionReport(broken)).toBeNull();
    expect(loadToken(page("?token=abc"), broken)).toBe("abc");
    expect(loadToken(page(), broken)).toBeNull();
    expect(() => forgetToken(broken)).not.toThrow();
  });
});
