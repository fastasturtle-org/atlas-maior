import { describe, expect, it } from "vitest";
import type { ScanStatus } from "../src/api/types.ts";
import {
  scanErrorText,
  scanFraction,
  scanHasEstimate,
  scanLine,
  scanningText,
  SCAN_FRACTION_CAP,
  TimeLeftTracker,
  timeLeftStep,
  timeLeftText,
  type TimeLeft,
} from "../src/model/scanprogress.ts";

function status(partial: Partial<ScanStatus> = {}): ScanStatus {
  return {
    state: "scanning",
    rootPath: "/Users/x",
    scanId: 1,
    scanning: { files: 1_234_567, dirs: 90_000, allocated: 412e9, elapsedMs: 23_400 },
    ready: null,
    error: null,
    volume: null,
    deleteEnabled: false,
    deleteState: "idle",
    set: null,
    setDeleteState: "idle",
    build: null,
    ...partial,
  };
}

const ready = (files: number): ScanStatus["ready"] => ({
  files,
  dirs: 1,
  allocated: 1,
  logical: 1,
  errors: 0,
  elapsedMs: 1,
  finishedUnixMs: 1,
});

const scanning = (
  files: number,
  dirs: number,
  elapsedMs: number,
  expected: number | null,
  source: "last_scan" | "volume" = "last_scan",
): ScanStatus["scanning"] => ({
  files,
  dirs,
  allocated: 722e9,
  elapsedMs,
  expected: expected === null ? null : { items: expected, source },
});

describe("scanFraction", () => {
  it("is the share of the expected items", () => {
    expect(scanFraction(250, 1000)).toBe(0.25);
    expect(scanFraction(0, 1000)).toBe(0);
  });

  it("has no value without an estimate", () => {
    expect(scanFraction(250, null)).toBeNull();
    expect(scanFraction(250, 0)).toBeNull();
  });

  it("stops at 97 % until the scan ends", () => {
    expect(scanFraction(990, 1000)).toBe(SCAN_FRACTION_CAP);
    expect(scanFraction(970, 1000)).toBe(0.97);
  });

  it("stays at the cap when the count passes the estimate", () => {
    expect(scanFraction(5000, 1000)).toBe(0.97);
  });

  it("ignores a count that is not a number", () => {
    expect(scanFraction(Number.NaN, 1000)).toBe(0);
    expect(scanFraction(-5, 1000)).toBe(0);
  });
});

describe("scanLine", () => {
  it("is idle when no scan runs", () => {
    expect(scanLine(null)).toEqual({ kind: "idle" });
    expect(scanLine(status({ state: "ready", scanning: null, ready: ready(10) }))).toEqual({ kind: "idle" });
  });

  it("is indeterminate when the server has no estimate", () => {
    expect(scanLine(status())).toEqual({ kind: "indeterminate" });
    expect(scanLine(status({ scanning: scanning(10, 1, 1, null) }))).toEqual({ kind: "indeterminate" });
    // The finished scan the page knows is not an estimate: only the server gives one.
    expect(scanLine(status({ ready: ready(100) }))).toEqual({ kind: "indeterminate" });
  });

  it("fills with files and folders over the estimate of the server", () => {
    const line = scanLine(status({ scanning: scanning(3_000_000, 417_500, 1, 13_670_000, "volume") }));
    expect(line.kind).toBe("determinate");
    if (line.kind === "determinate") expect(line.fraction).toBeCloseTo(0.25, 4);
  });

  it("is capped at 97 % when the count passes the estimate", () => {
    expect(scanLine(status({ scanning: scanning(500, 50, 1, 100) }))).toEqual({ kind: "determinate", fraction: 0.97 });
  });
});

const withItems = (
  items: number,
  elapsedMs: number,
  expected: number | null,
  source: "last_scan" | "volume" = "last_scan",
): ScanStatus => status({ scanning: scanning(items, 0, elapsedMs, expected, source) });

/** Feeds a steady rate of items per second to a tracker, one poll each 250 ms. */
function feed(
  tracker: TimeLeftTracker,
  fromMs: number,
  toMs: number,
  itemsAtFrom: number,
  perSecond: number,
  expected: number | null,
  source: "last_scan" | "volume" = "last_scan",
  each: (t: number, left: TimeLeft) => void = () => {},
): number {
  let items = itemsAtFrom;
  for (let t = fromMs + 250; t <= toMs; t += 250) {
    items = itemsAtFrom + (perSecond * (t - fromMs)) / 1000;
    each(t, tracker.observe(withItems(Math.round(items), t, expected, source)));
  }
  return Math.round(items);
}

/** One text of each change of the shown time: the time of the change and the text. */
type Shown = { t: number; text: string };

/** The rules for every replay: a countdown does not count up, and no number stands over 10 s. */
function checkShown(texts: Shown[], endMs: number): void {
  const parse = (text: string) => {
    const m = text.match(/(?:(\d+):)?(\d+):(\d\d) left$/);
    return m ? Number(m[1] ?? 0) * 3600 + Number(m[2]) * 60 + Number(m[3]) : null;
  };
  let floor = Infinity;
  texts.forEach((x, i) => {
    const next = i + 1 < texts.length ? texts[i + 1]!.t : endMs;
    const v = parse(x.text);
    if (v === null) return;
    // No number is above the lowest number since the last slow part by more than one step.
    const after = i > 0 && texts[i - 1]!.text === "slow part…";
    if (after) floor = Infinity;
    floor = Math.min(floor, v);
    expect(v).toBeLessThanOrEqual(floor + 5);
    // No number is held over 10 s.
    expect(next - x.t).toBeLessThanOrEqual(10_000);
  });
  expect(texts[texts.length - 1]!.text).toBe("finishing…");
}

const secondsOf = (left: TimeLeft) => (left.kind === "left" ? left.seconds : null);

describe("time left", () => {
  it("has no value in the first 3 s, without an estimate or before the first item", () => {
    const t = new TimeLeftTracker();
    expect(t.observe(withItems(1000, 2_999, 3500))).toEqual({ kind: "none" });
    expect(t.observe(withItems(1000, 3_000, 3500)).kind).toBe("left");
    expect(new TimeLeftTracker().observe(withItems(1000, 10_000, null))).toEqual({ kind: "none" });
    expect(new TimeLeftTracker().observe(withItems(0, 10_000, 3500))).toEqual({ kind: "none" });
    expect(new TimeLeftTracker().observe(null)).toEqual({ kind: "none" });
    expect(new TimeLeftTracker().observe(status({ state: "ready", scanning: null }))).toEqual({ kind: "none" });
  });

  it("uses the overall rate until the window has 3 s of data", () => {
    // 1,000 items in 10 s; 2,500 more take 25 s.
    expect(new TimeLeftTracker().observe(withItems(1000, 10_000, 3500))).toEqual({ kind: "left", seconds: 25, rough: false });
  });

  it("rounds to 5 s up to 5 minutes and to 10 s above", () => {
    expect(timeLeftStep(299)).toBe(5);
    expect(timeLeftStep(300)).toBe(10);
    // 10,000 items in 100 s: 100 items/s.
    const at = (expected: number) => secondsOf(new TimeLeftTracker().observe(withItems(10_000, 100_000, expected)));
    expect(at(12_220)).toBe(20); // 22.2 s
    expect(at(12_280)).toBe(25); // 22.8 s
    expect(at(15_840)).toBe(60); // 58.4 s
    expect(at(22_340)).toBe(125); // 123.4 s
    expect(secondsOf(new TimeLeftTracker().observe(withItems(20_000, 200_000, 50_630)))).toBe(310); // 306.3 s
  });

  it("uses the rate of the last 10 s once the window has data", () => {
    // 100 s at 500/s, then 10 s at 1,500/s, of 150,000 items.
    // The overall rate (590/s) says 144 s left; the window (1,500/s) says 57 s.
    const t = new TimeLeftTracker();
    feed(t, 0, 100_000, 0, 500, 150_000);
    let last: TimeLeft = { kind: "none" };
    feed(t, 100_000, 110_000, 50_000, 1500, 150_000, "last_scan", (_, l) => (last = l));
    expect(last.kind).toBe("left");
    expect(secondsOf(last)!).toBeLessThanOrEqual(60);
    expect(secondsOf(last)!).toBeGreaterThanOrEqual(50);
  });

  describe("slow part…", () => {
    /** Steady 1,000/s to 60 s (100 s left of 160,000), then the given rate for the given time. */
    function slow(perSecond: number, forMs: number) {
      const t = new TimeLeftTracker();
      feed(t, 0, 60_000, 0, 1000, 160_000);
      const seen: { t: number; left: TimeLeft }[] = [];
      feed(t, 60_000, 60_000 + forMs, 60_000, perSecond, 160_000, "last_scan", (ms, left) => seen.push({ t: ms, left }));
      return { t, seen };
    }

    it("shows no number when the estimate goes more than one step above the number", () => {
      const { seen } = slow(700, 8000);
      // The number rises by one step at most, then the text has no number.
      const numbers = seen.filter((x) => x.left.kind === "left").map((x) => secondsOf(x.left)!);
      expect(numbers.length).toBeGreaterThan(0);
      expect(Math.max(...numbers)).toBeLessThanOrEqual(105);
      expect(seen[seen.length - 1]!.left).toEqual({ kind: "slow" });
      expect(timeLeftText({ kind: "slow" })).toBe("slow part…");
    });

    it("brings a number back once, with the new value, when the estimate stays steady for 5 s", () => {
      const { seen } = slow(700, 30_000);
      const kinds = seen.map((x) => x.left.kind);
      const back = kinds.findIndex((k, i) => i > 0 && k === "left" && kinds[i - 1] === "slow");
      expect(back).toBeGreaterThan(0);
      // The window needs 10 s to settle at the new rate, then 5 s of steady estimate.
      const slowSince = seen.find((x) => x.left.kind === "slow")!.t;
      expect(seen[back]!.t - slowSince).toBeGreaterThanOrEqual(5000);
      expect(seen[back]!.t - slowSince).toBeLessThanOrEqual(20_000);
      // About 143 s left at 700/s: far above the 100 s before.
      expect(secondsOf(seen[back]!.left)!).toBeGreaterThan(120);
      // After that it counts down and stays a number.
      expect(kinds.slice(back).every((k) => k === "left")).toBe(true);
      expect(secondsOf(seen[seen.length - 1]!.left)!).toBeLessThan(secondsOf(seen[back]!.left)!);
    });

    it("brings the number back at once when the estimate falls to the last number or below", () => {
      const { t, seen } = slow(700, 8000);
      expect(seen[seen.length - 1]!.left.kind).toBe("slow");
      const shown = secondsOf(seen.filter((x) => x.left.kind === "left").pop()!.left)!;
      // A burst of items: the estimate is far under the number.
      const items = 60_000 + 700 * 8 + 60_000;
      const back = t.observe(withItems(items, 68_250, 160_000));
      expect(back.kind).toBe("left");
      expect(secondsOf(back)!).toBeLessThan(shown);
    });

    it("never rises by more than one step over the lowest number", () => {
      const t = new TimeLeftTracker();
      const numbers: number[] = [];
      // 1,000/s for 60 s, then a rate that wobbles between 600 and 1,400/s.
      let items = feed(t, 0, 60_000, 0, 1000, 160_000);
      for (let ms = 60_250, i = 0; ms <= 90_000; ms += 250, i++) {
        items += (i % 40 < 20 ? 600 : 1400) / 4;
        const l = t.observe(withItems(Math.round(items), ms, 160_000));
        if (l.kind === "left") numbers.push(l.seconds);
      }
      let floor = Infinity;
      for (const n of numbers) {
        floor = Math.min(floor, n);
        expect(n).toBeLessThanOrEqual(floor + 5);
      }
    });
  });

  it("says roughly for the used nodes of a volume and about for the last scan", () => {
    const volume = new TimeLeftTracker().observe(withItems(1000, 10_000, 3500, "volume"));
    const last = new TimeLeftTracker().observe(withItems(1000, 10_000, 3500, "last_scan"));
    expect(timeLeftText(volume)).toBe("roughly 0:25 left");
    expect(timeLeftText(last)).toBe("about 0:25 left");
    expect(timeLeftText({ kind: "left", seconds: 3_750, rough: false })).toBe("about 1:02:30 left");
    expect(timeLeftText({ kind: "finishing" })).toBe("finishing…");
    expect(timeLeftText({ kind: "none" })).toBeNull();
  });

  describe("finishing…", () => {
    it("above 90 % of the estimate, and it stays", () => {
      const t = new TimeLeftTracker();
      expect(t.observe(withItems(8900, 100_000, 10_000)).kind).toBe("left");
      expect(t.observe(withItems(9100, 101_000, 10_000))).toEqual({ kind: "finishing" });
      // A larger estimate of the same scan does not bring the number back.
      expect(t.observe(withItems(9200, 102_000, 100_000))).toEqual({ kind: "finishing" });
    });

    it("when the items pass the estimate", () => {
      expect(new TimeLeftTracker().observe(withItems(5000, 10_000, 1000))).toEqual({ kind: "finishing" });
      expect(new TimeLeftTracker().observe(withItems(1000, 10_000, 1000))).toEqual({ kind: "finishing" });
    });

    it("when the time left is more than 3 times the elapsed time", () => {
      // 10,000 items in 100 s; 90,000 more take 900 s.
      expect(new TimeLeftTracker().observe(withItems(10_000, 100_000, 100_000))).toEqual({ kind: "finishing" });
      // In the first minute the rule is off: 100 items in 10 s, 9,900 more take 990 s.
      expect(new TimeLeftTracker().observe(withItems(100, 10_000, 10_000))).toEqual({ kind: "left", seconds: 990, rough: false });
      // The scan stops: no item in the window (after the first minute).
      const t = new TimeLeftTracker();
      feed(t, 0, 60_000, 0, 1000, 160_000);
      let last: TimeLeft = { kind: "none" };
      for (let ms = 60_250; ms <= 80_000; ms += 250) last = t.observe(withItems(60_000, ms, 160_000));
      expect(last).toEqual({ kind: "finishing" });
    });

    it("when the time left is under 2.5 s", () => {
      expect(new TimeLeftTracker().observe(withItems(8_900, 10_000, 8_902))).toEqual({ kind: "finishing" });
    });

    it("when the number stands still for 10 s", () => {
      const t = new TimeLeftTracker();
      feed(t, 0, 60_000, 0, 1000, 10_000_000);
      // The estimate moves with the scan: 100 s left at every poll.
      const shown: { t: number; left: TimeLeft }[] = [];
      let items = 60_000;
      for (let ms = 60_250; ms <= 90_000; ms += 250) {
        items += 250;
        shown.push({ t: ms, left: t.observe(withItems(items, ms, items + 100_000)) });
      }
      expect(shown[0]!.left).toEqual({ kind: "left", seconds: 100, rough: false });
      const first = shown.find((x) => x.left.kind === "finishing")!;
      expect(first.t - shown[0]!.t).toBeGreaterThan(10_000);
      expect(first.t - shown[0]!.t).toBeLessThanOrEqual(10_500);
      expect(shown.filter((x) => x.t >= first.t).every((x) => x.left.kind === "finishing")).toBe(true);
    });

    it("starts again with a new scan", () => {
      const t = new TimeLeftTracker();
      expect(t.observe(withItems(5000, 10_000, 1000)).kind).toBe("finishing");
      // The clock went back: a new scan.
      expect(t.observe(withItems(10, 1_000, 1000))).toEqual({ kind: "none" });
      expect(t.observe(withItems(1000, 10_000, 3500)).kind).toBe("left");
      // The scan ends: nothing to show, and the next scan is new again.
      expect(t.observe(status({ state: "ready", scanning: null }))).toEqual({ kind: "none" });
    });
  });

  it("replays a real whole-disk scan: the text changes at least every 10 s, or says finishing", () => {
    // 13.68 M expected (the volume). 11.23 M items at 156 s (72,000/s), then 25,000/s until 206 s.
    const expected = 13_675_228;
    const t = new TimeLeftTracker();
    const texts: { t: number; text: string }[] = [];
    const record = (ms: number, left: TimeLeft) => {
      const text = timeLeftText(left) ?? "";
      if (texts.length === 0 || texts[texts.length - 1]!.text !== text) texts.push({ t: ms, text });
    };
    const items = feed(t, 0, 156_000, 0, 11_230_000 / 156, expected, "volume", record);
    expect(items).toBe(11_230_000);
    feed(t, 156_000, 206_000, items, 25_000, expected, "volume", record);
    // The sequence of the shown texts.
    expect(texts.map((x) => `${x.t / 1000}s ${x.text}`)).toMatchInlineSnapshot(`
      [
        "0.25s ",
        "3s roughly 3:05 left",
        "7.5s roughly 3:00 left",
        "12.5s roughly 2:55 left",
        "17.5s roughly 2:50 left",
        "22.5s roughly 2:45 left",
        "27.5s roughly 2:40 left",
        "32.5s roughly 2:35 left",
        "37.5s roughly 2:30 left",
        "42.5s roughly 2:25 left",
        "47.5s roughly 2:20 left",
        "52.5s roughly 2:15 left",
        "57.5s roughly 2:10 left",
        "62.5s roughly 2:05 left",
        "67.5s roughly 2:00 left",
        "72.5s roughly 1:55 left",
        "77.5s roughly 1:50 left",
        "82.5s roughly 1:45 left",
        "87.5s roughly 1:40 left",
        "92.5s roughly 1:35 left",
        "97.5s roughly 1:30 left",
        "102.5s roughly 1:25 left",
        "107.5s roughly 1:20 left",
        "112.5s roughly 1:15 left",
        "117.5s roughly 1:10 left",
        "122.5s roughly 1:05 left",
        "127.5s roughly 1:00 left",
        "132.5s roughly 0:55 left",
        "137.5s roughly 0:50 left",
        "142.5s roughly 0:45 left",
        "147.5s roughly 0:40 left",
        "152.5s roughly 0:35 left",
        "157.75s roughly 0:40 left",
        "159.75s slow part…",
        "171s roughly 1:25 left",
        "171.5s roughly 1:20 left",
        "176.5s roughly 1:15 left",
        "181.5s roughly 1:10 left",
        "186.5s roughly 1:05 left",
        "191.5s roughly 1:00 left",
        "196.5s roughly 0:55 left",
        "199.25s finishing…",
      ]
    `);
    checkShown(texts, 206_000);
    expect(texts.every((x) => x.text === "" || /^(roughly|slow|finishing)/.test(x.text))).toBe(true);
  });

  it("replays a near-stall: 8,000 items/s for 60 s, then 40,000/s", () => {
    // The old overall-rate formula held "0:35" for about a minute in this scan.
    const expected = 13_675_228;
    const t = new TimeLeftTracker();
    const texts: { t: number; text: string }[] = [];
    const record = (ms: number, left: TimeLeft) => {
      const text = timeLeftText(left) ?? "";
      if (texts.length === 0 || texts[texts.length - 1]!.text !== text) texts.push({ t: ms, text });
    };
    let items = feed(t, 0, 156_000, 0, 11_230_000 / 156, expected, "volume", record);
    items = feed(t, 156_000, 216_000, items, 8_000, expected, "volume", record);
    items = feed(t, 216_000, 216_000 + (12_510_000 - items) / 40, items, 40_000, expected, "volume", record);
    const end = 216_000 + (12_510_000 - 11_710_000) / 40;
    expect(texts.map((x) => `${x.t / 1000}s ${x.text}`)).toMatchInlineSnapshot(`
      [
        "0.25s ",
        "3s roughly 3:05 left",
        "7.5s roughly 3:00 left",
        "12.5s roughly 2:55 left",
        "17.5s roughly 2:50 left",
        "22.5s roughly 2:45 left",
        "27.5s roughly 2:40 left",
        "32.5s roughly 2:35 left",
        "37.5s roughly 2:30 left",
        "42.5s roughly 2:25 left",
        "47.5s roughly 2:20 left",
        "52.5s roughly 2:15 left",
        "57.5s roughly 2:10 left",
        "62.5s roughly 2:05 left",
        "67.5s roughly 2:00 left",
        "72.5s roughly 1:55 left",
        "77.5s roughly 1:50 left",
        "82.5s roughly 1:45 left",
        "87.5s roughly 1:40 left",
        "92.5s roughly 1:35 left",
        "97.5s roughly 1:30 left",
        "102.5s roughly 1:25 left",
        "107.5s roughly 1:20 left",
        "112.5s roughly 1:15 left",
        "117.5s roughly 1:10 left",
        "122.5s roughly 1:05 left",
        "127.5s roughly 1:00 left",
        "132.5s roughly 0:55 left",
        "137.5s roughly 0:50 left",
        "142.5s roughly 0:45 left",
        "147.5s roughly 0:40 left",
        "152.5s roughly 0:35 left",
        "157.25s roughly 0:40 left",
        "158.5s slow part…",
        "171s roughly 4:50 left",
        "174.25s roughly 4:45 left",
        "179.25s roughly 4:40 left",
        "184.25s roughly 4:35 left",
        "189.25s roughly 4:30 left",
        "194.25s roughly 4:25 left",
        "199.25s roughly 4:20 left",
        "204.25s roughly 4:15 left",
        "209.25s roughly 4:10 left",
        "214.25s roughly 4:05 left",
        "216.25s roughly 3:40 left",
        "216.5s roughly 3:25 left",
        "216.75s roughly 3:05 left",
        "217s roughly 2:50 left",
        "217.25s roughly 2:40 left",
        "217.5s roughly 2:30 left",
        "217.75s roughly 2:20 left",
        "218s roughly 2:10 left",
        "218.25s roughly 2:05 left",
        "218.5s roughly 1:55 left",
        "218.75s roughly 1:50 left",
        "219s roughly 1:45 left",
        "219.25s roughly 1:40 left",
        "219.5s roughly 1:35 left",
        "219.75s roughly 1:30 left",
        "220s roughly 1:25 left",
        "220.5s roughly 1:20 left",
        "220.75s roughly 1:15 left",
        "221.25s roughly 1:10 left",
        "221.75s roughly 1:05 left",
        "222.25s roughly 1:00 left",
        "222.75s roughly 0:55 left",
        "223.5s roughly 0:50 left",
        "224.5s roughly 0:45 left",
        "225.25s roughly 0:40 left",
        "227.75s roughly 0:35 left",
        "231s finishing…",
      ]
    `);
    checkShown(texts, end);
    // The slow part says so, and the number that comes back is the honest, larger one.
    const slowAt = texts.findIndex((x) => x.text === "slow part…");
    expect(slowAt).toBeGreaterThan(0);
    expect(texts[slowAt]!.t).toBeGreaterThan(156_000);
    const back = texts[slowAt + 1]!;
    expect(back.text).toMatch(/^roughly [3-5]:\d\d left$/);
    expect(back.t).toBeLessThan(216_000);
  });
});

describe("scan text", () => {
  it("gives files, size and elapsed time", () => {
    expect(scanningText(status())).toBe("Scanning… 1,234,567 files · 412 GB · 0:23");
  });

  it("adds the time left that the tracker gives", () => {
    // 4,500,000 items in 30 s; 3,750,000 more take 25 s.
    const s = status({ scanning: scanning(4_459_929, 40_071, 30_000, 8_250_000) });
    expect(scanHasEstimate(s)).toBe(true);
    const left = new TimeLeftTracker().observe(s);
    expect(scanningText(s, left)).toBe("Scanning… 4,459,929 files · 722 GB · 0:30 · about 0:25 left");
    const end = status({ scanning: scanning(8_000_000, 400_000, 60_000, 8_250_000) });
    expect(scanningText(end, new TimeLeftTracker().observe(end))).toBe("Scanning… 8,000,000 files · 722 GB · 1:00 · finishing…");
    const volume = status({ scanning: scanning(4_459_929, 40_071, 30_000, 8_250_000, "volume") });
    expect(scanningText(volume, new TimeLeftTracker().observe(volume))).toContain("· roughly 0:25 left");
  });

  it("has no time left in the first 3 s or without an estimate", () => {
    const early = status({ scanning: scanning(1000, 10, 2_000, 8_250_000) });
    expect(scanHasEstimate(early)).toBe(true);
    expect(scanningText(early, new TimeLeftTracker().observe(early))).toBe("Scanning… 1,000 files · 722 GB · 0:02");
    const none = status({ scanning: scanning(1000, 10, 60_000, null) });
    expect(scanHasEstimate(none)).toBe(false);
    expect(scanningText(none, new TimeLeftTracker().observe(none))).toBe("Scanning… 1,000 files · 722 GB · 1:00");
  });

  it("counts one file in the singular and long scans in hours", () => {
    const one = status({ scanning: { files: 1, dirs: 1, allocated: 0, elapsedMs: 3_725_000 } });
    expect(scanningText(one)).toBe("Scanning… 1 file · Zero bytes · 1:02:05");
  });

  it("is null when no scan runs", () => {
    expect(scanningText(status({ state: "ready", scanning: null }))).toBeNull();
    expect(scanningText(null)).toBeNull();
  });
});

describe("scan error", () => {
  it("gives the reason", () => {
    expect(scanErrorText(status({ state: "failed", scanning: null, error: "Permission denied" }))).toBe(
      "Scan failed: Permission denied",
    );
  });

  it("says plainly that the scan failed when the server gives no reason", () => {
    expect(scanErrorText(status({ state: "failed", scanning: null, error: null }))).toBe("Scan failed.");
    expect(scanErrorText(status({ state: "failed", scanning: null, error: "  " }))).toBe("Scan failed.");
  });

  it("is null when the scan did not fail", () => {
    expect(scanErrorText(status())).toBeNull();
  });
});
