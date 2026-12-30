import { describe, expect, it } from "vitest";
import { formatCount, formatDuration, formatFigure, formatMoment, formatShare, formatSize, formatTook, plural } from "../src/format/format.ts";

describe("formatSize", () => {
  it.each([
    [0, "Zero bytes"],
    [1, "1 byte"],
    [999, "999 bytes"],
    [1000, "1 KB"],
    [1500, "1.5 KB"],
    [12_345, "12.3 KB"],
    [123_456, "123 KB"],
    [999_400, "999 KB"],
    [999_960, "1 MB"],
    [1_000_000_000, "1 GB"],
    [4_700_000_000, "4.7 GB"],
    [1_234_567_890_123, "1.2 TB"],
  ])("%d bytes → %s", (bytes, text) => {
    expect(formatSize(bytes)).toBe(text);
  });

  it("uses decimal units like Finder", () => {
    expect(formatSize(1024 ** 3)).toBe("1.1 GB");
  });

  it("rejects negative and non-finite values", () => {
    expect(formatSize(-1)).toBe("–");
    expect(formatSize(Number.NaN)).toBe("–");
  });
});

describe("counts and plurals", () => {
  it("groups thousands", () => {
    expect(formatCount(1234567)).toBe("1,234,567");
  });

  it("picks the singular for one", () => {
    expect(plural(1, "file", "files")).toBe("1 file");
    expect(plural(0, "file", "files")).toBe("0 files");
    expect(plural(2500, "file", "files")).toBe("2,500 files");
  });
});

describe("formatDuration", () => {
  it.each([
    [0, "0:00"],
    [999, "0:00"],
    [42_000, "0:42"],
    [723_000, "12:03"],
    [3_723_000, "1:02:03"],
  ])("%d ms → %s", (ms, text) => {
    expect(formatDuration(ms)).toBe(text);
  });
});

describe("formatTook", () => {
  it.each([
    [0, "under 1 s"],
    [999, "under 1 s"],
    [1000, "0:01"],
    [42_000, "0:42"],
  ])("%d ms → %s", (ms, text) => {
    expect(formatTook(ms)).toBe(text);
  });
});

describe("formatShare", () => {
  it.each([
    [0, 100, "0%"],
    [5, 0, "0%"],
    [1, 10_000, "<0.1%"],
    [35, 1000, "3.5%"],
    [5, 100, "5%"],
    [423, 1000, "42%"],
    [1, 1, "100%"],
  ])("%d of %d → %s", (part, whole, text) => {
    expect(formatShare(part, whole)).toBe(text);
  });
});

describe("formatMoment", () => {
  it("shows only the time for today and the date for other days", () => {
    const now = new Date(2026, 5, 10, 15, 0).getTime();
    expect(formatMoment(new Date(2026, 5, 10, 14, 3).getTime(), now)).toBe("14:03");
    expect(formatMoment(new Date(2026, 5, 8, 9, 30).getTime(), now)).toBe("Jun 8, 09:30");
  });
});

describe("formatFigure", () => {
  it.each([
    [0, "0\u2009B"],
    [999, "999\u2009B"],
    [1000, "1.00\u2009KB"],
    [307_400_000, "307\u2009MB"],
    [1_940_000_000, "1.94\u2009GB"],
    [12_340_000, "12.3\u2009MB"],
    [999_600, "1.00\u2009MB"],
    [-1, "–"],
  ])("writes %d as %s", (bytes, text) => {
    expect(formatFigure(bytes)).toBe(text);
  });
});
