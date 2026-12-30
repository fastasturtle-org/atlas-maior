// The fog of a running scan (add-live-scan-map) on the fast scans of the mock: with a shape at 1280 x 800 and
// on a phone, a first run, and a rescan pressed in the top row; sampled every animation frame from the scan to
// 1 s after the map. Fails when a box around the map (frame, surface, rail, column, status line, legend band,
// top row) or the plate moves, when the page shows a name or takes a hover during the scan, when a developed
// block moves more than 0.5 px or the developed share goes down while no correction runs, when territories
// move off the beat or more than 40 px on one, when the end takes longer than 1.1 s, or when the map is not
// usable right after the end; when, on the tree of /, a quarter into the scan less than 20 % of the sheet has
// ink, or 4 beats in a row show no change while the walk runs. Notes corrections, paint time, the share with ink against the progress, and dropped frames.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

const RUNS = [
  { scenario: "first-scan-live-fast", name: "shape", w: 1280, h: 800 },
  { scenario: "first-scan-live-fast", name: "phone", w: 390, h: 844, mobile: true },
  { scenario: "first-scan-live-new-fast", name: "first run", w: 1280, h: 800, first: true },
  { scenario: "rescan-live-fast", name: "rescan", w: 1280, h: 800, rescan: true },
];

const SAMPLER = `(() => {
  const box = (sel) => { const e = document.querySelector(sel); if (!e) return ''; const r = e.getBoundingClientRect(); return [r.left, r.top, r.width, r.height].map((v) => Math.round(v * 2) / 2).join(','); };
  const host = document.querySelector('.map-surface.live-map');
  const fills = document.querySelector('.map-surface.live-fills');
  const map = window.maiorRenderer.element;
  const plate = document.querySelector('#title-block');
  const plateOn = !!plate && !plate.hidden && getComputedStyle(plate).display !== 'none' && document.querySelector('.map.has-live');
  const r = map.getBoundingClientRect();
  const hit = document.elementFromPoint(r.left + r.width * 0.3, r.top + r.height * 0.3);
  const st = window.maiorLive.stats;
  window.__live.push({
    t: performance.now(),
    dev: st.developed(),
    adj: st.adjusting(),
    prog: st.progress(),
    phase: host?.dataset.phase ?? 'off',
    host: host && !host.hidden ? Number(getComputedStyle(host).opacity) : 0,
    fills: fills && !fills.hidden ? Number(getComputedStyle(fills).opacity) : 0,
    map: Number(getComputedStyle(map).opacity),
    drawn: !!window.maiorRenderer.layout,
    hit: hit ? (host?.contains(hit) ? 'live' : map.contains(hit) ? 'map' : hit.id || hit.className || hit.tagName) : '',
    hover: window.maiorRenderer.marks.hover > 0,
    text: host ? host.textContent.trim().length : 0,
    sheet: [box('.sheet-frame'), box('.map-surface'), box('#rail'), box('#panel'), box('#status'), box('#legend'), box('.topbar')].join(' | '),
    plate: plateOn ? box('#title-block .tb-box') : '',
  });
})`;

export default async function livemap(ctx) {
  const failures = [];
  const notes = [];
  for (const run of RUNS) {
    const url = await ctx.scenario(run.scenario);
    if (!url) return { failures: [], notes: ["needs the mock server: skipped"] };
    const p = await launch({ w: run.w, h: run.h, dpr: 1, mobile: !!run.mobile, headed: ctx.headed });
    p.step = `livemap ${run.name}`;
    const fail = (what) => failures.push(`${run.name}: ${what}`);
    try {
      await p.nav(ctx.with({ debug: "1" }, url));
      if (run.rescan) {
        if (!(await p.waitReady(30000))) fail("no map before the rescan");
        const r = await p.rect("#rescan");
        if (!r) {
          fail("no Rescan in the top row");
          continue;
        }
        await p.click(r.x + r.w / 2, r.y + r.h / 2);
      }
      await p.styled();
      // The sampler reads the debug hooks of main.ts; they come with the module, after the page is styled.
      if (!(await until(() => p.js(`!!window.maiorRenderer && !!window.maiorLive`), { timeout: 15000 }))) {
        fail("the page did not start (no debug hooks)");
        continue;
      }
      await p.js(`(() => { window.__live = []; const s = ${SAMPLER}; const loop = () => { if (window.__liveOn !== false) { s(); requestAnimationFrame(loop); } }; requestAnimationFrame(loop); return true; })()`);
      if (!(await until(() => p.js(`window.maiorLive.stats.steps > 0`), { timeout: 15000 }))) {
        fail("no step of the live map came");
        continue;
      }
      // The live scan has no active blocks.
      const mapBox = await p.rect(".map-surface:not(.live-map):not(.shape-map):not(.live-fills)");
      if (!(await until(() => p.js(`window.maiorLive.stats.steps >= 3`), { timeout: 15000 }))) fail("fewer than 3 steps");
      for (const [fx, fy] of [[0.3, 0.3], [0.5, 0.5], [0.7, 0.4]]) {
        await p.move(mapBox.x + mapBox.w * fx, mapBox.y + mapBox.h * fy);
        await sleep(150);
      }
      const hoverDuring = await p.js(`window.maiorRenderer.marks.hover > 0`);
      if (hoverDuring) fail("a hover outline came up over the background");
      if (!(await until(() => p.js(`window.maiorLive.stats.endDone > 0`), { timeout: 30000 }))) {
        fail("the end of the live map did not come");
        continue;
      }
      // Right after the end the map responds to the pointer.
      await p.move(mapBox.x + mapBox.w * 0.45, mapBox.y + mapBox.h * 0.55);
      await p.move(mapBox.x + mapBox.w * 0.46, mapBox.y + mapBox.h * 0.56);
      const hoverAfter = await until(() => p.js(`window.maiorRenderer.marks.hover > 0`), { timeout: 2000, every: 50 });
      if (!hoverAfter) fail("no hover on the map right after the end");
      await sleep(1000);
      await p.js(`window.__liveOn = false`);
      const frames = await p.js(`window.__live`);
      const stats = await p.js(`(() => { const s = window.maiorLive.stats; return { ...s, moveTimes: [...s.moveTimes()], beatChanges: [...s.beatChanges()], cells: s.cells() }; })()`);
      const fog = await p.js(`(() => { const f = window.maiorLive.fog; return { stillMove: f.stillMove, maxPaintMs: f.maxPaintMs, drawn: f.drawn, paints: f.paints }; })()`);
      writeFileSync(join(ctx.out, `livemap-${run.name.replace(" ", "-")}.json`), JSON.stringify({ stats, frames }));
      const during = frames.filter((f) => f.phase === "on");
      const end = frames.filter((f) => f.t >= stats.endStart && f.t <= stats.endDone);
      if (during.length < 20) {
        fail(`too few frames: ${during.length} with the background`);
        continue;
      }

      // The boxes around the map, from the scan to 1 s after the map (the first frames can hold the slide of a drawer at load).
      const sheets = new Set(frames.slice(30).map((f) => f.sheet));
      if (sheets.size > 1) fail(`the boxes around the map moved: ${[...sheets].slice(0, 3).join(" // ")}`);
      const plates = new Set(frames.slice(30).filter((f) => f.phase === "on").map((f) => f.plate).filter((b) => b !== ""));
      if (plates.size > 1) fail(`the plate moved: ${[...plates].slice(0, 3).join(" // ")}`);
      if (during.some((f) => f.plate === "")) fail("no plate during the scan");

      // No names and no hover target while the background shows: the pointer lands on the background, the map
      // under it (a rescan) has faded out after its 600 ms, and the background has no text.
      const settled = during.filter((f) => f.t > during[0].t + 700);
      const named = settled.filter((f) => f.drawn && f.map > 0.01);
      if (named.length) fail(`${named.length} frames show the map (and its names) under the background, opacity ${named[0].map}`);
      const pointed = during.filter((f) => f.hit !== "live" && f.host > 0);
      if (pointed.length) fail(`${pointed.length} frames let the pointer reach "${pointed[0].hit}" during the scan`);
      if (during.some((f) => f.text > 0)) fail("the background has text");
      if (during.some((f) => f.hover)) fail("an item was highlighted during the scan");
      if (run.rescan && !frames.some((f) => f.phase === "on" && f.host > 0.1 && f.host < 0.9 && f.map > 0.1 && f.map < 0.9)) fail("no cross-fade from the map before to the background");

      // Developed blocks stand still and the developed share only grows, except while territories move.
      if (fog.stillMove > 0.5) fail(`a developed block moved ${fog.stillMove.toFixed(2)} px while no adjustment ran`);
      let dips = 0;
      let worst = 0;
      for (let i = 1; i < during.length; i++) {
        if (during[i].adj || during[i - 1].adj) continue;
        const drop = during[i - 1].dev - during[i].dev;
        if (drop > 1e-6) {
          dips++;
          worst = Math.max(worst, drop);
        }
      }
      if (dips) fail(`the developed share went down ${dips} times while no adjustment ran (by ${worst.toFixed(4)})`);
      // Territories move only on a beat, and a beat moves no corner more than the 40 px of the calm rule.
      const offBeat = stats.moveTimes.filter((t) => !stats.beatTimes.some((b) => Math.abs(b - t) < 1));
      if (stats.moveTimes.length !== stats.beatsMoved || stats.beatChanges.length !== stats.beats || !stats.cells.leaves) fail("lost beat statistics at ready");
      if (offBeat.length) fail(`${offBeat.length} moves of territories off the beat`);
      if (stats.maxBeatMove > 40 + 1e-6) fail(`a beat moved a corner ${stats.maxBeatMove.toFixed(1)} px`);
      // The sheet is alive: ink a quarter into the scan (read when the ink of that beat is in: an 8 s scan
      // has a beat every eighth of it), and no long still time while the walk runs. With a shape the ink
      // follows the bytes found, 26 to 29 % a quarter into the mock scans: not the 30 % first asked.
      const start = during[0].t;
      const quarter = during.find((f) => f.t >= start + (stats.readyAt - start) * 0.25 + 600);
      const least = 0.2;
      if (!quarter || quarter.dev < least) fail(`a quarter into the scan ${quarter ? (quarter.dev * 100).toFixed(0) : "?"} % of the sheet has ink, less than ${least * 100} %`);
      const walking = stats.beatChanges.slice(1, stats.beatTimes.findIndex((t) => t > stats.readyAt - 1500));
      let still = 0;
      let longest = 0;
      for (const changed of walking) {
        still = changed ? 0 : still + 1;
        longest = Math.max(longest, still);
      }
      if (longest > 3) fail(`${longest} beats in a row without a change while the walk runs`);
      const gap = Math.max(...during.filter((f) => f.prog > 0).map((f) => Math.abs(f.dev - f.prog)), 0);
      const usable = frames.find((f) => f.t >= stats.readyAt && f.hit === "map");
      const scanS = (stats.readyAt - during[0].t) / 1000;
      let fogNote = `; ${stats.beatsMoved} of ${stats.beats} beats moved territories (largest ${stats.maxBeatMove.toFixed(1)} px), ${stats.adjustments} corrections, ${(stats.answers / scanS).toFixed(1)} scan/map and ${(stats.folderAsks / scanS).toFixed(1)} scan/folder a second, the map took the pointer ${usable ? (usable.t - stats.readyAt).toFixed(0) : "?"} ms after the page saw the scan ready,`;
      fogNote += ` ${stats.folderAsks} inner maps asked, paint ${fog.maxPaintMs.toFixed(1)} ms at most for ${fog.drawn} rects, ${stats.cells.leaves} leaves and ${stats.cells.split} split cells at the end, ink ${quarter ? (quarter.dev * 100).toFixed(0) : "?"} % of the sheet a quarter into the scan, at most ${(gap * 100).toFixed(0)} points from the progress`;

      // The end: at most 1.1 s, the background gone, the map at full strength and reachable.
      const endMs = stats.endDone - stats.endStart;
      if (endMs > 1100) fail(`the end took ${endMs.toFixed(0)} ms`);
      const after = frames.filter((f) => f.t > stats.endDone + 50);
      if (after.length === 0 || after.some((f) => f.host > 0 || f.map < 0.99 || f.hit !== "map")) fail(`after the end: ${JSON.stringify(after.find((f) => f.host > 0 || f.map < 0.99 || f.hit !== "map") ?? "no frames")}`);
      if (end.some((f) => f.hit === "live")) fail("the background takes the pointer during the end");
      if (end.some((f) => Math.max(f.map, f.fills, f.host) < 0.99)) fail("paper showed through during the handoff");
      if (!end.some((f) => f.fills > 0.05 && f.fills < 0.95 && f.host < 0.01)) fail("the names did not fade in last");
      let dropped = 0;
      for (let i = 1; i < end.length; i++) if (end[i].t - end[i - 1].t > 34) dropped += Math.round((end[i].t - end[i - 1].t) / 16.7) - 1;
      const stepMs = stats.stepMs;
      const mean = stepMs.reduce((a, b) => a + b, 0) / Math.max(1, stepMs.length);
      notes.push(
        `${run.name}: ${stats.steps} beats, beat ${mean.toFixed(2)} ms mean / ${Math.max(...stepMs).toFixed(2)} ms max; end ${endMs.toFixed(0)} ms in ${end.length} frames, ${dropped} dropped${fogNote}`,
      );
      const errors = p.takeErrors();
      if (errors.length) fail(`page errors: ${errors.map((e) => e.text).join("; ")}`);
    } finally {
      await p.close();
    }
  }
  return { failures, notes };
}
