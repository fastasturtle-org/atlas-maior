// Up and Down along the trail: a click on a deep file, then Up to the top and Down back to the file.
// The callouts of the path line never meet and never leave the row.
// Each step moves the selection one folder and marks it in the path line; the name tag on the map
// names the selection and has Up at its left end. The side panel has no Where block. The top row,
// the path line, the map, the place block and the index keep their place and height through every
// step and while the pointer sweeps the map. The pointer and the focus on each level of the path
// line show its size (after its rule title, or under its name) with no name moving and no title met.
import { join } from "node:path";
import { launch, sleep } from "../cdp.mjs";
import { CALLOUTS } from "./toprow.mjs";

const BOXES = `(() => {
  const r = (s) => { const e = document.querySelector(s); if (!e || e.hidden) return null; const b = e.getBoundingClientRect(); return { x: b.left, y: b.top, w: b.width, h: b.height }; };
  return {
    topbar: r('.topbar'), line: r('.locator'), map: r('.map-surface'),
    notesClash: ${CALLOUTS}.clash, place: r('#place'), index: r('.index .head h2'),
    where: !!document.getElementById('where') || [...document.querySelectorAll('#panel h2')].some((h) => /^where$/i.test(h.textContent.trim())),
    selected: [...document.querySelectorAll('.locator .is-selected')].map((e) => e.dataset.full ?? e.textContent).join(),
    plate: document.querySelector('.step-plate:not([hidden])')?.textContent ?? '',
    name: document.querySelector('#place .place-name')?.textContent ?? '',
    wraps: (() => { const l = document.querySelector('.locator'); return l ? l.scrollHeight > l.clientHeight + 1 : false; })(),
  };
})()`;

/** The levels of the path line with an id: the center of each name, and whether a rule names it. */
const LEVELS = `[...document.querySelectorAll('.locator [data-level]')].filter((e) => !e.closest('[hidden]')).map((e) => { const b = e.getBoundingClientRect(); return { id: e.dataset.level, x: b.left + b.width / 2, y: b.top + b.height / 2, named: e.classList.contains('is-named'), leaf: e.classList.contains('loc-name-text') }; })`;

/** What the line shows for the level in focus: its size, where, and whether it meets a name or a seen title. */
const LEVEL_SIZE = `(() => {
  const l = document.querySelector('.locator');
  const lb = l.getBoundingClientRect();
  const seen = (e) => { const s = getComputedStyle(e); return s.display !== 'none' && s.visibility !== 'hidden' && !e.closest('.is-hushed'); };
  const meets = (a, b) => a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
  const fig = l.querySelector('.loc-level-size, .loc-callout-size');
  const box = fig?.closest('.loc-callout-label') ?? fig;
  const b = box?.getBoundingClientRect();
  const names = [...l.querySelectorAll('.loc-seg, .loc-name-text, .loc-size')].filter((e) => !e.closest('[hidden]')).map((e) => e.getBoundingClientRect());
  const titles = [...l.querySelectorAll('.loc-callout-label')].filter((e) => e !== box && seen(e)).map((e) => e.getBoundingClientRect());
  return {
    text: fig?.textContent ?? null,
    inTitle: !!fig?.closest('.loc-callout-label'),
    inside: !b || (b.left >= lb.left - 0.5 && b.right <= lb.right + 0.5 && b.top >= lb.top - 0.5 && b.bottom <= lb.bottom + 0.5),
    onName: !!b && names.some((n) => meets(b, { left: n.left, right: n.right, top: n.top + 3, bottom: n.bottom - 3 })),
    onTitle: !!b && titles.some((t) => meets(b, t)),
    heads: [...l.querySelectorAll('.loc-seg, .loc-name-text')].map((e) => Math.round(e.getBoundingClientRect().left * 100) / 100).join(','),
    line: [lb.top, lb.height].join(','),
  };
})()`;

const same = (a, b, eps = 0.5) => (!a && !b) || (a && b && ["x", "y", "w", "h"].every((k) => a[k] === undefined || Math.abs(a[k] - b[k]) <= eps));

export default async function climb(ctx) {
  const failures = [];
  const notes = [];
  for (const size of [{ w: 1280, h: 800 }, { w: 1024, h: 760 }]) {
    const where = `${size.w}x${size.h}`;
    const p = await launch({ w: size.w, h: size.h, headed: ctx.headed });
    try {
      p.step = `${where}: waiting for the map`;
      await p.nav(ctx.with({ theme: "light" }));
      if (!(await p.waitReady())) {
        failures.push(`${where}: the map did not appear`);
        continue;
      }
      const map = await p.rect(".map-surface");
      p.step = `${where}: find a file three folders deep`;
      let start = null;
      for (let j = 0; j < 10 && !start; j++) {
        for (let i = 0; i < 14 && !start; i++) {
          const x = map.x + map.w * ((i + 0.5) / 14);
          const y = map.y + map.h * ((j + 0.5) / 10);
          await p.click(x, y);
          await sleep(350);
          // The shown folder and three levels below it, the file at the end selected.
          const rows = await p.js(`document.querySelectorAll('.locator button[data-act="select"]').length`);
          const leaf = await p.js(`!!document.querySelector('.locator .loc-name-text.is-selected') && !document.querySelector('.locator .loc-name.is-dir')`);
          if (rows >= 4 && leaf) start = { x, y };
          else {
            await p.key("Escape");
            await sleep(100);
          }
        }
      }
      if (!start) {
        failures.push(`${where}: no file three folders deep on the map`);
        continue;
      }
      await p.move(map.x + map.w + 40, map.y + 10);
      await sleep(400);
      const first = await p.js(BOXES);
      const states = [first];
      p.step = `${where}: Up to the top`;
      for (let k = 0; k < 12; k++) {
        await p.key("ArrowUp");
        await sleep(450);
        const s = await p.js(BOXES);
        if (s.name === states.at(-1).name) break;
        states.push(s);
      }
      const ups = states.length - 1;
      await p.shot(join(ctx.out, `${where}-top.png`));
      p.step = `${where}: Down back to the file`;
      for (let k = 0; k < ups; k++) {
        await p.key("ArrowDown");
        await sleep(450);
        states.push(await p.js(BOXES));
      }
      const back = states.at(-1);
      if (ups < 2) failures.push(`${where}: Up moved the selection ${ups} times from a file three folders deep`);
      if (Math.abs(first.topbar.h - 54) > 0.5) failures.push(`${where}: the top row is ${first.topbar.h} px tall, expected 54`);
      if (back.name !== first.name) failures.push(`${where}: Down did not come back to the file: "${back.name}" after "${first.name}"`);
      for (const [k, s] of states.entries()) {
        const what = `${where} step ${k} ("${s.name}")`;
        if (!same(s.topbar, first.topbar)) failures.push(`${what}: the top row moved`);
        if (!same(s.line, first.line)) failures.push(`${what}: the path line moved or changed its height`);
        if (s.notesClash) failures.push(`${what}: two callouts of the path line meet, or one runs out of the row`);
        if (!same(s.map, first.map)) failures.push(`${what}: the map moved`);
        if (s.where) failures.push(`${what}: the side panel has a Where block`);
        if (!same(s.place, first.place)) failures.push(`${what}: the place block moved or changed its height`);
        if (!same(s.index, first.index)) failures.push(`${what}: the index moved`);
        if (s.wraps) failures.push(`${what}: the path line wrapped`);
        if (!s.selected) failures.push(`${what}: the path line marks no selected level`);
        else if (s.selected.replace(/\/$/, "") !== s.name.replace(/\/$/, "") && !s.name.includes("…") && !s.selected.includes("…")) failures.push(`${what}: the path line marks "${s.selected}", the place block shows "${s.name}"`);
      }
      const plates = states.slice(0, ups).filter((s) => !s.plate.startsWith("↑"));
      if (plates.length) failures.push(`${where}: no name tag with Up in ${plates.length} of ${ups} steps`);
      if (states[ups].plate) failures.push(`${where}: a plate at the top of the trail: "${states[ups].plate}"`);
      notes.push(`${where}: ${ups} steps up and back; top row ${first.topbar.h} px, path line ${first.line.h} px, place block ${first.place.h} px`);

      // Pointer activation can leave keyboard focus on a button. It must not swallow the next step.
      p.step = `${where}: toolbar, keyboard and pointer on the Up button`;
      const click = async (selector) => {
        const r = await p.rect(selector);
        if (!r?.w) return failures.push(`${where}: no ${selector}`);
        await p.click(r.x + r.w / 2, r.y + r.h / 2);
        await sleep(350);
      };
      await click("#names");
      await click("#names");
      await p.key("ArrowUp");
      await sleep(350);
      if ((await p.js(BOXES)).name !== states[1]?.name) failures.push(`${where}: Up after a toolbar click did not widen`);
      await p.key("ArrowDown");
      await sleep(300);
      const arrow = await p.rect(".step-up");
      await p.click(arrow.x + arrow.w / 2, arrow.y + arrow.h / 2);
      await sleep(300);
      if ((await p.js(BOXES)).name !== states[1]?.name) failures.push(`${where}: clicking Up missed the parent`);
      if (!same(arrow, await p.rect(".step-up"))) failures.push(`${where}: the Up button moved after the first step`);
      await p.click(arrow.x + arrow.w / 2, arrow.y + arrow.h / 2);
      await sleep(350);
      if ((await p.js(BOXES)).name !== states[2]?.name) failures.push(`${where}: Up on the map missed the second folder`);
      for (let k = 1; k >= 0; k--) {
        await p.key("ArrowDown");
        await sleep(350);
        if ((await p.js(BOXES)).name !== states[k]?.name) failures.push(`${where}: Down after clicking Up missed step ${k}`);
      }
      await p.move(map.x + map.w + 40, map.y + 10);
      await sleep(250);

      p.step = `${where}: the size of each level of the path line`;
      const rest = await p.js(LEVEL_SIZE);
      const levels = await p.js(LEVELS);
      let sized = 0;
      let titled = 0;
      for (const lv of levels) {
        await p.move(lv.x, lv.y);
        await sleep(250);
        const s = await p.js(LEVEL_SIZE);
        const what = `${where} level ${lv.id}`;
        if (s.text) sized++;
        if (s.text && s.inTitle) titled++;
        if (!s.text && !lv.leaf) failures.push(`${what}: the pointer on the level shows no size`);
        if (s.text && !/\d/.test(s.text)) failures.push(`${what}: the size reads "${s.text}"`);
        if (lv.named && s.text && !s.inTitle) failures.push(`${what}: the size of a level with a rule title is not with the title`);
        if (!s.inside) failures.push(`${what}: the size leaves the path line`);
        if (s.onName) failures.push(`${what}: the size covers a name`);
        if (s.onTitle) failures.push(`${what}: the size meets a rule title`);
        if (s.heads !== rest.heads || s.line !== rest.line) failures.push(`${what}: a name or the path line moved when the size showed`);
      }
      await p.move(map.x + map.w + 40, map.y + 10);
      await sleep(300);
      if ((await p.js(LEVEL_SIZE)).text) failures.push(`${where}: the size of a level stays after the pointer left the line`);
      const button = levels.findIndex((lv) => !lv.leaf);
      if (button >= 0) {
        await p.js(`document.querySelectorAll('.locator [data-level]')[${button}].focus()`);
        await sleep(200);
        if (!(await p.js(LEVEL_SIZE)).text) failures.push(`${where}: the keyboard focus on a level shows no size`);
        await p.js(`document.activeElement.blur()`);
      }
      notes.push(`${where}: ${sized} of ${levels.length} levels showed a size, ${titled} with the rule title`);

      p.step = `${where}: pointer over the map with a selection`;
      const sweep = [];
      for (let i = 0; i <= 40; i++) {
        await p.move(map.x + 6 + ((map.w - 12) * i) / 40, map.y + 6 + ((map.h - 12) * ((i * 7) % 40)) / 40);
        await sleep(30);
        if (i % 4 === 0) sweep.push(await p.js(BOXES));
      }
      const moved = sweep.filter((s) => !same(s.line, first.line) || s.notesClash || !same(s.topbar, first.topbar) || !same(s.place, first.place) || !same(s.index, first.index) || s.wraps);
      if (moved.length) failures.push(`${where}: the top row, the path line, the place block or the index moved in ${moved.length} of ${sweep.length} samples of the sweep`);
      for (const e of p.takeErrors()) failures.push(`${where}: ${e.kind} ${e.text.slice(0, 160)}`);
    } finally {
      await p.close();
    }
  }
  return { failures, notes };
}
