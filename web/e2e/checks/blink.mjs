// Samples every animation frame from an action until 500 ms after it (600 to enter or go up) and
// fails on a blink: a blank map, a hidden panel, a panel, index or key state that shows up and goes
// away again, a map or legend band that moves or changes its size. Actions: hover, click a block,
// click another, click a row, M on it (marks it to delete) and Undo, Escape, colour by age and
// type (by the buttons), enter a folder, go up, a segment of the locator. A change of the set moves
// no row, no name of the index and no part of the place block.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { launch, sleep } from "../cdp.mjs";

const ROUNDS = 2;

const SAMPLER = `(() => {
  if (window.__blink) return true;
  const small = document.createElement('canvas'); small.width = 40; small.height = 25;
  const g = small.getContext('2d', { willReadFrequently: true });
  const opacity = (e) => { let o = 1; for (let n = e; n && n.nodeType === 1; n = n.parentElement) { const s = getComputedStyle(n); o *= +s.opacity; if (s.visibility === 'hidden' || s.display === 'none') return 0; } return o; };
  const text = (sel) => document.querySelector(sel)?.textContent ?? '';
  const sample = () => {
    const surface = document.querySelector('.map-surface');
    const base = surface?.querySelector('canvas');
    let blank = 1, hash = 0;
    if (base && base.width > 1) {
      g.clearRect(0, 0, 40, 25); g.drawImage(base, 0, 0, 40, 25);
      const d = g.getImageData(0, 0, 40, 25).data;
      const first = d[0] + ',' + d[1] + ',' + d[2] + ',' + d[3];
      let empty = 0, same = 0;
      for (let i = 0; i < d.length; i += 4) {
        if (d[i + 3] < 10) empty++;
        if (d[i] + ',' + d[i + 1] + ',' + d[i + 2] + ',' + d[i + 3] === first) same++;
        hash = (hash * 31 + d[i] * 7 + d[i + 1] * 3 + d[i + 2]) | 0;
      }
      blank = Math.max(empty, same) / 1000;
    }
    const place = document.getElementById('place');
    return {
      t: performance.now(), blank, hash,
      mapOpacity: surface ? opacity(surface) : 0,
      placeHidden: place.hidden, placeOpacity: opacity(place),
      panel: text('#place h2') + ' :: ' + text('#place .place-facts'),
      index: text('#list-title') + ' :: ' + document.querySelectorAll('#list li.row:not(.is-up)').length,
      rows: document.querySelectorAll('#list li.row:not(.is-up)').length,
      key: [...document.querySelectorAll('#key-classes button')].map((e) => e.getAttribute('aria-label')).join('|'),
      locator: text('.locator'),
      frame: (() => { const m = document.getElementById('map')?.getBoundingClientRect(); const b = document.getElementById('legend')?.getBoundingClientRect(); return m && b ? [m.left, m.top, m.width, m.height, b.top, b.height].map(Math.round).join(',') : ''; })(),
      rowsAt: [...document.querySelectorAll('#list li.row:not(.is-up) .name b')].slice(0, 4).map((e) => { const r = e.getBoundingClientRect(); return Math.round(r.left) + ',' + Math.round(r.top); }).join(' ') + ' | ' + [...document.querySelectorAll('#place .place-row, #list')].map((e) => { const r = e.getBoundingClientRect(); return [r.top, r.height].map(Math.round).join(','); }).join(' '),
    };
  };
  window.__blink = { frames: [], on: false, sample };
  const loop = () => { if (window.__blink.on) window.__blink.frames.push(sample()); requestAnimationFrame(loop); };
  requestAnimationFrame(loop);
  return true;
})()`;

/** Counts of each kind of blink in the frames of one action. */
function analyse(action, frames) {
  const first = frames[0];
  const last = frames.at(-1);
  const result = { action, frames: frames.length, blankMap: 0, panelHidden: 0, comesBack: 0, mapRepaints: 0, frameMoves: 0, rowMoves: 0 };
  let hash = first.hash;
  const runs = { panel: [], index: [], key: [] };
  for (const f of frames) {
    if (f.blank > 0.9) result.blankMap++;
    if (f.placeHidden && !first.placeHidden && !last.placeHidden) result.panelHidden++;
    if (f.frame !== first.frame) result.frameMoves++;
    if (f.rowsAt !== first.rowsAt) result.rowMoves++;
    if (f.hash !== hash) {
      result.mapRepaints++;
      hash = f.hash;
    }
    for (const part of Object.keys(runs)) {
      const list = runs[part];
      if (list.at(-1)?.s !== f[part]) list.push({ s: f[part], n: 1 });
      else list.at(-1).n++;
    }
  }
  // A -> B -> C where B lasts a few frames only: B came and went.
  result.states = {};
  for (const [part, list] of Object.entries(runs)) {
    result.states[part] = list.map((x) => `${x.n}x ${x.s.slice(0, 80)}`);
    for (let i = 1; i + 1 < list.length; i++) result.comesBack += list[i].n;
  }
  return result;
}

export default async function blink(ctx) {
  const failures = [];
  const results = [];
  const p = await launch({ w: 1600, h: 1000, headed: ctx.headed });
  try {
    p.step = "waiting for the map";
    await p.nav(ctx.with({ theme: "light" }));
    if (!(await p.waitReady())) return { failures: ["the map did not appear"], notes: [] };
    await p.js(SAMPLER);
    const box = await p.rect(".map-surface");
    const at = (fx, fy) => [box.x + box.w * fx, box.y + box.h * fy];
    const away = [box.x + box.w + 200, box.y + 5];
    const row = (n, dir) =>
      p.js(`(() => { const L = document.getElementById('list').getBoundingClientRect(); const rows = [...document.querySelectorAll('#list li.row:not(.is-up)')].filter((r) => { const b = r.getBoundingClientRect(); return b.top >= L.top && b.bottom <= L.bottom && (${JSON.stringify(dir ?? "")} === '' || r.dataset.dir === ${JSON.stringify(dir ?? "")}); }); const r = rows[${n}]; if (!r) return null; const b = r.getBoundingClientRect(); return [b.left + 40, b.top + b.height / 2]; })()`);
    const measure = async (action, act, ms = 500, still = false) => {
      p.step = action;
      await p.js(`(window.__blink.frames = [window.__blink.sample()], window.__blink.on = true)`);
      await act();
      await sleep(ms);
      const frames = await p.js(`(window.__blink.on = false, window.__blink.frames)`);
      const r = analyse(action, frames);
      results.push(r);
      if (r.blankMap) failures.push(`${action}: the map was blank in ${r.blankMap} frames`);
      if (r.panelHidden) failures.push(`${action}: the panel was hidden in ${r.panelHidden} frames`);
      if (r.frameMoves) failures.push(`${action}: the map or the legend band moved or changed its size in ${r.frameMoves} frames`);
      if (still && r.rowMoves) failures.push(`${action}: the index rows or the place block moved in ${r.rowMoves} frames`);
      if (r.comesBack) failures.push(`${action}: a state came and went (${r.comesBack} frames): ${JSON.stringify(r.states)}`);
    };
    const points = [[0.2, 0.3], [0.7, 0.65], [0.45, 0.8], [0.85, 0.2]];
    for (let round = 0; round < ROUNDS; round++) {
      const a = at(...points[(2 * round) % points.length]);
      const b = at(...points[(2 * round + 1) % points.length]);
      await p.move(...a);
      await sleep(700);
      await measure("hover", () => p.move(...b));
      await measure("click a block", () => p.click(...a));
      await measure("click another block", () => p.click(...b));
      await p.move(...away);
      await sleep(300);
      const r = await row(1 + round);
      if (r) {
        await measure("click a row", () => p.click(...r));
        await p.move(...away);
        await sleep(300);
        await measure("M on the selection", () => p.key("m"), 700, true);
        const undo = await p.js(`(() => { const b = document.querySelector('#status-message .notice-action'); if (!b || b.hidden) return null; const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
        if (!undo) failures.push("M on the selection: the notice has no Undo");
        else await measure("Undo of the mark", () => p.click(...undo), 700, true);
        const left = await p.js(`document.querySelector('#rail')?.textContent ?? ''`);
        if (!/TO\s*DELETE|To\s*delete/i.test(left)) failures.push("no tab to delete");
      }
      await measure("Escape", () => p.key("Escape"));
      // type -> age -> type, each by its button (the Rules mode is gone).
      if (await p.js(`!!document.querySelector('.mode-option[data-mode="rules"]')`)) failures.push("the switch still offers the Rules mode");
      for (const mode of ["age", "place"]) {
        const button = await p.js(`(() => { const b = document.querySelector('.mode-option[data-mode="${mode}"]'); if (!b || !b.isConnected) return null; const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
        if (!button) {
          failures.push(`no button for the colour mode ${mode}`);
          continue;
        }
        await measure(`colour by ${mode}`, () => p.click(...button));
        const pressed = await p.js(`document.querySelector('.mode-option[aria-pressed="true"]')?.dataset.mode`);
        if (pressed !== mode) failures.push(`colour by ${mode}: the mode is ${pressed}`);
        await sleep(300);
      }
      const folder = await row(round, "1");
      if (!folder) continue;
      await p.click(...folder);
      await sleep(600);
      await measure("enter a folder", () => p.click(...folder, { count: 2 }), 600);
      await sleep(800);
      await p.move(...away);
      await p.js(`document.getElementById('list').focus()`);
      await measure("go up", () => p.key("Backspace"), 600);
      await sleep(800);
      const deeper = await row(round + 1, "1");
      if (!deeper) continue;
      await p.click(...deeper, { count: 2 });
      await sleep(1200);
      await p.move(...away);
      const segment = await p.js(`(() => { const b = [...document.querySelectorAll('.locator button[data-id]')].at(-1); if (!b) return null; const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
      if (segment) await measure("locator segment", () => p.click(...segment), 600);
      await sleep(800);
    }
    for (const e of p.takeErrors()) failures.push(`${e.kind} ${e.text.slice(0, 160)}`);
  } finally {
    await p.close();
  }
  writeFileSync(join(ctx.out, "frames.json"), JSON.stringify(results, null, 1));
  const actions = [...new Set(results.map((r) => r.action))];
  return { failures, notes: [`${results.length} actions measured: ${actions.join(", ")}`] };
}
