import { describe, expect, it, vi } from "vitest";
import { DEFAULT_CHECK_SECONDS, DeadlineError, parseTimeout, withDeadline } from "../e2e/deadline.mjs";

describe("withDeadline", () => {
  it("gives the value of a promise that ends in time", async () => {
    await expect(withDeadline(Promise.resolve(7), 1000, "late")).resolves.toBe(7);
  });

  it("gives the error of a promise that fails in time", async () => {
    await expect(withDeadline(Promise.reject(new Error("no")), 1000, "late")).rejects.toThrow("no");
  });

  it("fails with a DeadlineError that holds the text of describe", async () => {
    vi.useFakeTimers();
    try {
      const hung = withDeadline(new Promise(() => {}), 5000, () => "step A hung");
      const caught = hung.catch((e) => e);
      await vi.advanceTimersByTimeAsync(4999);
      expect(vi.getTimerCount()).toBe(1);
      await vi.advanceTimersByTimeAsync(2);
      const error = (await caught) as Error;
      expect(error).toBeInstanceOf(DeadlineError);
      expect(error.message).toBe("step A hung");
    } finally {
      vi.useRealTimers();
    }
  });

  it("leaves no timer when the promise ends first", async () => {
    vi.useFakeTimers();
    try {
      await withDeadline(Promise.resolve(), 5000, "late");
      expect(vi.getTimerCount()).toBe(0);
    } finally {
      vi.useRealTimers();
    }
  });
});

describe("parseTimeout", () => {
  it("defaults to 5 minutes", () => {
    expect(DEFAULT_CHECK_SECONDS).toBe(300);
    expect(parseTimeout(undefined)).toBe(300);
  });

  it("takes seconds", () => {
    expect(parseTimeout("5")).toBe(5);
    expect(parseTimeout("0.5")).toBe(0.5);
  });

  it("refuses a bad value", () => {
    for (const bad of ["0", "-3", "abc", "", "5s", true]) expect(() => parseTimeout(bad)).toThrow("--timeout");
  });
});
