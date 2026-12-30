// The first scan in the map frame: samples every animation frame from the scan to 1 s after the map
// is drawn, in the dock, the drawer and on two phone sizes. Fails when the frame, the map surface, the rail,
// the column or the status line moves when the map comes; when a part of the title block moves on a
// progress tick; when the frame is ever empty (no title block and no map); when tab II shows before
// the map; when the top scan line shows during the first scan. With a shape of the last scan the pale map
// must fill the box of the map during the scan and be gone with the map, and nothing else may move.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

const SIZES = [
  { name: "dock", w: 1440, h: 900 },
  { name: "drawer", w: 1000, h: 800 },
  { name: "phone", w: 390, h: 844, mobile: true },
  { name: "phone-small", w: 375, h: 812, mobile: true },
];

const SAMPLER = `(() => {
  const box = (sel) => { const e = document.querySelector(sel); if (!e) return ''; const r = e.getBoundingClientRect(); return [r.left, r.top, r.width, r.height].map((v) => Math.round(v * 2) / 2).join(','); };
  const at = (e) => { const r = e.getBoundingClientRect(); return [r.left, r.top, r.height].map((v) => Math.round(v * 2) / 2).join(','); };
  const block = document.getElementById('title-block');
  const shown = !!block && !block.hidden;
  const tab = document.querySelector('.rail-tab[data-sheet="set"]');
  const line = document.querySelector('.scan-line');
  const sample = {
    t: performance.now(),
    tree: document.getElementById('app').dataset.tree,
    block: shown ? block.dataset.kind : '',
    files: shown ? document.querySelector('.tb-figure dd')?.textContent ?? '' : '',
    parts: shown ? [...block.querySelectorAll('.tb-box, .tb-label, .tb-name, .tb-figure dt, .tb-figure dd, .tb-rule, .tb-row, .tb-note')].map(at).join(' ') : '',
    sheet: [box('.sheet-frame'), box('.map-surface'), box('#rail'), box('#panel'), box('#status'), box('#legend')].join(' | '),
    tabII: tab ? !tab.hidden : null,
    scanLine: line ? getComputedStyle(line).visibility === 'visible' && +getComputedStyle(line).opacity > 0 : false,
    pale: (() => { const e = document.querySelector('.map-surface.shape-map'); return e && !e.hidden ? box('.map-surface.shape-map') : ''; })(),
  };
  window.__scan.push(sample);
})`;

export default async function scanframe(ctx) {
  const failures = [];
  const notes = [];
  for (const [scenario, size] of ["first-scan-short", "first-scan-shape-short"].flatMap((s) => SIZES.map((z) => [s, z]))) {
    const url = await ctx.scenario(scenario);
    if (!url) return { failures: [], notes: ["needs the mock server: skipped"] };
    const pale = scenario.includes("shape");
    const p = await launch({ ...size, dpr: 1, headed: ctx.headed });
    p.step = `scanframe ${scenario} ${size.name}`;
    const name = `${pale ? "shape " : ""}${size.name}`;
    const fail = (what) => failures.push(`${name}: ${what}`);
    try {
      await p.nav(url);
      if (!(await until(() => p.js(`!document.getElementById('title-block')?.hidden && /\\d/.test(document.querySelector('.tb-figure dd')?.textContent ?? '')`), { timeout: 15000 }))) {
        fail("no title block with figures in the frame");
        continue;
      }
      await p.styled();
      // Start on the first frame with the sheet measured and the expected
      // scan picture present. The startup placeholder has no frame yet.
      if (!(await until(() => p.js(`document.querySelector('.sheet-frame')?.clientWidth > 0 && (!${pale} || !!document.querySelector('.map-surface.shape-map:not([hidden])'))`), { timeout: 2000 }))) {
        fail("the first scan frame did not appear");
        continue;
      }
      await p.js(`(() => { window.__scan = []; const s = ${SAMPLER}; const loop = () => { if (window.__scanOn !== false) { s(); requestAnimationFrame(loop); } }; requestAnimationFrame(loop); return true; })()`);
      if (!(await p.waitReady(30000))) fail("the map did not come");
      await sleep(1000);
      await p.js(`window.__scanOn = false`);
      const frames = await p.js(`window.__scan`);
      writeFileSync(join(ctx.out, `${pale ? "shape-" : ""}${size.name}.json`), JSON.stringify(frames));
      const scanning = frames.filter((f) => f.block === "scanning");
      const after = frames.filter((f) => f.tree === "shown");
      if (scanning.length < 10 || after.length < 10) {
        fail(`too few frames: ${scanning.length} of the scan, ${after.length} with the map`);
        continue;
      }
      const ticks = new Set(scanning.map((f) => f.files)).size;
      if (ticks < 3) fail(`only ${ticks} different file counts during the scan`);
      const parts = new Set(scanning.map((f) => f.parts));
      if (parts.size > 1) fail(`the title block moved on a tick: ${[...parts].slice(0, 2).join(" // ")}`);
      // The first frames can still hold the slide of a drawer that closes at load. After them the
      // frame, the map and the column (on a phone: the head of the bottom sheet, with its line
      // the list of recognized items and the switch) keep their boxes from the scan to the map.
      const sheets = new Set(frames.slice(30).map((f) => f.sheet));
      if (sheets.size > 1) fail(`the sheet moved: ${[...sheets].join(" // ")}`);
      const empty = frames.filter((f) => f.block === "" && f.tree !== "shown");
      if (empty.length) fail(`${empty.length} frames with an empty frame (no title block, no map)`);
      let hidden = false;
      for (const f of frames) {
        if (f.block === "" && f.tree === "shown") hidden = true;
        else if (hidden && f.block !== "") {
          fail("the title block came back after the map");
          break;
        }
      }
      if (!size.mobile) {
        if (frames.some((f) => f.tree !== "shown" && f.tabII)) fail("tab II shows before the map");
        if (!after.at(-1).tabII) fail("tab II is not there with the map");
      }
      if (scanning.some((f) => f.scanLine)) fail("the top scan line shows during the first scan");
      if (frames.some((f) => f.tree === "shown" && f.pale)) fail("the pale map shows with the map");
      if (pale) {
        const late = scanning.slice(Math.floor(scanning.length / 2));
        if (late.some((f) => !f.pale)) fail("no pale map during the scan");
        const surface = (f) => f.sheet.split(" | ")[1];
        if (late.some((f) => f.pale && f.pale !== surface(f))) fail(`the pale map is not in the box of the map: ${late[0].pale} vs ${surface(late[0])}`);
      } else if (frames.some((f) => f.pale)) {
        fail("a pale map without a shape");
      }
      notes.push(`${name}: ${scanning.length} frames of the scan with ${ticks} counts, ${frames.length - scanning.length - after.length} between, ${after.length} with the map`);
      const errors = p.takeErrors();
      if (errors.length) fail(`page errors: ${errors.map((e) => e.text).join("; ")}`);
    } finally {
      await p.close();
    }
  }
  return { failures, notes };
}
