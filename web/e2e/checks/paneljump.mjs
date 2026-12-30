// The index heading and its rows keep their place when the selection changes (a folder, a file,
// another folder, Escape), at three window widths and the smallest, first and largest panel: the
// place block keeps one height whether it has a rule line and dates or not, and there is no Where
// block. The map never moves.
import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

const PROBE = `(() => {
  const list = document.getElementById('list');
  const rows = [...list.querySelectorAll('li.row')];
  return {
    indexTop: document.querySelector('.index .head h2').getBoundingClientRect().top,
    place: document.getElementById('place').getBoundingClientRect().height,
    where: !!document.getElementById('where'),
    map: (() => { const m = document.getElementById('map').getBoundingClientRect(); return [m.left, m.top, m.width, m.height].map(Math.round).join(','); })(),
    rowTops: rows.slice(0, 4).map((r) => r.getBoundingClientRect().top),
    rowHeights: rows.slice(0, 40).map((r) => r.getBoundingClientRect().height).join(','),
    listScroll: list.scrollTop,
    title: document.querySelector('#place h2')?.textContent ?? '',
  };
})()`;

// Every top of the heading while the panel changes, from a mutation observer.
const WATCH = `(() => {
  window.__tops = [];
  const h = document.querySelector('.index .head h2');
  window.__watch?.disconnect();
  window.__watch = new MutationObserver(() => window.__tops.push(h.getBoundingClientRect().top));
  window.__watch.observe(document.querySelector('.panel-body'), { subtree: true, childList: true, attributes: true, characterData: true });
  return true;
})()`;

const ROW = (dir, n) => `(() => {
  const L = document.getElementById('list').getBoundingClientRect();
  const rows = [...document.querySelectorAll('#list li.row:not(.is-up)')].filter((r) => {
    const b = r.getBoundingClientRect();
    return b.top >= L.top && b.bottom <= L.bottom && r.dataset.dir === ${JSON.stringify(dir)};
  });
  const r = rows[${n}];
  if (!r) return null;
  const b = r.getBoundingClientRect();
  return [b.left + 40, b.top + b.height / 2];
})()`;

export default async function paneljump(ctx) {
  const failures = [];
  const notes = [];
  for (const width of [1280, 1600, 2000]) {
    for (const panel of ["min", "initial", "max"]) {
      const tag = `${width} panel ${panel}`;
      const p = await launch({ w: width, h: 1000, headed: ctx.headed });
      p.step = tag;
      try {
        const url = ctx.with({ theme: "light" });
        await p.nav(url);
        await p.waitReady();
        const limits = await p.js(`(() => { const e = document.querySelector('[aria-valuemin]'); return e ? { min: e.getAttribute('aria-valuemin'), max: e.getAttribute('aria-valuemax') } : null; })()`);
        if (panel !== "initial" && limits) {
          await p.js(`localStorage.setItem('maior.panel.width', '${limits[panel]}')`);
          await p.nav(url);
          await p.waitReady();
        }
        // Into the first folder, where the index has folders and files.
        const folder = await p.js(ROW("1", 0));
        if (!folder) {
          notes.push(`${tag}: no folder row`);
          continue;
        }
        await p.click(...folder, { count: 2 });
        await until(() => p.js(`location.hash.length > 1`), { timeout: 5000 });
        await sleep(1500);
        await p.js(WATCH);
        const steps = [];
        const step = async (name) => {
          p.step = `${tag}: ${name}`;
          await sleep(700);
          steps.push({ name, ...(await p.js(PROBE)), tops: await p.js(`window.__tops.splice(0)`) });
        };
        await step("in the folder");
        for (const [name, dir, n] of [["select a folder", "1", 0], ["select a file", "0", 0], ["select another folder", "1", 1]]) {
          const at = await p.js(ROW(dir, n));
          if (!at) continue;
          await p.click(...at);
          await step(name);
        }
        await p.key("Escape");
        await step("Escape");
        const base = steps[0];
        let before = base;
        for (const s of steps.slice(1)) {
          const moves = [
            Math.abs(s.indexTop - base.indexTop),
            Math.abs(s.listScroll - base.listScroll),
            ...s.rowTops.map((t, i) => Math.abs(t - (base.rowTops[i] ?? t))),
          ];
          const most = Math.max(0, ...moves);
          if (most > 1) failures.push(`${tag}, ${s.name}: the index moved by ${most.toFixed(1)} px`);
          if (Math.abs(s.place - base.place) > 0.5) failures.push(`${tag}, ${s.name}: the place block is ${s.place} px tall, not ${base.place}`);
          if (s.where) failures.push(`${tag}, ${s.name}: the side panel has a Where block`);
          // Between two steps the index is at the place of one of them, never in between.
          const between = s.tops.filter((t) => Math.abs(t - before.indexTop) > 1 && Math.abs(t - s.indexTop) > 1);
          if (between.length) failures.push(`${tag}, ${s.name}: the index stood in between at ${between.map((t) => t.toFixed(1)).join(", ")}`);
          if (s.rowHeights !== base.rowHeights) failures.push(`${tag}, ${s.name}: row heights changed`);
          if (s.map !== base.map) failures.push(`${tag}, ${s.name}: the map moved (${base.map} -> ${s.map})`);
          before = s;
        }
        if (panel === "initial") await p.shot(join(ctx.out, `${width}.png`));
        for (const e of p.takeErrors()) failures.push(`${tag}: ${e.kind} ${e.text.slice(0, 160)}`);
      } finally {
        await p.close();
      }
    }
  }
  return { failures, notes };
}
