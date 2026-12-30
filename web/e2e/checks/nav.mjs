// The path line follows the pointer over the map, also with a selection; off the map it shows
// the selection. The menu of the folders above a block opens with a right click, lists folders,
// and Escape closes it. On the way from the map up to the path line the line does not change; a
// folder of the line under the pointer is outlined on the map around the item, and a click on it
// selects it while the line keeps its chain.
import { join } from "node:path";
import { launch, sleep } from "../cdp.mjs";

// The text of the path line, without the size of a level that the pointer or the focus shows.
const LINE_TEXT = `(() => { const l = document.querySelector('.locator').cloneNode(true); for (const e of l.querySelectorAll('.loc-level-size, .loc-callout-size')) e.remove(); return l.textContent; })()`;

export default async function nav(ctx) {
  const failures = [];
  const notes = [];
  const p = await launch({ w: 1600, h: 1000, headed: ctx.headed });
  try {
    p.step = "waiting for the map";
    await p.nav(ctx.with({ theme: "light" }));
    if (!(await p.waitReady())) return { failures: ["the map did not appear"], notes };
    const map = await p.rect(".map-surface");
    const locator = () => p.js(LINE_TEXT);
    const sweep = async (points) => {
      const seen = new Set();
      for (let i = 0; i < points; i++) {
        await p.move(map.x + 5 + ((map.w - 10) * i) / (points - 1), map.y + 5 + ((map.h - 10) * ((i * 7) % points)) / (points - 1));
        await sleep(40);
        seen.add(await locator());
      }
      return seen;
    };
    p.step = "path line with a selection";
    const cx = map.x + map.w * 0.4;
    const cy = map.y + map.h * 0.4;
    await p.click(cx, cy);
    await sleep(600);
    await p.move(map.x + map.w + 150, map.y + 10);
    await sleep(400);
    const pinned = await locator();
    const overMap = await sweep(30);
    if (overMap.size < 2) failures.push("with a selection the path line did not follow the pointer over the map");
    await p.move(map.x + map.w + 150, map.y + 10);
    await sleep(400);
    if ((await locator()) !== pinned) failures.push("off the map the path line does not show the selection");
    await p.key("Escape");
    await sleep(200);
    const free = await sweep(12);
    if (free.size < 2) failures.push("without a selection the path line did not follow the pointer");
    notes.push(`${overMap.size} lines over 30 points with a selection; ${free.size} lines over 12 points without`);

    p.step = "folder menu";
    await p.click(cx, cy, { button: "right" });
    await sleep(500);
    const rows = await p.js(`[...document.querySelectorAll('#menu .chain-row')].map((b) => b.textContent)`);
    if (!(await p.visible("#menu"))) failures.push("the right click opened no menu");
    else if (!rows?.length) failures.push("the menu lists no folder");
    await p.shot(join(ctx.out, "menu.png"));
    await p.key("Escape");
    await sleep(200);
    if (await p.visible("#menu")) failures.push("Escape did not close the menu");
    await travel(p, map, ctx, failures, notes, false);
    await travel(p, map, ctx, failures, notes, true);
    for (const e of p.takeErrors()) failures.push(`${e.kind} ${e.text.slice(0, 160)}`);
  } finally {
    await p.close();
  }
  await selectionMenu(ctx, failures, notes);
  await parentAndReview(ctx, failures, notes);
  await longPressMenu(ctx, failures, notes);
  return { failures, notes };
}

async function selectionMenu(ctx, failures, notes) {
  const url = await ctx.scenario("named-places-dense");
  if (!url) return;
  const p = await launch({ w: 1660, h: 1020, headed: ctx.headed });
  try {
    p.step = "select an ancestor in the index, then dismiss a menu outside";
    await p.nav(ctx.with({ theme: "light", debug: "1" }, url));
    if (!(await p.waitReady())) return failures.push("selection menu: no map");
    await sleep(350);
    const map = await p.rect(".map-surface");
    // A small leaf inside Caches has a name plate. Its labelled ancestor has a corner button.
    const point = [map.x + 267, map.y + 209];
    await p.click(...point);
    await sleep(350);
    const mode = `document.querySelector('.step-plate:not([hidden])')?.dataset.mode`;
    const before = await p.js(mode);
    const r = await p.js(`(() => {
      const row = [...document.querySelectorAll('#list .row')].find(row => row.querySelector('b')?.textContent === "Caches");
      const b = row?.getBoundingClientRect();
      return b && [b.x+32,b.y+b.height/2];
    })()`);
    if (!r) return failures.push("selection menu: no Caches folder");
    await p.click(...r);
    await sleep(340);
    const selected = `document.querySelector('#place .place-name')?.textContent`;
    if (before !== "outside" || (await p.js(mode)) !== "button" || (await p.js(selected)) !== "Caches/") {
      failures.push("selection menu: the folder kept the small file's name plate");
    }
    await p.shot(join(ctx.out, "selected-ancestor.png"), { x: map.x, y: map.y, width: 540, height: 420 });
    await p.click(...point, { button: "right" });
    await sleep(350);
    if (!await p.visible("#menu")) failures.push("selection menu: no context menu");
    const away = [map.x + map.w * .85, map.y + map.h * .7];
    await p.click(...away, { button: "right" });
    await sleep(310);
    if (!await p.visible("#menu")) failures.push("selection menu: right click did not replace the menu");
    await p.click(...point);
    await sleep(330);
    if (await p.visible("#menu") || (await p.js(selected)) !== "Caches/") failures.push("selection menu: outside press acted on the map");
    await p.click(...point);
    await sleep(330);
    if ((await p.js(selected)) === "Caches/") failures.push("selection menu: the next press did not select the file");
    for (const e of p.takeErrors()) failures.push(`selection menu: ${e.kind} ${e.text.slice(0, 120)}`);
    notes.push("reselected an ancestor, replaced and dismissed the menu, then selected a new target");
  } finally {
    await p.close();
  }
}

async function parentAndReview(ctx, failures, notes) {
  const url = await ctx.scenario("named-places");
  if (!url) return;
  const p = await launch({ w: 1450, h: 900, headed: ctx.headed });
  try {
    p.step = "the scanned folder, immediate parent and review of marked items";
    await p.nav(url);
    if (!(await p.waitReady())) return failures.push("navigation: no map");
    const action = async (selector, count = 1) => {
      const r = await p.rect(selector);
      if (!r?.h) throw Error(`navigation: missing ${selector}`);
      await p.click(r.x + Math.min(42, r.w / 2), r.y + r.h / 2, { count });
      await sleep(460);
    };
    const root = `document.querySelector('#scan-root bdi').textContent`;
    const path = await p.js(root);
    if (!path || await p.visible("#up") || await p.visible("#list .is-up")) failures.push("navigation: wrong parent actions at the start");
    await action("#list .row.is-dir", 2);
    const parent = await p.js(`document.querySelector('#list .is-up .up-name')?.textContent`);
    if (!parent || !await p.visible("#up")) failures.push("navigation: a named map needs both parent actions");
    await action("#up");
    const title = await p.js(`document.querySelector('.place-name')?.textContent`);
    if (!title?.startsWith(parent)) failures.push(`navigation: expected ${parent}, got ${title}`);
    await action("#list .is-up");
    if (await p.js(root) !== path) failures.push("navigation: the scanned path changed with the folder");
    if (await p.visible("#up")) await action("#scan-root");
    if (await p.visible("#up")) failures.push("navigation: the scanned folder did not reopen");
    await action("#list .row.is-dir");
    await p.key("m");
    await sleep(440);
    const after = await p.js(`[document.querySelector('#place')?.classList.contains('is-selected'), document.querySelector('#scan-root bdi')?.offsetWidth, document.querySelector('#app')?.dataset.sheet]`);
    if (after[0] || !after[1] || after[2] !== "disk" || !await p.visible("#review-marks")) failures.push("review: mark lost the scanned path or kept the selection");
    await action("#review-marks");
    if (await p.js(`document.querySelector('#app').dataset.sheet`) !== "set" || !await p.visible("#review-root")) failures.push("review: did not open To delete");
    notes.push("reopened the direct parent, returned to the scanned folder and reviewed a new mark");
    for (const e of p.takeErrors()) failures.push(`navigation: ${e.kind} ${e.text.slice(0, 120)}`);
  } finally {
    await p.close();
  }
}

// Chrome sends touchend to the map but can target the generated click
// at a newly opened menu. No menu action is allowed until a new contact.
async function longPressMenu(ctx, failures, notes) {
  const url = await ctx.scenario("long-names");
  if (!url) return;
  const p = await launch({ w: 320, h: 568, headed: ctx.headed });
  try {
    p.step = "release a long press above a mark button on a narrow phone";
    await p.viewport(320, 568, 1, true);
    await p.nav(url);
    if (!(await p.waitReady())) return failures.push("touch: the map did not appear");
    const tap = async (selector) => {
      const r = await p.rect(selector);
      if (!r?.h) throw Error(`touch: missing ${selector}`);
      await p.tap(r.x + Math.min(42, r.w / 2), r.y + r.h / 2);
      await sleep(350);
    };
    await tap("#commands");
    await p.type("long");
    await sleep(400);
    await tap(".commands-found");
    await sleep(550);
    await p.tap(225, 113);
    await sleep(450);
    const current = `document.querySelector('.place-name')?.title`;
    const marks = `document.querySelector('.sheet-switch')?.textContent`;
    const initial = await p.js(current);
    const empty = await p.js(marks);
    if (!initial?.includes("AbstractTransactional")) failures.push("touch: no file selected before long press");
    for (const [x, y] of [[225, 113], [267, 130]]) {
      await p.js(`window.__menuClicks = 0; document.getElementById('menu').onclick = () => window.__menuClicks++`);
      await p.longPress(x, y, 800);
      await sleep(360);
      if (!(await p.visible("#menu"))) failures.push("touch: no menu after holding");
      if ((await p.js("window.__menuClicks")) !== 0 || (await p.js(marks)) !== empty || (await p.js(current)) !== initial) {
        failures.push(`touch: releasing at ${x},${y} acted on the menu`);
      }
      if (x === 267) {
        await p.shot(join(ctx.out, "touch-menu.png"));
        await tap("#menu .chain-row:nth-child(3)");
        if ((await p.js(current)) === initial) failures.push("touch: a fresh tap could not select the ancestor");
      }
      await p.key("Escape");
      await sleep(250);
    }
    notes.push("touch: long press over a row and a mark, followed by a fresh tap");
    for (const e of p.takeErrors()) failures.push(`touch: ${e.kind} ${e.text.slice(0, 120)}`);
  } finally {
    await p.close();
  }
}

const SAMPLER = `(() => {
  window.__travel = { frames: [], on: false, y: 0 };
  addEventListener('pointermove', (e) => (window.__travel.y = e.clientY), true);
  const loop = () => {
    const t = window.__travel;
    if (t.on) t.frames.push({ y: t.y, text: ${LINE_TEXT} });
    requestAnimationFrame(loop);
  };
  requestAnimationFrame(loop);
  return true;
})()`;

/** The box of what the overlay of the map draws (hover and selection marks), in page pixels; null when it is empty. */
const OVERLAY_BOX = `(() => {
  const c = document.querySelector('.map-overlay');
  const r = c.getBoundingClientRect();
  const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
  let x0 = Infinity, y0 = Infinity, x1 = -1, y1 = -1;
  for (let y = 0; y < c.height; y++) for (let x = 0; x < c.width; x++) {
    if (d[(y * c.width + x) * 4 + 3] > 0) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
  }
  if (x1 < 0) return null;
  const sx = r.width / c.width, sy = r.height / c.height;
  return { x0: r.left + x0 * sx, y0: r.top + y0 * sy, x1: r.left + (x1 + 1) * sx, y1: r.top + (y1 + 1) * sy };
})()`;

const CRUMBS = `[...document.querySelectorAll('.locator button[data-act="select"][data-dir]')].filter((b) => !b.closest('[hidden]')).map((b) => { const r = b.getBoundingClientRect(); return { text: b.textContent, x: r.left + r.width / 2, y: r.top + r.height / 2, name: b.classList.contains('loc-name-text') }; })`;

async function travel(p, map, ctx, failures, notes, withSelection) {
  const what = withSelection ? "with a selection" : "without a selection";
  p.step = `travel to the path line ${what}`;
  await p.key("Escape");
  await sleep(200);
  await p.js(SAMPLER);
  // An item along the bottom edge of the map with at least one folder of the shown folder above it.
  let start = null;
  for (let i = 0; i < 40 && !start; i++) {
    const x = map.x + 8 + ((map.w - 16) * i) / 39;
    await p.move(x, map.y + map.h - 4);
    await sleep(60);
    const crumbs = (await p.js(CRUMBS)).filter((c) => !c.name);
    if ((await p.js(`document.querySelector('.locator').dataset.mode`)) === "hover" && crumbs.length > 0) start = { x, y: map.y + map.h - 4 };
  }
  if (!start) return notes.push(`${what}: no item with a folder above it along the bottom edge of the map`);
  if (withSelection) {
    await p.click(start.x, start.y);
    await sleep(600);
  }
  const before = await p.js(LINE_TEXT);
  const line = await p.rect(".locator");
  await p.js(`(window.__travel.frames = [], window.__travel.on = true)`);
  for (let y = start.y; y < line.y + line.h / 2; y += 4) {
    await p.move(start.x, y);
    await sleep(16);
  }
  // The deepest folder above the item: with a selection the shown folder is a folder to select too.
  const crumb = (await p.js(CRUMBS)).filter((c) => !c.name).at(-1);
  if (!crumb) {
    failures.push(`${what}: the path line has no folder to select after the travel`);
    return;
  }
  const lineY = line.y + line.h / 2;
  for (let k = 1; k <= 10; k++) {
    await p.move(start.x + ((crumb.x - start.x) * k) / 10, lineY);
    await sleep(16);
  }
  await sleep(200);
  const frames = await p.js(`(window.__travel.on = false, window.__travel.frames)`);
  const off = frames.filter((f) => f.y >= map.y + map.h);
  if (!off.length) failures.push(`${what}: no frames sampled between the map and the path`);
  const changed = off.filter((f) => f.text !== before);
  notes.push(`${what}: ${off.length} frames off the map on the way to the path line, ${changed.length} with another line`);
  if (changed.length) failures.push(`${what}: the path line changed on the way from the map to the footer in ${changed.length} frames ("${changed[0].text}")`);

  p.step = `outline of a folder of the path line ${what}`;
  const box = await p.js(OVERLAY_BOX);
  const inside = box && start.x >= box.x0 - 1 && start.x <= box.x1 + 1 && start.y >= box.y0 - 1 && start.y <= box.y1 + 1;
  const whole = box && box.x1 - box.x0 >= map.w - 2 && box.y1 - box.y0 >= map.h - 2;
  if (!inside || whole) failures.push(`${what}: the folder ${crumb.text} under the pointer is not outlined around the item on the map (${JSON.stringify(box)})`);
  await p.shot(join(ctx.out, `crumb-outline-${withSelection ? "selected" : "free"}.png`));

  p.step = `select a folder of the path line ${what}`;
  await p.click(crumb.x, crumb.y);
  await sleep(500);
  const after = await p.js(`[${LINE_TEXT}, [...document.querySelectorAll('.locator .is-selected')].map((e) => e.textContent), document.querySelector('#place .place-name')?.textContent]`);
  if (after[0] !== before) failures.push(`${what}: a click on a folder of the path line changed the line: "${after[0]}"`);
  if (after[1].join() !== crumb.text) failures.push(`${what}: the selected folder of the path line is not marked (${after[1].join()})`);
  if (after[2]?.replace(/\/$/, "") !== crumb.text) failures.push(`${what}: the place block does not show the folder selected in the path line (${after[2]})`);
  if (!(await p.visible(".delete-now"))) failures.push(`${what}: no Delete now for the folder selected in the path line`);
  await p.move(map.x + map.w + 150, map.y + 10);
  await sleep(400);
  // The line keeps the way back down to the item: the selected folder is marked in it.
  const pinned = await p.js(`[document.querySelector('.locator').dataset.mode, document.querySelector('.locator .is-selected')?.textContent ?? '']`);
  if (pinned[0] !== "pinned" || pinned[1] !== crumb.text) failures.push(`${what}: away from the footer the path line does not mark the selected folder: ${pinned.join(" ")}`);
}
