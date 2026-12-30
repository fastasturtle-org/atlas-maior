import { describe, expect, it } from "vitest";
import { formatAge, formatDate, formatDateAge } from "../src/format/dates.ts";

/** Local noon of a day, as seconds: the tests do not depend on the time zone. */
const at = (y: number, m: number, d: number, h = 12) => new Date(y, m - 1, d, h).getTime() / 1000;
const NOW = new Date(2026, 11, 10, 15).getTime();

describe("formatDate", () => {
  it("gives day, short month and year without a leading zero", () => {
    expect(formatDate(at(2024, 3, 12))).toBe("12 Mar 2024");
    expect(formatDate(at(2026, 12, 3))).toBe("3 Dec 2026");
    expect(formatDate(at(2019, 1, 1, 0))).toBe("1 Jan 2019");
    expect(formatDate(at(2020, 12, 31, 23))).toBe("31 Dec 2020");
  });

  it("shows 0 as 1970 or before", () => {
    expect(formatDate(0)).toBe("1970 or before");
  });
});

describe("formatAge", () => {
  const age = (y: number, m: number, d: number, h = 12) => formatAge(at(y, m, d, h), NOW);

  it("counts calendar days: today, yesterday, days", () => {
    expect(age(2026, 12, 10, 0)).toBe("today");
    expect(age(2026, 12, 10, 14)).toBe("today");
    expect(age(2026, 12, 9, 23)).toBe("yesterday");
    expect(age(2026, 12, 8)).toBe("2 days ago");
    expect(age(2026, 12, 3)).toBe("7 days ago");
    expect(age(2026, 11, 28)).toBe("12 days ago");
  });

  it("changes the unit at 14, 56 and 365 days", () => {
    expect(age(2026, 11, 26)).toBe("2 weeks ago");
    expect(age(2026, 10, 17)).toBe("7 weeks ago");
    expect(age(2026, 10, 15)).toBe("1 month ago");
    expect(age(2026, 6, 10)).toBe("6 months ago");
    expect(age(2025, 12, 11)).toBe("11 months ago");
    expect(age(2025, 12, 10)).toBe("1 year ago");
    expect(age(2024, 12, 10)).toBe("2 years ago");
    expect(age(2010, 5, 1)).toBe("16 years ago");
  });

  it("has no age for 0 and for the future", () => {
    expect(formatAge(0, NOW)).toBeNull();
    expect(formatAge(NOW / 1000 + 3600, NOW)).toBeNull();
    expect(formatAge(at(2027, 1, 1), NOW)).toBeNull();
  });
});

describe("formatDateAge", () => {
  it("joins the date and the age", () => {
    expect(formatDateAge(at(2026, 12, 3), NOW)).toBe("3 Dec 2026 · 7 days ago");
    expect(formatDateAge(at(2026, 12, 10, 9), NOW)).toBe("10 Dec 2026 · today");
  });

  it("gives the date only for the future, and a plain text for 0", () => {
    expect(formatDateAge(at(2027, 2, 3), NOW)).toBe("3 Feb 2027");
    expect(formatDateAge(0, NOW)).toBe("1970 or before");
  });
});
