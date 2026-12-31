import { describe, expect, it } from "vitest";
import { CALM_DEFAULTS, calmStep, createCalmState, squarifyLayout, type CalmFrame, type CalmItem, type CalmRect } from "../src/model/calmlayout.ts";

const W = CALM_DEFAULTS.W;
const H = CALM_DEFAULTS.H;

function rng(seed: number): () => number {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

const pareto = (r: () => number, a: number) => Math.pow(1 - r() * 0.98, -1 / a);

interface Scenario {
  name: string;
  steps: CalmItem[][];
  freezeAt: number;
}

/** A scan: folders and their children grow in over time, a few vanish; then the sizes stop. */
function scanScenario(seed: number, tops: number, known = false): Scenario {
  const r = rng(seed);
  const S = 60;
  const plan = Array.from({ length: tops }, (_, i) => {
    const size = pareto(r, 1.1);
    const n = Math.round(Math.exp(Math.log(5) + r() * (Math.log(120) - Math.log(5))));
    const start = i < 4 ? 0 : r() * S * 0.6;
    const dur = 3 + r() * 20;
    const ch = Array.from({ length: n }, (_, j) => ({ id: `c${j}`, w: pareto(r, 1), a: start + r() * dur, e: 0 }));
    const sum = ch.reduce((s, c) => s + c.w, 0);
    for (const c of ch) {
      c.w *= size / sum;
      c.e = c.a + 1 + r() * 5;
    }
    return { id: `f${i}`, ch, gone: r() < 0.08 ? Math.floor(S * 0.5) : Infinity };
  });
  const ramp = (x: number) => (x <= 0 ? 0 : x >= 1 ? 1 : x);
  const at = (k: number): CalmItem[] =>
    plan
      .filter((t) => k < t.gone)
      .map((t) => ({ id: t.id, children: t.ch.map((c) => ({ id: c.id, size: c.w * ramp((k - c.a) / (c.e - c.a)) })).filter((c) => c.size > 0) }))
      .filter((t) => t.children.length > 0);
  const steps: CalmItem[][] = [];
  for (let k = 1; k <= S; k++) steps.push(at(k));
  if (known) {
    const sum = (s: CalmItem[]) => s.reduce((q, t) => q + t.children!.reduce((p, c) => p + c.size, 0), 0);
    const cap = Math.max(...steps.map(sum));
    for (const s of steps) if (cap - sum(s) > cap * 1e-6) s.push({ id: "~", size: cap - sum(s) });
  }
  for (let k = 0; k < 30; k++) steps.push(steps[S - 1]!);
  return { name: `scan ${seed} x ${tops}${known ? " known" : ""}`, steps, freezeAt: S };
}

/** A rescan: the first step is the whole tree before; sizes drift, one folder goes, one comes. */
function rescanScenario(seed: number): Scenario {
  const r = rng(seed);
  const tops = Array.from({ length: 20 }, (_, i) => ({
    id: `f${i}`,
    ch: Array.from({ length: 3 + Math.floor(r() * 40) }, (_, j) => ({ id: `c${j}`, size: pareto(r, 1), drift: 0.7 + r() * 0.6 })),
  }));
  const steps: CalmItem[][] = [];
  for (let k = 0; k <= 20; k++) {
    const x = Math.min(1, k / 15);
    const s: CalmItem[] = tops.filter((t, i) => !(i === 1 && k >= 6)).map((t) => ({ id: t.id, children: t.ch.map((c) => ({ id: c.id, size: c.size * (1 + (c.drift - 1) * x) })) }));
    if (k >= 8) s.push({ id: "new", children: [{ id: "a", size: 2 * Math.min(1, (k - 7) / 3) }, { id: "b", size: 1 }] });
    steps.push(s);
  }
  for (let k = 0; k < 30; k++) steps.push(steps[20]!);
  return { name: `rescan ${seed}`, steps, freezeAt: 21 };
}

function run(sc: Scenario, extra = 0): CalmFrame[] {
  const st = createCalmState();
  const frames = sc.steps.map((s) => calmStep(st, s));
  for (let k = 0; k < extra; k++) frames.push(calmStep(st, sc.steps.at(-1)!));
  return frames;
}

/** Areas sum to the sheet and no two rects overlap. */
function tilingError(frame: CalmFrame): string | null {
  let area = 0;
  const rs = frame.rects.filter((r) => r.w > 1e-9 && r.h > 1e-9);
  for (const r of rs) {
    area += r.w * r.h;
    if (r.x < -1e-6 || r.y < -1e-6 || r.x + r.w > W + 1e-6 || r.y + r.h > H + 1e-6) return `outside the sheet: ${r.key}`;
  }
  if (rs.length > 0 && Math.abs(area - W * H) > 1e-3) return `area sum ${area} != ${W * H}`;
  const s = rs.slice().sort((a, b) => a.x - b.x);
  for (let i = 0; i < s.length; i++) {
    const a = s[i]!;
    for (let j = i + 1; j < s.length && s[j]!.x < a.x + a.w - 1e-6; j++) {
      const b = s[j]!;
      if (Math.min(a.y + a.h, b.y + b.h) - Math.max(a.y, b.y) > 1e-6 && Math.min(a.x + a.w, b.x + b.w) - Math.max(a.x, b.x) > 1e-6) return `overlap: ${a.key} and ${b.key}`;
    }
  }
  return null;
}

function corner(a: { x: number; y: number; w: number; h: number }, b: { x: number; y: number; w: number; h: number }): number {
  const dx0 = b.x - a.x;
  const dy0 = b.y - a.y;
  const dx1 = dx0 + b.w - a.w;
  const dy1 = dy0 + b.h - a.h;
  return Math.sqrt(Math.max(dx0 * dx0, dx1 * dx1) + Math.max(dy0 * dy0, dy1 * dy1));
}

/** The largest corner move between two frames; a new piece moves from the line it grew from. */
export function frameMove(prev: CalmFrame, cur: CalmFrame): number {
  let m = 0;
  for (const list of ["tops", "rects"] as const) {
    const pm = new Map<string, CalmRect>(prev[list].map((r) => [r.key, r]));
    for (const r of cur[list]) {
      const p = pm.get(r.key);
      const d = p && p.w * p.h > 1e-9 ? corner(p, r) : corner({ x: r.px, y: r.py, w: r.pw, h: r.ph }, r);
      if (d > m) m = d;
    }
  }
  return m;
}

const scenarios = (): Scenario[] => [scanScenario(11, 12), scanScenario(23, 24), scanScenario(37, 40), scanScenario(23, 24, true), rescanScenario(5)];

describe("calm layout of the live map", () => {
  it("every frame is a tiling of the sheet", () => {
    for (const sc of scenarios()) run(sc).forEach((f, k) => expect(tilingError(f), `${sc.name} step ${k}`).toBeNull());
  });

  it("the children of a top item tile that item", () => {
    for (const sc of scenarios().slice(0, 2)) {
      for (const f of run(sc)) {
        for (const t of f.tops) {
          let a = 0;
          for (const r of f.rects) {
            if (!r.key.startsWith(`${t.key}/`)) continue;
            a += r.w * r.h;
            expect(r.x >= t.x - 1e-6 && r.y >= t.y - 1e-6 && r.x + r.w <= t.x + t.w + 1e-6 && r.y + r.h <= t.y + t.h + 1e-6).toBe(true);
          }
          expect(Math.abs(a - t.w * t.h)).toBeLessThan(1e-4);
        }
      }
    }
  });

  it("no corner moves more than 40 px in a step", () => {
    for (const sc of scenarios()) {
      const frames = run(sc);
      for (let k = 1; k < frames.length; k++) expect(frameMove(frames[k - 1]!, frames[k]!), `${sc.name} step ${k}`).toBeLessThanOrEqual(40 + 1e-6);
    }
  });

  it("the old place of a piece is its place in the frame before; a new piece starts with no area", () => {
    for (const sc of scenarios().slice(0, 2)) {
      const frames = run(sc);
      for (let k = 1; k < frames.length; k++) {
        const pm = new Map(frames[k - 1]!.rects.map((r) => [r.key, r]));
        for (const r of frames[k]!.rects) {
          const p = pm.get(r.key);
          if (!p) expect(r.pw * r.ph).toBeLessThan(1e-9);
          else if (p.w * p.h > 1e-9) expect(Math.abs(p.x - r.px) + Math.abs(p.y - r.py) + Math.abs(p.w - r.pw) + Math.abs(p.h - r.ph)).toBeLessThan(1e-6);
        }
      }
    }
  });

  it("preserves fractional cuts in both copies of a moving folder across frames", () => {
    // Let A relocate when B grows, keeping its four children in the same two columns.
    const st = createCalmState({ W: 311.25, H: 209.625, B: 17.125, cooldown: 1, relCost: 0, planEvery: 10 });
    const children = [5, 4, 3, 2].map((size, i) => ({ id: String(i), size }));
    const sizes = (size: number): CalmItem[] => [{ id: "A", children }, { id: "B", size }, { id: "C", size: 2 }];
    calmStep(st, sizes(1));
    const previous = calmStep(st, sizes(14));
    const current = calmStep(st, sizes(14));

    // The bottom-right child gets the remainder on each axis. The heights use normalized shares.
    const bottomRight = (frame: CalmFrame, ghost: boolean) => {
      const parent = frame.tops.find((t) => t.uid === "A" && t.ghost === ghost)!;
      const left = parent.w * (9 / 14);
      const upper = parent.h * ((3 / 14) / (3 / 14 + 2 / 14));
      return [parent.x + left, parent.y + upper, parent.w - left, parent.h - upper];
    };
    const copies = current.rects.filter((r) => r.uid === "A/3");
    expect(copies.map((r) => r.ghost)).toEqual([false, true]);
    for (const r of copies) {
      expect([r.px, r.py, r.pw, r.ph]).toEqual(bottomRight(previous, r.ghost));
      expect([r.x, r.y, r.w, r.h]).toEqual(bottomRight(current, r.ghost));
    }
  });

  it("comes to rest after the sizes stop, with exact areas", () => {
    for (const sc of scenarios()) {
      const frames = run(sc, 150);
      let last = 0;
      for (let k = sc.freezeAt; k < frames.length; k++) if (frameMove(frames[k - 1]!, frames[k]!) > 1e-9) last = k;
      expect(last - sc.freezeAt, `${sc.name}: still moving`).toBeLessThan(120);
      const end = frames.at(-1)!;
      const sizes = sc.steps.at(-1)!;
      const truth = new Map<string, number>();
      let total = 0;
      for (const it of sizes) {
        for (const c of it.children ?? [{ id: "", size: it.size ?? 0 }]) {
          truth.set(`${it.id}/${c.id}`, c.size);
          total += c.size;
        }
      }
      const shown = new Map<string, number>();
      for (const r of end.rects) shown.set(r.uid, (shown.get(r.uid) ?? 0) + r.w * r.h);
      for (const [uid, s] of truth) expect(Math.abs((shown.get(uid) ?? 0) - (s / total) * W * H), `${sc.name} ${uid}`).toBeLessThan(1e-3);
      expect(end.rects.some((r) => r.ghost)).toBe(false);
    }
  });

  it("is deterministic", () => {
    for (const sc of scenarios().slice(0, 2)) expect(JSON.stringify(run(sc))).toBe(JSON.stringify(run(sc)));
  });

  it("the first frame is the squarified layout of the first sizes", () => {
    const sc = rescanScenario(4);
    const f = calmStep(createCalmState(), sc.steps[0]!);
    const sq = squarifyLayout(sc.steps[0]!, W, H);
    expect(f.rects.length).toBe(sq.rects.size);
    for (const r of f.rects) {
      const q = sq.rects.get(r.uid)!;
      expect(Math.abs(q[0] - r.x) + Math.abs(q[1] - r.y) + Math.abs(q[2] - r.w) + Math.abs(q[3] - r.h)).toBeLessThan(1e-6);
    }
  });

  it("edge cases: empty, one item, an item without children, all vanish, come back", () => {
    const st = createCalmState();
    expect(calmStep(st, []).rects).toEqual([]);
    let f = calmStep(st, [{ id: "a", size: 5 }]);
    expect(f.rects.length).toBe(1);
    expect(tilingError(f)).toBeNull();
    f = calmStep(st, [
      { id: "a", size: 5 },
      { id: "b", children: [{ id: "x", size: 1 }, { id: "y", size: 2 }] },
    ]);
    expect(tilingError(f)).toBeNull();
    for (let k = 0; k < 40; k++) f = calmStep(st, [{ id: "b", children: [{ id: "y", size: 2 }] }]);
    expect(f.rects.map((r) => r.uid)).toEqual(["b/y"]);
    expect(Math.abs(f.rects[0]!.w - W) + Math.abs(f.rects[0]!.h - H)).toBeLessThan(1e-9);
    for (let k = 0; k < 3; k++) f = calmStep(st, []);
    f = calmStep(st, [
      { id: "a", size: 1 },
      { id: "c", size: 1 },
    ]);
    expect(tilingError(f)).toBeNull();
  });

  it("fuzz: random births, deaths and jumps keep the tiling and the bound", () => {
    const r = rng(99);
    const st = createCalmState();
    let prev: CalmFrame | null = null;
    const items = new Map<string, Map<string, number>>();
    for (let k = 0; k < 300; k++) {
      for (let q = 0; q < 3; q++) {
        const id = `f${Math.floor(r() * 14)}`;
        if (r() < 0.15) {
          items.delete(id);
          continue;
        }
        const ch = items.get(id) ?? new Map<string, number>();
        items.set(id, ch);
        for (let j = 0; j < 4; j++) {
          const c = `c${Math.floor(r() * 30)}`;
          if (r() < 0.1) ch.delete(c);
          else ch.set(c, (ch.get(c) ?? 0) * (r() < 0.2 ? 0.2 : 1) + Math.pow(r(), 6) * 100);
        }
      }
      const sizes = [...items].map(([id, ch]) => ({ id, children: [...ch].map(([c, size]) => ({ id: c, size })) }));
      const f = calmStep(st, sizes);
      expect(tilingError(f), `step ${k}`).toBeNull();
      if (prev && prev.rects.length > 0) expect(frameMove(prev, f), `step ${k}`).toBeLessThanOrEqual(40 + 1e-6);
      prev = f;
    }
  });
});
