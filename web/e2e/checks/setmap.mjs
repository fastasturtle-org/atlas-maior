// The maps of sheet II: samples every animation frame of a switch between the sheets and between
// "On the disk" and "Only the marked", and fails on a blank map, a map painted more than once (a
// passing picture, as the old map stretched), a box of the page that moves or changes its size,
// a band whose words come and go, or a key that changes height. Notes the
// draw time and the frame gaps of a pointer sweep on both sheets.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { launch, SHIFT, sleep, until } from "../cdp.mjs";

const BOXES = ["#map", "#names", "#panel", ".topbar", "#rail", "#status", ".map-surface"];

const SAMPLER = `(() => {
  if (window.__setmap) return true;
  const small = document.createElement('canvas'); small.width = 40; small.height = 25;
  const g = small.getContext('2d', { willReadFrequently: true });
  const boxes = ${JSON.stringify(BOXES)};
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
    const legend = document.getElementById('legend');
    return {
      t: performance.now(), blank, hash,
      boxes: boxes.map((s) => { const r = document.querySelector(s)?.getBoundingClientRect(); return r ? [r.left, r.top, r.width, r.height].map(Math.round).join(',') : '-'; }).join(' '),
      band: Math.round(legend?.getBoundingClientRect().height ?? 0),
      mode: [...document.querySelectorAll('#key-mode .mode-option')].map((b) => b.textContent + (b.getAttribute('aria-pressed') === 'true' ? '*' : '')).join('|'),
      signs: document.getElementById('key-signs')?.textContent ?? '',
    };
  };
  window.__setmap = { frames: [], on: false, sample };
  const loop = () => { if (window.__setmap.on) window.__setmap.frames.push(sample()); requestAnimationFrame(loop); };
  requestAnimationFrame(loop);
  return true;
})()`;

function analyse(action, frames) {
  const first = frames[0];
  const result = { action, frames: frames.length, boxRuns: [], blank: 0, moves: 0, band: 0, comesBack: 0, repaints: 0, words: { mode: [], signs: [] } };
  let hash = first.hash;
  for (const f of frames) {
    if (f.blank > 0.9) result.blank++;
    // A box that changes once is a failure of its own (below); a second change counts here.
    if (result.boxRuns.at(-1) !== f.boxes) result.boxRuns.push(f.boxes);
    if (result.boxRuns.length > 2) result.moves++;
    if (!f.band || f.band !== first.band) result.band++;
    if (f.hash !== hash) {
      result.repaints++;
      hash = f.hash;
    }
    for (const [part, list] of Object.entries(result.words)) {
      if (list.at(-1)?.s !== f[part]) list.push({ s: f[part], n: 1 });
      else list.at(-1).n++;
    }
  }
  // A -> B -> C: B came and went.
  for (const list of Object.values(result.words)) for (let i = 1; i + 1 < list.length; i++) result.comesBack += list[i].n;
  return result;
}

const stats = (list) => {
  if (!list.length) return "none";
  const sorted = [...list].sort((a, b) => a - b);
  const mean = list.reduce((a, b) => a + b, 0) / list.length;
  return `mean ${mean.toFixed(1)} ms, p95 ${sorted[Math.floor(0.95 * (sorted.length - 1))].toFixed(1)} ms, worst ${sorted.at(-1).toFixed(1)} ms (${list.length})`;
};

async function retryMarkedMap(ctx, page) {
  page.step = "an out-of-date map waits for the current review";
  await page.viewport(1320, 845);
  await page.nav(ctx.with({ debug: "1" }, await ctx.scenario("delete-cancel")));
  if (!(await page.waitReady())) throw new Error("Missing mock map");
  await page.key("2");
  await page.js("document.querySelector('#key-mode [data-view=only]').click()");
  const wait = (exp) => until(() => page.js(exp), { timeout: 8500 });
  if (!(await wait("!!window.maiorRenderer.layout?.set && !!document.querySelector('.set-list-delete:enabled')"))) {
    throw new Error("Missing map of marked folders");
  }
  await page.js('(' + (() => {
    const send = window.fetch;
    window.edits = [];
    window.previousRevision = window.maiorRenderer.layout.set.revision;
    window.interrupted = false;
    window.fetch = (url, options) => {
      const { pathname, searchParams } = new URL(url, location.href);
      if (options?.method === "POST") window.edits.push(pathname);
      if (!window.interrupted && pathname.endsWith("/treemap") && searchParams.get("set") === "1") {
        window.interrupted = true;
        return Promise.reject(new TypeError("Failed to fetch"));
      }
      return send(url, options);
    };
    document.querySelector(".set-list-main .set-list-remove").click();
  }).toString() + ')()');
  if (!(await wait("interrupted && document.querySelectorAll('.set-list-row').length === 2 && document.querySelector('.map-surface').inert && document.querySelector('.map-stale')?.offsetWidth > 0"))) {
    throw new Error("The unmarked folder was still active");
  }
  await page.click(300, 300);
  await page.key("m");
  await page.click(300, 300, { modifiers: SHIFT });
  await page.click(300, 300, { button: "right" });
  await page.shot(join(ctx.out, "outdated.png"));
  if (await page.visible("#menu")) throw new Error("A stale rectangle opened its menu");
  await page.js("window.dispatchEvent(new Event('focus'))");
  if (!(await wait("window.maiorRenderer.layout?.set?.revision > previousRevision && !document.querySelector('.map-surface').inert && document.querySelector('.map-stale').hidden && !!document.querySelector('.set-list-delete:enabled')"))) {
    throw new Error("The map did not recover on the next status");
  }
  if (!(await page.js("edits.length === 1 && edits[0].endsWith('/set/remove') && document.querySelectorAll('.set-list-row').length === 2"))) {
    throw new Error("An outdated map changed the review");
  }
  await sleep(600);
  await page.shot(join(ctx.out, "recovered.png"));
}

export default async function setmap(ctx) {
  const failures = [];
  const notes = [];
  const results = [];
  const p = await launch({ w: 1440, h: 900, headed: ctx.headed });
  try {
    p.step = "waiting for the map";
    const address = ctx.mock ? await ctx.scenario("entities") : ctx.url;
    await p.nav(ctx.with({ theme: "light" }, address));
    if (!(await p.waitReady())) return { failures: ["the map did not appear"], notes };
    if (ctx.mock) {
      p.step = "mark the chosen paths";
      const token = new URL(address).searchParams.get("token");
      const call = async (path, method = "GET") => {
        const reply = await fetch(`${ctx.origin}/api/v1/${path}`, { method, headers: { "X-Maior-Token": token } });
        if (!reply.ok) throw new Error(`${method} ${path} returned ${reply.status}`);
        return reply.json();
      };
      const status = await call("status");
      const paths = [
        "work/dirtree/build/release", "work/dirtree/build/asan", "work/dirtree/target/debug/deps",
        "work/dirtree/node_modules/typescript", "work/dirtree/node_modules/vite", "work/wt-rules/build",
        ".cache/bazel/_bazel_me/3f9a0c21d8e4b7aa/external", "Library/Developer/Xcode/DerivedData",
      ];
      let revision = status.set.revision;
      for (const relative of paths) {
        const path = `${status.root_path}/${relative}`;
        const node = await call(`resolve?scan=${status.scan_id}&path=${encodeURIComponent(path)}`);
        if (node.path !== path || node.scan_id !== status.scan_id) throw new Error(`Unexpected map entry for ${relative}`);
        const edit = await call(`set/add?scan=${status.scan_id}&id=${node.id}&revision=${revision}`, "POST");
        if (edit.result !== "added") throw new Error(`Could not mark ${relative}`);
        revision = edit.revision;
      }
      if ((await call("set")).places !== paths.length) failures.push("the review list differs from the chosen paths");
      await p.js(`window.dispatchEvent(new Event('focus'))`);
      await sleep(800);
    }
    await p.js(SAMPLER);
    const box = await p.rect(".map-surface");
    const away = [box.x + box.w + 120, box.y + 5];
    const measure = async (action, act, ms = 700) => {
      p.step = action;
      await p.js(`(window.__setmap.frames = [window.__setmap.sample()], window.__setmap.on = true)`);
      await act();
      await sleep(ms);
      const frames = await p.js(`(window.__setmap.on = false, window.__setmap.frames)`);
      const r = analyse(action, frames);
      results.push(r);
      if (r.blank) failures.push(`${action}: the map was blank in ${r.blank} frames`);
      // One paint of the new map: a second one means a passing picture first, such as the old map stretched to the new size.
      if (r.repaints > 1) failures.push(`${action}: the map was painted ${r.repaints} times, not once`);
      if (r.boxRuns.length > 1) failures.push(`${action}: a box of the page moved or changed its size`);
      if (r.moves) failures.push(`${action}: a box of the page moved or changed its size again in ${r.moves} frames`);
      if (r.band) failures.push(`${action}: the key vanished or changed height in ${r.band} frames`);
      if (r.comesBack) failures.push(`${action}: the words of the band came and went (${r.comesBack} frames): ${JSON.stringify(Object.values(r.words).map((list) => list.map((w) => `${w.n}x ${w.s}`)))}`);
      return r;
    };
    const click = async (selector) => {
      const at = await p.js(`(() => { const b = document.querySelector(${JSON.stringify(selector)}); if (!b) return null; const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
      if (!at) throw new Error(`no ${selector}`);
      await p.click(...at);
    };
    const sheetOpen = (n) => until(() => p.js(`document.getElementById('app').dataset.sheet === ${JSON.stringify(n === 2 ? "set" : "disk")}`), { timeout: 3000 });

    // From a folder of sheet I: the map of sheet II is another map (the scan root).
    p.step = "enter a folder";
    const folder = await p.js(`(() => { const r = document.querySelector('#list li.row[data-dir="1"]:not(.is-up)'); if (!r) return null; const b = r.getBoundingClientRect(); return [b.left + 40, b.top + b.height / 2]; })()`);
    if (folder) {
      await p.click(...folder, { count: 2 });
      await sleep(1500);
    }
    await p.move(...away);
    for (const where of folder ? ["in a folder", "at the root"] : ["at the root"]) {
      if (where === "at the root") {
        p.step = "go to the root";
        for (let i = 0; i < 6 && (await p.js(`document.getElementById('up').disabled === false`)); i++) {
          await p.js(`document.getElementById('list').focus()`);
          await p.key("Backspace");
          await sleep(900);
        }
        await p.move(...away);
      }
      // The column of sheet II has the width of sheet I: the map keeps its box, so its blocks do not move.
      await measure(`sheet II ${where}`, () => p.key("2"), 900);
      if (!(await sheetOpen(2))) failures.push(`sheet II ${where}: the sheet did not open`);
      if (ctx.mock) {
        await measure(`only the marked ${where}`, () => click('#key-mode [data-view="only"]'), 900);
        await measure(`on the disk ${where}`, () => click('#key-mode [data-view="disk"]'), 900);
        await measure(`only the marked again ${where}`, () => click('#key-mode [data-view="only"]'), 600);
        await click('#key-mode [data-view="disk"]');
        await sleep(600);
      }
      await measure(`sheet I ${where}`, () => p.key("1"), 900);
      if (!(await sheetOpen(1))) failures.push(`sheet I ${where}: the sheet did not open`);
    }

    // Speed: the draw of the map (Names off and on) and the frame gaps of a pointer sweep, on both sheets at the root.
    const sweep = async () => {
      await p.js(`(() => { window.__gaps = []; let last = performance.now(); window.__gapOn = true; const loop = (t) => { if (!window.__gapOn) return; window.__gaps.push(t - last); last = t; requestAnimationFrame(loop); }; requestAnimationFrame(loop); })()`);
      for (let i = 0; i <= 40; i++) {
        await p.move(box.x + box.w * (0.05 + 0.9 * (i / 40)), box.y + box.h * (0.1 + 0.8 * ((i * 7) % 40) / 40));
        await sleep(30);
      }
      const gaps = await p.js(`(window.__gapOn = false, window.__gaps.slice(2))`);
      await p.move(...away);
      await sleep(300);
      return gaps;
    };
    const draws = async () => {
      await p.js(`performance.clearMeasures('maior:draw')`);
      for (let i = 0; i < 12; i++) {
        await p.key("l");
        await sleep(250);
      }
      return p.js(`performance.getEntriesByName('maior:draw').map((e) => e.duration)`);
    };
    for (const [sheet, key] of [["I", "1"], ["II", "2"]]) {
      p.step = `speed on sheet ${sheet}`;
      await p.key(key);
      await sleep(1000);
      notes.push(`sheet ${sheet} draw: ${stats(await draws())}`);
      notes.push(`sheet ${sheet} pointer sweep frame gaps: ${stats(await sweep())}`);
    }
    await p.key("1");
    if (ctx.mock && !process.env.MAIOR_API) await retryMarkedMap(ctx, p);
    for (const e of p.takeErrors()) failures.push(`${e.kind} ${e.text.slice(0, 160)}`);
  } finally {
    await p.close();
  }
  writeFileSync(join(ctx.out, "frames.json"), JSON.stringify(results, null, 1));
  notes.unshift(`${results.length} switches measured: ${results.map((r) => `${r.action} (${r.repaints} repaints)`).join(", ")}`);
  return { failures, notes };
}
