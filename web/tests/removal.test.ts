import { describe, expect, it } from "vitest";
import type { SetDeleteProgress, SetView } from "../src/api/set.ts";
import type { DeleteProgress, NodeInfo } from "../src/api/types.ts";
import type { MapTheme } from "../src/colors/palette.ts";
import { formatFigure as f } from "../src/format/format.ts";
import { bytesOf, guessWidth, plainLine, plateFit, plateLines, plateParts, removalView, shareOf, withSingleDelete, type RemovalPlate } from "../src/model/removal.ts";
import { SetMark } from "../src/model/setmarks.ts";
import { erasedBoxes, inRemoved, nextTweens, paintGonePicture, paintRemoval, removalAt, slotBox, tweenAt, WIPE_MS, wipeParts, type RemovalContext } from "../src/render/removal.ts";
import { initialState, type AppState } from "../src/state/app-state.ts";
import { reviewPhase } from "../src/views/setmodel.ts";
import { sampleLayout } from "./helpers.ts";

// sampleLayout: root 0 (slot 0) with dir 1 (slot 1: files 3, 4 and an "other" block) and file 2 (slot 2); 200 x 100.

const files = (files: number, bytes: number) => ({ files, bytes });

function single(state: DeleteProgress["state"], removed: number, over: Partial<DeleteProgress> = {}): DeleteProgress {
  return {
    state,
    id: 1,
    scanId: 1,
    path: "/r/dir",
    total: files(3, 1000),
    removed: files(state === "done" ? 3 : 1, removed),
    current: null,
    errors: 0,
    messages: [],
    problem: null,
    result: null,
    rescan: false,
    elapsedMs: 0,
    ...over,
  };
}

function base(over: Partial<AppState> = {}): AppState {
  const current = { id: 0, scanId: 1, ancestors: [{ id: 90, name: "/" }] } as unknown as NodeInfo;
  return { ...initialState("light"), layout: sampleLayout(), current, viewport: { width: 800, height: 400, pixelRatio: 1 }, ...over };
}

function withSingle(p: DeleteProgress, over: Partial<AppState> = {}): AppState {
  return base({ deletion: { phase: "removing", name: "dir", path: "/r/dir", progress: p, message: null }, ...over });
}

const member = (path: string, id: number | null, kept: { id: number }[] = []) =>
  ({ entry: id ?? 0, path, id, isDir: true, allocated: 100, files: 2, keptAllocated: 0, changed: null, kept: kept.map((k) => ({ entry: 9, path: `${path}/k`, id: k.id, allocated: 1, files: 1 })) });

function setState(states: [string, string, number][], kept = 0): AppState {
  const set = { scanId: 1, revision: 1, places: 3, present: 3, allocated: 0, files: 0, kept, members: [member("/r/dir", 1, kept ? [{ id: 3 }] : []), member("/r/file", 2), member("/r/far", 77)], warnings: [] } as unknown as SetView;
  const current = states.findIndex(([, state]) => state === "removing");
  const progress: SetDeleteProgress = {
    state: "removing",
    scanId: 1,
    total: { places: states.length, files: 6, bytes: 3000 },
    removed: files(1, 500),
    current: current < 0 ? null : current,
    members: states.map(([path, state, removed]) => ({ path, state: state as never, reason: null, estimate: files(2, 1000), removed: files(1, removed), errors: 0, messages: [] })),
    errors: 0,
    problem: null,
    result: null,
    rescan: false,
    elapsedMs: 0,
  };
  return base({ deleteSet: set, setDeletion: { phase: "removing", progress, message: null } });
}

describe("removalView, single delete", () => {
  it("follows a progress sequence: in work with a growing share, then removed", () => {
    const seq = [0, 250, 600, 1000].map((b) => removalView(withSingle(single("removing", b)), null)!.places[0]!);
    expect(seq.map((p) => [p.slot, p.stage, p.share])).toEqual([
      [1, "removing", 0],
      [1, "removing", 0.25],
      [1, "removing", 0.6],
      [1, "removing", 1],
    ]);
    const done = removalView(withSingle(single("done", 1000)), null)!;
    expect(done.places).toEqual([{ slot: 1, stage: "removed", share: 1, kept: [] }]);
    expect(done.plate).toBeNull();
    expect(done.line).toBeNull();
  });

  it("puts a plate on a place that has room, else a status line", () => {
    const big = removalView(withSingle(single("removing", 250)), null)!;
    expect(big.plate).toEqual({ slot: 1, name: "dir", step: null, done: files(1, 250), total: files(3, 1000), share: 0.25 });
    expect(big.line).toBeNull();
    const small = removalView(withSingle(single("removing", 250), { viewport: { width: 200, height: 100, pixelRatio: 1 } }), null)!;
    expect(small.plate).toBeNull();
    expect(small.line).toBe(`Deleting dir · ${f(250)} of ${f(1000)}`);
  });

  it("has only the status line when the place is not on the map", () => {
    const v = removalView(withSingle(single("removing", 250, { id: 555 })), null)!;
    expect(v.places).toEqual([]);
    expect(v.line).toMatch(/^Deleting dir · /);
  });

  it("uses the whole map for the shown folder or a folder above it", () => {
    expect(removalView(withSingle(single("removing", 100, { id: 0 })), null)!.places[0]!.slot).toBe(0);
    expect(removalView(withSingle(single("removing", 100, { id: 90 })), null)!.places[0]!.slot).toBe(0);
  });

  it("is null for another tree, a failed or a cancelled delete, and while confirming", () => {
    expect(removalView(withSingle(single("removing", 100, { scanId: 2 })), null)).toBeNull();
    expect(removalView(withSingle(single("failed", 100)), null)).toBeNull();
    expect(removalView(withSingle(single("cancelled", 0)), null)).toBeNull();
    expect(removalView(withSingle(single("confirming", 0)), null)).toBeNull();
    expect(removalView(base(), null)).toBeNull();
  });

  it("marks the place of a single delete as in the set, so the map hatches it, and only while it removes", () => {
    const marks = withSingleDelete(withSingle(single("removing", 100)), null)!;
    expect([...marks]).toEqual([0, SetMark.In, 0, SetMark.In, SetMark.In, SetMark.In]);
    const set = new Uint8Array([0, 0, SetMark.In, SetMark.Kept, 0, 0]);
    expect([...withSingleDelete(withSingle(single("done", 1000)), set)!]).toEqual([0, SetMark.In, SetMark.In, SetMark.In, SetMark.In, SetMark.In]);
    expect([...set]).toEqual([0, 0, SetMark.In, SetMark.Kept, 0, 0]);
    expect(withSingleDelete(withSingle(single("failed", 100)), set)).toBe(set);
    expect(withSingleDelete(withSingle(single("removing", 100, { id: 555 })), null)).toBeNull();
  });

  it("shares by bytes, by files when the place has no bytes", () => {
    expect(shareOf(files(1, 50), files(4, 100))).toBe(0.5);
    expect(shareOf(files(1, 0), files(4, 0))).toBe(0.25);
    expect(shareOf(files(0, 0), files(0, 0))).toBe(0);
    expect(shareOf(files(9, 900), files(4, 100))).toBe(1);
  });
});

describe("removalView, set delete", () => {
  it("uses the current item's position even when the last item was skipped before confirmation", () => {
    const state = setState([["/r/dir", "removing", 500], ["/r/file", "waiting", 0], ["/r/far", "skipped", 0]]);
    const review = state.setDeletion!;
    expect(review.progress!.current).toBe(0);
    expect(reviewPhase(review).text).toContain("Deleting item 1 of 3:");
    expect(removalView(state, null)!.plate!.step).toEqual({ at: 1, of: 3 });
    const narrow = { ...state, viewport: { width: 200, height: 100, pixelRatio: 1 } };
    expect(removalView(narrow, null)!.line).toContain("item 1 of 3");
    // The first update can precede assignment of the current member.
    review.progress!.current = null;
    review.progress!.members[0]!.state = "waiting";
    expect(reviewPhase(review).text).toContain("Deleting item 1 of 3:");
  });

  it("gives each place on the map its stage; skipped, failed and not reached places keep their look", () => {
    const v = removalView(setState([["/r/dir", "removed", 1000], ["/r/file", "removing", 400], ["/r/far", "waiting", 0]]), null)!;
    expect(v.places.map((p) => [p.slot, p.stage, p.share])).toEqual([
      [1, "removed", 1],
      [2, "removing", 0.4],
    ]);
    expect(v.plate).toMatchObject({ slot: 2, name: "file", step: { at: 2, of: 3 }, done: files(1, 400), total: files(2, 1000) });
    expect(v.line).toBeNull();
    const narrow = removalView({ ...setState([["/r/dir", "removed", 1000], ["/r/file", "removing", 400]]), viewport: { width: 200, height: 100, pixelRatio: 1 } }, null)!;
    expect(narrow.line).toBe(`Deleting file · item 2 of 2 · ${f(400)} of ${f(1000)}`);
    const w = removalView(setState([["/r/dir", "skipped", 0], ["/r/file", "failed", 10], ["/r/far", "not_reached", 0]]), null)!;
    expect(w.places).toEqual([]);
  });

  it("names the item k of n on the plate", () => {
    const s = setState([["/r/dir", "removing", 500], ["/r/file", "waiting", 0], ["/r/far", "waiting", 0]]);
    const v = removalView(s, null)!;
    expect(v.plate).toMatchObject({ slot: 1, name: "dir", step: { at: 1, of: 3 } });
    expect(plateLines(v.plate!, 1000, guessWidth)!.map(plainLine)).toEqual([`item 1 of 3 · 1 of 2 files · ${f(500)} of ${f(1000)}`]);
    expect(v.places.map((p) => p.stage)).toEqual(["removing", "waiting"]);
  });

  it("lists the kept blocks inside a place", () => {
    const marks = new Uint8Array([0, SetMark.In, 0, SetMark.Kept, SetMark.In, SetMark.In]);
    const v = removalView(setState([["/r/dir", "removed", 1000], ["/r/file", "waiting", 0], ["/r/far", "waiting", 0]], 1), marks)!;
    expect(v.places[0]!.kept).toEqual([3]);
  });

  it("is null when the set view is of another tree", () => {
    const s = setState([["/r/dir", "removing", 1]]);
    expect(removalView({ ...s, deleteSet: { ...s.deleteSet!, scanId: 2 } }, null)).toBeNull();
  });
});

describe("motion of the erased part", () => {
  const place = (share: number) => ({ slot: 1, stage: "removing" as const, share, kept: [] });

  it("moves to a new share in WIPE_MS, eased", () => {
    const first = nextTweens(new Map(), [place(0.2)], 0, false);
    expect(tweenAt(first.get(1)!, 0)).toBe(0.2);
    const second = nextTweens(first, [place(0.6)], 10, false);
    const t = second.get(1)!;
    expect(tweenAt(t, 10)).toBeCloseTo(0.2);
    const mid = tweenAt(t, 10 + WIPE_MS / 2);
    expect(mid).toBeGreaterThan(0.4);
    expect(mid).toBeLessThan(0.6);
    expect(tweenAt(t, 10 + WIPE_MS)).toBeCloseTo(0.6);
  });

  it("jumps with reduced motion", () => {
    const first = nextTweens(new Map(), [place(0.2)], 0, true);
    const second = nextTweens(first, [place(0.6)], 10, true);
    expect(tweenAt(second.get(1)!, 10)).toBe(0.6);
  });
});

describe("paintRemoval", () => {
  const theme = { paper: "PAPER", overprint: "RED", ink: (a: number) => `ink${a}`, paperAlpha: (a: number) => `paper${a}` } as unknown as MapTheme;

  function fake() {
    const calls: string[] = [];
    const ctx: RemovalContext = {
      fillStyle: "",
      strokeStyle: "",
      lineWidth: 0,
      setTransform: () => undefined,
      fillRect(x, y, w, h) {
        calls.push(`fill ${String(this.fillStyle)} ${x},${y},${w},${h}`);
      },
      clearRect: (x, y, w, h) => calls.push(`clear ${x},${y},${w},${h}`),
      strokeRect(x, y, w, h) {
        calls.push(`stroke ${String(this.strokeStyle)} ${this.lineWidth} ${x},${y},${w},${h}`);
      },
      createLinearGradient: (x0, y0, x1, y1) => {
        const stops: string[] = [];
        return { addColorStop: (_: number, c: string) => stops.push(c), toString: () => `grad(${x0},${y0}->${x1},${y1} ${stops.join(">")})` } as unknown as CanvasGradient;
      },
      drawImage: (_img: CanvasImageSource, sx: number, sy: number, sw: number, sh: number, dx: number, dy: number, dw: number, dh: number) =>
        calls.push(`image ${sx},${sy},${sw},${sh} -> ${dx},${dy},${dw},${dh}`),
    } as RemovalContext;
    return { ctx, calls };
  }
  const scale = { kx: 1, ky: 1, ratio: 1 };

  it("erases the share from the left of a wide place and frames it in red", () => {
    const { ctx, calls } = fake();
    paintRemoval(ctx, sampleLayout(), [{ slot: 1, stage: "removing", share: 0.25, kept: [] }], (p) => p.share, theme, scale);
    // Slot 1: x 2, y 16, 120 x 82.
    expect(calls).toEqual([
      "fill PAPER 2,16,30,82",
      "fill ink0.05 2,16,30,82",
      // The soft edge over the rest, 20 px: the paper and the tone fade out.
      "fill grad(32,16->52,16 paper0.8>paper0) 32,16,20,82",
      "fill grad(32,16->52,16 ink0.04>ink0) 32,16,20,82",
      "stroke paper0.9 4 3,17,118,80",
      "stroke RED 2 3,17,118,80",
    ]);
  });

  it("copies the erased part from the picture of the place when there is one", () => {
    const { ctx, calls } = fake();
    paintRemoval(ctx, sampleLayout(), [{ slot: 1, stage: "removing", share: 0.25, kept: [] }], (p) => p.share, theme, scale, () => ({}) as CanvasImageSource);
    expect(calls[0]).toBe("image 0,0,30,82 -> 2,16,30,82");
  });

  it("erases a removed place whole with a faint outline, and cuts out kept blocks", () => {
    const { ctx, calls } = fake();
    paintRemoval(ctx, sampleLayout(), [{ slot: 1, stage: "removed", share: 1, kept: [3] }], (p) => p.share, theme, scale);
    expect(calls).toEqual([
      "fill PAPER 2,16,120,82",
      "fill ink0.05 2,16,120,82",
      "fill ink0.22 2,16,120,1",
      "fill ink0.22 2,97,120,1",
      "fill ink0.22 2,16,1,82",
      "fill ink0.22 121,16,1,82",
      "clear 4,32,60,64",
    ]);
  });

  it("draws nothing for a waiting place, and only the edge and the frame for a place in work at 0", () => {
    const { ctx, calls } = fake();
    paintRemoval(ctx, sampleLayout(), [{ slot: 2, stage: "waiting", share: 0, kept: [] }], (p) => p.share, theme, scale);
    expect(calls).toEqual([]);
    // Slot 2 is tall (76 x 82): the edge runs down from its top.
    paintRemoval(ctx, sampleLayout(), [{ slot: 2, stage: "removing", share: 0, kept: [] }], (p) => p.share, theme, scale);
    expect(calls.filter((c) => c.startsWith("fill")).map((c) => c.replace(/ [^ ]+$/, ""))).toEqual([
      "fill grad(122,16->122,36 paper0.8>paper0)",
      "fill grad(122,16->122,36 ink0.04>ink0)",
    ]);
  });

  it("keeps the old block lines of a place as a faint trace in its picture", () => {
    const rects: string[] = [];
    const g = { fillStyle: "", fillRect: (x: number, y: number, w: number, h: number) => rects.push(`fill ${g.fillStyle} ${x},${y},${w},${h}`), beginPath: () => rects.push(`path ${g.fillStyle}`), rect: (x: number, y: number, w: number, h: number) => rects.push(`${x},${y},${w},${h}`), fill: () => undefined };
    const box = slotBox(sampleLayout(), 1, 1, 1);
    paintGonePicture(g, sampleLayout(), 1, box, theme, scale);
    // Children 3, 4 and the small items of slot 1: their top and left edges, relative to the box at 2, 16.
    expect(rects).toEqual([
      "fill PAPER 0,0,120,82",
      "fill ink0.05 0,0,120,82",
      "path ink0.12",
      "path ink0.24",
      "2,16,60,1", "2,16,1,64",
      "62,16,40,1", "62,16,1,64",
      "102,16,16,1", "102,16,1,64",
    ]);
  });

  it("wipes a tall place from the top", () => {
    expect(wipeParts({ x: 0, y: 0, w: 10, h: 40 }, 0.5)).toEqual({ gone: { x: 0, y: 0, w: 10, h: 20 }, rest: { x: 0, y: 20, w: 10, h: 20 } });
  });

  it("rounds a slot to device pixels as the map does", () => {
    expect(slotBox(sampleLayout(), 1, 2, 2)).toEqual({ x: 4, y: 32, w: 240, h: 164 });
  });

  it("finds the region names inside removed places", () => {
    const layout = sampleLayout();
    const places = [{ slot: 1, stage: "removed" as const, share: 1, kept: [] }];
    expect([...inRemoved(layout, places, [1, 2, 3])]).toEqual([1, 3]);
    expect([...inRemoved(layout, [{ ...places[0]!, stage: "removing" }], [1, 3])]).toEqual([]);
  });
});

describe("what a running delete did at a point", () => {
  // Slot 1: x 2, y 16, 120 x 82 (wide); slot 3 inside it: x 4, y 32, 60 x 64.
  const working = (share: number, kept: number[] = []) => [{ slot: 1, stage: "removing" as const, share, kept }];

  it("is erased left of the wipe line of a wide item, working right of it, nothing outside", () => {
    const layout = sampleLayout();
    expect(removalAt(layout, working(0.5), 10, 50)).toBe("erased");
    expect(removalAt(layout, working(0.5), 61.9, 50)).toBe("erased");
    expect(removalAt(layout, working(0.5), 62.1, 50)).toBe("working");
    expect(removalAt(layout, working(0.5), 150, 50)).toBeNull();
    expect(removalAt(layout, working(0), 10, 50)).toBe("working");
  });

  it("is erased all over a removed item, nothing on a waiting one, nothing on a kept block", () => {
    const layout = sampleLayout();
    expect(removalAt(layout, [{ slot: 1, stage: "removed", share: 1, kept: [] }], 110, 90)).toBe("erased");
    expect(removalAt(layout, [{ slot: 1, stage: "waiting", share: 0, kept: [] }], 10, 50)).toBeNull();
    expect(removalAt(layout, working(0.9, [3]), 10, 50)).toBeNull();
    expect(removalAt(layout, working(0.9, [3]), 80, 50)).toBe("erased");
  });

  it("wipes a tall item from the top", () => {
    const layout = sampleLayout();
    const tall = [{ slot: 2, stage: "removing" as const, share: 0.5, kept: [] }];
    expect(removalAt(layout, tall, 150, 20)).toBe("erased");
    expect(removalAt(layout, tall, 150, 90)).toBe("working");
  });

  it("gives the erased boxes with the kept blocks cut to them, for the marks to keep out of", () => {
    const layout = sampleLayout();
    expect(erasedBoxes(layout, working(0.25, [3]))).toEqual([{ box: { x: 2, y: 16, w: 30, h: 82 }, kept: [{ x: 4, y: 32, w: 28, h: 64 }] }]);
    expect(erasedBoxes(layout, working(0))).toEqual([]);
    expect(erasedBoxes(layout, [{ slot: 1, stage: "waiting", share: 0, kept: [] }])).toEqual([]);
  });
});

describe("the plate text", () => {
  const big: RemovalPlate = {
    slot: 1,
    name: "MonorepoBazel",
    step: { at: 1, of: 14 },
    done: files(1_037_705, 164e9),
    total: files(1_996_895, 172e9),
    share: 0.5,
  };
  const em = (t: string) => t.length * 7;

  it("says item k of n, files and bytes, never place", () => {
    const lines = plateLines(big, 2000, em)!.map(plainLine);
    expect(lines).toEqual([`item 1 of 14 · 1,037,705 of 1,996,895 files · ${f(164e9)} of ${f(172e9)}`]);
    expect(lines.join(" ")).not.toMatch(/place/);
    expect(plateLines({ ...big, step: null }, 2000, em)!.map(plainLine)).toEqual([`1,037,705 of 1,996,895 files · ${f(164e9)} of ${f(172e9)}`]);
  });

  it("wraps at the dots in a planned order, never inside a part, and shortens a part only when it alone is too wide", () => {
    const at = (w: number) => plateLines(big, w, em)?.map(plainLine) ?? null;
    expect(at(320)).toEqual(["item 1 of 14 · 1,037,705 of 1,996,895 files", `${f(164e9)} of ${f(172e9)}`]);
    expect(at(220)).toEqual(["item 1 of 14", "1,037,705 of 1,996,895 files", `${f(164e9)} of ${f(172e9)}`]);
    expect(at(150)).toEqual(["item 1 of 14", "1,037,705 files", `${f(164e9)} of ${f(172e9)}`]);
    expect(at(60)).toBeNull();
    for (const w of [60, 90, 150, 220, 320, 500, 2000]) for (const line of at(w) ?? []) expect(line).not.toMatch(/…/);
  });

  it("keeps the width of the figures that grow: the done figure reserves the total", () => {
    const parts = plateParts(big);
    expect(parts[1]!.full[0]).toEqual({ text: "1,037,705", reserve: "1,996,895" });
    expect(parts[2]!.full[0]!.reserve).toBe(`0.00${f(172e9).replace(/^[\d.]+/, "").replace("GB", "MB")}`);
    const early = plateLines({ ...big, done: files(7, 9e6) }, 2000, em)!;
    const late = plateLines(big, 2000, em)!;
    const width = (l: typeof early) => l[0]!.reduce((w, s) => w + Math.max(em(s.text), s.reserve ? em(s.reserve) : 0), 0);
    expect(width(early)).toBe(width(late));
  });

  it("fits the plate in a block only with its whole height, else the status line takes the text", () => {
    expect(plateFit(big, { w: 800, h: 100 }, (t) => t.length * 5)?.lines.length).toBe(1);
    expect(plateFit(big, { w: 800, h: 100 }, em)?.lines.length).toBe(2);
    expect(plateFit(big, { w: 300, h: 140 }, em)?.lines.length).toBe(3);
    expect(plateFit(big, { w: 300, h: 80 }, em)).toBeNull();
    expect(plateFit(big, { w: 90, h: 400 }, em)).toBeNull();
  });
});

describe("the status line of a delete without a plate", () => {
  it("is short: the bytes with one unit when both have it, never the file counts", () => {
    expect(bytesOf(31.3e9, 58.3e9)).toBe(`31.3 of ${f(58.3e9)}`);
    expect(bytesOf(512e6, 58.3e9)).toBe(`${f(512e6)} of ${f(58.3e9)}`);
  });
});
