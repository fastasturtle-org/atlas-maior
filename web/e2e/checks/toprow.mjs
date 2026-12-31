// Sweep the map with the pointer. The masthead, footer and map stay put,
// the path follows the pointer without a popup and returns to the selection on exit.
import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

/**
 * The callouts of the path line: key (the path to the folder), its name, rule, leader and title as
 * they are seen. clash: a mark out of the row, two titles meet, a title or a leader meets a name (a
 * leader may start at its own name), a rule that does not span its name, or a title above the footer or below the window.
 */
export const CALLOUTS = `(() => {
  const l = document.querySelector('.locator');
  if (!l) return { list: [], clash: false };
  const lb = l.getBoundingClientRect();
  const box = (e) => { if (!e) return null; const r = e.getBoundingClientRect(); return r.width || r.height ? { x: r.left, y: r.top, w: r.width, h: r.height } : null; };
  const seen = (e) => { if (!e) return false; const s = getComputedStyle(e); return s.display !== 'none' && s.visibility !== 'hidden'; };
  const meets = (a, b) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
  const names = [...l.querySelectorAll('.loc-seg, .loc-name-text')].filter((e) => !e.closest('[hidden]'));
  const list = [...l.querySelectorAll('.loc-callout')].map((c) => {
    const leader = c.querySelector('.loc-callout-leader');
    const label = c.querySelector('.loc-callout-label');
    return { key: c.dataset.key, name: box(names.find((e) => e.dataset.callout === c.dataset.key)), rule: box(c.querySelector('.loc-callout-rule')), leader: seen(leader) ? box(leader) : null, label: seen(label) ? box(label) : null };
  });
  const shown = list.filter((c) => c.label);
  const out = list.some((c) => [c.rule, c.leader, c.label].some((b) => b && (b.y < lb.top - 0.5 || b.y + b.h > lb.bottom + 0.5 || b.x < lb.left - 0.5 || b.x + b.w > lb.right + 0.5)));
  const meet = shown.some((a, i) => shown.slice(i + 1).some((b) => meets(a.label, b.label)));
  const onName = list.some((c) => names.some((n) => { const r = n.getBoundingClientRect(); const inner = { x: r.left, y: r.top + 3, w: r.width, h: r.height - 6 }; return (c.label && meets(c.label, inner)) || (c.leader && n.dataset.callout !== c.key && meets(c.leader, inner)); }));
  const span = list.some((c) => c.rule && c.name && (Math.abs(c.rule.x - c.name.x) > 0.5 || Math.abs(c.rule.w - c.name.w) > 0.5));
  const frame = document.querySelector('#map')?.getBoundingClientRect().bottom ?? 0;
  const air = shown.some((c) => c.label.y < frame - 0.5 || c.label.y + c.label.h > innerHeight + 0.5);
  return { list, clash: out || meet || onName || span || air, why: [out && 'out', meet && 'meet', onName && 'on a name', span && 'span', air && 'air'].filter(Boolean).join(' ') };
})()`;

const SAMPLER = `(() => {
  if (window.__row) return true;
  const rect = (sel) => { const e = document.querySelector(sel); if (!e || e.hidden || e.closest('[hidden]')) return null; const r = e.getBoundingClientRect(); return r.width || r.height ? { x: r.left, y: r.top, w: r.width, h: r.height } : null; };
  const sample = () => {
    const line = document.querySelector('.locator');
    const tip = document.getElementById('tooltip');
    return {
      topbar: rect('.topbar'),
      line: rect('.locator'),
      map: rect('.map-surface'),
      size: document.querySelector('.loc-size')?.textContent ? rect('.loc-size') : null,
      seg: rect('.loc-seg'),
      heads: [...document.querySelectorAll('.loc-seg')].filter((e) => !e.closest('[hidden]')).map((e) => ({ key: e.dataset.full, x: e.getBoundingClientRect().left, text: e.textContent })),
      nameSize: document.querySelector('.loc-name') ? getComputedStyle(document.querySelector('.loc-name')).fontSize : '',
      mode: line?.dataset.mode ?? '',
      text: line?.textContent ?? '',
      wraps: line ? line.scrollHeight > line.clientHeight + 1 : false,
      // The plate of the folder above is a control: over it the map has no item and no tooltip.
      onPlate: !!document.querySelector('.step-plate:hover'),
      callouts: ${CALLOUTS},
      tip: !!tip && !tip.hidden,
    };
  };
  window.__row = { frames: [], on: false, sample };
  const loop = () => { if (window.__row.on) window.__row.frames.push(sample()); requestAnimationFrame(loop); };
  requestAnimationFrame(loop);
  return true;
})()`;

const same = (a, b, eps = 0.5) => (!a && !b) || (a && b && Math.abs(a.x - b.x) <= eps && Math.abs(a.y - b.y) <= eps && Math.abs(a.w - b.w) <= eps && Math.abs(a.h - b.h) <= eps);

async function run(ctx, size, failures, notes) {
  const p = await launch({ w: size.w, h: size.h, headed: ctx.headed });
  const where = `${size.w}x${size.h}${size.scenario ? ` ${size.scenario}` : ""}`;
  try {
    p.step = `${where}: waiting for the map`;
    const address = size.scenario ? await ctx.scenario(size.scenario) : ctx.url;
    if (!address) return;
    await p.nav(ctx.with({ theme: "light" }, address));
    if (!(await p.waitReady())) return failures.push(`${where}: the map did not appear`);
    await p.js(SAMPLER);
    const map = await p.rect(".map-surface");
    const at = (fx, fy) => [map.x + map.w * fx, map.y + map.h * fy];
    p.step = `${where}: select a block`;
    await p.click(...at(0.5, 0.5));
    await sleep(700);
    await p.move(map.x + map.w + 150, map.y + 10);
    await sleep(500);
    const selected = await p.text(".locator");

    p.step = `${where}: pointer over the map`;
    await p.move(...at(0.08, 0.1));
    await sleep(900);
    await p.js(`(window.__row.frames = [window.__row.sample()], window.__row.on = true)`);
    const steps = 80;
    for (let i = 0; i <= steps; i++) {
      const t = i / steps;
      await p.move(...at(0.08 + 0.84 * t, 0.1 + 0.8 * ((i * 7) % steps) / steps));
      await sleep(25);
    }
    await sleep(300);
    const frames = await p.js(`(window.__row.on = false, window.__row.frames)`);
    const first = frames[0];
    const counts = { topbar: 0, line: 0, clash: 0, head: 0, fitMoves: 0, headMoves: 0, map: 0, baseline: 0, segment: 0, mode: 0, wraps: 0, popups: 0 };
    // A callout of a folder that stays on the path keeps its place to the pixel while the rest of the path changes.
    const near = (a, b) => (!a && !b) || (a && b && Math.abs(a.x - b.x) <= 0.01 && Math.abs(a.y - b.y) <= 0.01 && Math.abs(a.w - b.w) <= 0.01);
    frames.forEach((f, i) => {
      if (i === 0) return;
      const before = new Map(frames[i - 1].callouts.list.map((c) => [c.key, c]));
      for (const c of f.callouts.list) {
        const b = before.get(c.key);
        if (!b) continue;
        // A tighter fit of a longer path moves the names of the head: their callouts go with them.
        if (!near(b.name, c.name)) {
          counts.fitMoves++;
          continue;
        }
        if (!near(b.rule, c.rule) || (b.label && c.label && !near(b.label, c.label))) counts.head++;
      }
      // The folders that two lines share from the start keep their place and their text.
      const a = frames[i - 1].heads;
      for (let k = 0; k < Math.min(a.length, f.heads.length) && a[k].key === f.heads[k].key; k++) {
        if (Math.abs(a[k].x - f.heads[k].x) > 0.01 || a[k].text !== f.heads[k].text) {
          counts.headMoves++;
          break;
        }
      }
    });
    let baseline = null;
    let segTop = null;
    // The frame after the pointer leaves the plate has no hover yet: it counts as on the plate.
    frames.forEach((f, i) => (f.nearPlate = f.onPlate || (i > 0 && frames[i - 1].onPlate)));
    for (const f of frames) {
      if (!same(f.topbar, first.topbar)) counts.topbar++;
      if (!same(f.line, first.line)) counts.line++;
      if (f.callouts.clash) counts.clash++;
      if (!same(f.map, first.map)) counts.map++;
      if (f.size) {
        baseline ??= f.size.y + f.size.h;
        if (Math.abs(f.size.y + f.size.h - baseline) > 0.5) counts.baseline++;
      }
      if (f.seg) {
        segTop ??= f.seg.y;
        if (Math.abs(f.seg.y - segTop) > 0.5) counts.segment++;
      }
      if (f.mode !== "hover" && !f.nearPlate) counts.mode++;
      if (f.wraps) counts.wraps++;
      if (f.tip) counts.popups++;
    }
    const texts = new Set(frames.map((f) => f.text));
    const sizes = new Set(frames.map((f) => f.nameSize));
    notes.push(`${where}: ${frames.length} frames (${frames.filter((f) => f.callouts.list.length > 0).length} with callouts, ${frames.filter((f) => f.callouts.list.some((c) => !c.label)).length} with a rule only), the head of the path moved in ${counts.headMoves} frame changes, ${texts.size} path lines, name sizes ${[...sizes].join(" ")}, top row ${first.topbar?.h.toFixed(0)} px`);
    if (sizes.size > 1) failures.push(`${where}: the name of the path line changed its size: ${[...sizes].join(" ")}`);
    if (counts.topbar) failures.push(`${where}: the top row moved or changed its size in ${counts.topbar} frames`);
    if (counts.line) failures.push(`${where}: the path line moved or changed its height in ${counts.line} frames`);
    if (counts.map) failures.push(`${where}: the map moved in ${counts.map} frames`);
    if (counts.clash) failures.push(`${where}: callouts of the path line met or left the row in ${counts.clash} frames (${[...new Set(frames.map((f) => f.callouts.why).filter(Boolean))].join(", ")})`);
    if (counts.head) failures.push(`${where}: a callout of a folder that stayed on the path moved ${counts.head} times while its name stayed`);
    if (counts.fitMoves) notes.push(`${where}: ${counts.fitMoves} times a folder of the head moved with a tighter fit of the path, its callout with it`);
    if (counts.baseline) failures.push(`${where}: the baseline of the path line moved in ${counts.baseline} frames`);
    if (counts.segment) failures.push(`${where}: the folders of the path line moved up or down in ${counts.segment} frames`);
    if (counts.mode) failures.push(`${where}: the path line left the item under the pointer in ${counts.mode} frames`);
    if (counts.wraps) failures.push(`${where}: the path line wrapped in ${counts.wraps} frames`);
    if (counts.popups) failures.push(`${where}: a popup obscured the map in ${counts.popups} frames`);
    if (texts.size < 3) failures.push(`${where}: the path line did not follow the pointer (${texts.size} lines)`);
    await p.shot(join(ctx.out, `${where}-pointer.png`));

    p.step = `${where}: pointer off the map`;
    await p.move(map.x + map.w + 150, map.y + 10);
    await sleep(500);
    const off = await p.js(`[document.querySelector('.locator').dataset.mode, document.querySelector('.locator').textContent]`);
    if (off[0] !== "pinned" || off[1] !== selected) failures.push(`${where}: off the map the path line is not the selection: ${off[0]} "${off[1]}"`);
    const after = await p.rect(".map-surface");
    if (!same(after, map)) failures.push(`${where}: the map moved when the pointer left it`);
    for (const e of p.takeErrors()) failures.push(`${where}: ${e.kind} ${e.text.slice(0, 160)}`);
  } finally {
    await p.close();
  }
}

/** The path and its rule titles always use upright faces. */
async function upright(ctx, failures, notes) {
  const address = await ctx.scenario("entities");
  if (!address) return;
  const p = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    p.step = "upright: waiting for the map";
    await p.nav(ctx.with({ theme: "light" }, `${address}#${encodeURI("/Users/demo/work/dirtree/target/debug")}`));
    if (!(await p.waitReady())) return failures.push("upright: the map did not appear");
    const map = await p.rect(".map-surface");
    await p.click(map.x + map.w / 2, map.y + map.h / 2);
    await sleep(600);
    await p.send("DOM.enable");
    await p.send("CSS.enable");
    const doc = await p.send("DOM.getDocument", { depth: -1 });
    const found = await p.send("DOM.querySelector", { nodeId: doc.result.root.nodeId, selector: ".loc-callout-label" });
    if (!found.result?.nodeId) return failures.push("upright: no rule title in the path line");
    const fonts = (await p.send("CSS.getPlatformFontsForNode", { nodeId: found.result.nodeId })).result.fonts;
    const names = fonts.map((f) => f.postScriptName || f.familyName);
    notes.push(`upright: the rule titles use ${names.join(", ")}`);
    const clipped = await p.js(`[...document.querySelectorAll('.loc-callout-title')].some((title) => {
      const label = title.parentElement;
      return getComputedStyle(label).overflowY === 'hidden' ||
        title.clientHeight < parseFloat(getComputedStyle(title).lineHeight) + 2;
    })`);
    if (clipped) failures.push("callout title has no room for descenders");
    const slant = await p.js(`[...document.querySelectorAll('.loc-callout-label, .loc-callout-title, .loc-name-text, .loc-seg')].some((e) => getComputedStyle(e).fontStyle !== 'normal')`);
    if (!fonts.length || slant || names.some((n) => /italic|oblique/i.test(n))) failures.push(`upright: check the face of the path and its titles (${names.join(", ")})`);
  } finally {
    await p.close();
  }
}

/**
 * The pointer on each name with a rule and on each rule, in a path of four rule folders close
 * together (long-names: gotools / go / build / tmp): the path text does not move, the rule darkens,
 * a title with no room shows with its leader, and no two seen titles meet.
 */
async function hoverRules(ctx, failures, notes) {
  const address = await ctx.scenario("long-names");
  if (!address) return;
  const p = await launch({ w: 1280, h: 800, headed: ctx.headed });
  const where = "hover on rules 1280x800 long-names";
  try {
    p.step = `${where}: waiting for the map`;
    await p.nav(ctx.with({ theme: "light" }, `${address}#${encodeURI("/Users/demo/work/gotools/go/build/tmp")}`));
    if (!(await p.waitReady())) return failures.push(`${where}: the map did not appear`);
    const map = await p.rect(".map-surface");
    await p.move(map.x + map.w + 150, map.y + 10);
    await sleep(500);
    const STATE = `(() => ({ heads: [...document.querySelectorAll('.loc-seg, .loc-name-text')].filter((e) => !e.closest('[hidden]')).map((e) => { const r = e.getBoundingClientRect(); return [e.textContent, r.left, r.top]; }), line: (() => { const r = document.querySelector('.locator').getBoundingClientRect(); return [r.left, r.top, r.width, r.height]; })(), callouts: ${CALLOUTS}, shown: document.querySelector('.loc-callout.is-shown')?.dataset.key ?? null, covered: document.querySelectorAll('.loc-callout.is-covered').length, marks: document.querySelector('.loc-callout.is-shown .loc-callout-marks') ? getComputedStyle(document.querySelector('.loc-callout.is-shown .loc-callout-marks')).opacity : null }))()`;
    const rest = await p.js(STATE);
    const targets = await p.js(`[...document.querySelectorAll('.loc-callout')].flatMap((c) => { const n = [...document.querySelectorAll('.loc-seg, .loc-name-text')].find((e) => e.dataset.callout === c.dataset.key); const h = c.querySelector('.loc-callout-hit').getBoundingClientRect(); const r = n.getBoundingClientRect(); return [{ key: c.dataset.key, bare: c.classList.contains('is-bare'), on: 'name', x: r.left + r.width / 2, y: r.top + r.height / 2 }, { key: c.dataset.key, bare: c.classList.contains('is-bare'), on: 'rule', x: h.left + h.width / 2, y: h.top + h.height / 2 }]; })`);
    if (targets.length < 6) failures.push(`${where}: ${targets.length / 2} callouts, not 4`);
    if (rest.callouts.clash) failures.push(`${where}: at rest the callouts clash (${rest.callouts.why})`);
    let bare = 0;
    for (const t of targets) {
      p.step = `${where}: pointer on the ${t.on} of ${t.key}`;
      await p.move(t.x, t.y);
      await sleep(250);
      const s = await p.js(STATE);
      const what = `${where}: pointer on the ${t.on} of ${t.key.split("/").pop()}`;
      if (JSON.stringify(s.heads) !== JSON.stringify(rest.heads) || JSON.stringify(s.line) !== JSON.stringify(rest.line)) failures.push(`${what}: the path text moved`);
      if (s.shown !== t.key) failures.push(`${what}: its callout is not marked (${s.shown})`);
      if (s.callouts.clash) failures.push(`${what}: the callouts clash (${s.callouts.why})`);
      const mine = s.callouts.list.find((c) => c.key === t.key);
      if (!mine?.label || !mine?.leader) failures.push(`${what}: its title or leader is not shown`);
      if (t.bare) {
        bare++;
        if (t.on === "name") await p.shot(join(ctx.out, `${where}-${t.key.split("/").pop()}.png`));
      }
    }
    notes.push(`${where}: ${targets.length / 2} callouts, ${bare / 2} with a rule only; the pointer on each name and rule moved no path text`);
    for (const e of p.takeErrors()) failures.push(`${where}: ${e.kind} ${e.text.slice(0, 160)}`);
  } finally {
    await p.close();
  }
}

/** Marking a folder adds Review and Undo alongside the age key and any access warning. */
async function ageNotices(ctx, failures) {
  if (!ctx.mock) return;
  const p = await launch({ w: 1366, h: 768, headed: ctx.headed });
  const click = async (selector, count = 1) => {
    const r = await p.rect(selector);
    if (!r?.w) throw Error(`${p.step}: missing ${selector}`);
    await p.click(r.x + r.w / 2, r.y + r.h / 2, { count });
  };
  try {
    for (const [scenario, theme] of [["set-warnings", "light"], ["partial-windows", "dark"]]) {
      p.step = `Age with review and notices: ${scenario}`;
      await p.viewport(1366, 768);
      await p.nav(ctx.with({ theme }, await ctx.scenario(scenario)));
      if (!(await p.waitReady())) throw Error("the map did not appear");
      if (scenario === "partial-windows") {
        const edge = await p.rect("#panel-edge");
        const x = edge.x + edge.w / 2;
        await p.mouse("mousePressed", x, 200, { button: "left", buttons: 1 });
        await p.mouse("mouseMoved", x - 60, 200, { button: "left", buttons: 1 });
        await p.mouse("mouseReleased", x - 60, 200, { button: "left" });
        await sleep(350);
      }
      await click("#list .row", 2);
      if (!(await until(() => p.visible("#up"), { timeout: 5000 }))) throw Error("the folder did not open");
      await click("#key-mode [data-mode=age]");
      const before = await p.text("#review-marks b");
      await click(".set-toggle");
      if (!(await until(() => p.visible("#status-message .notice-action"), { timeout: 5000 }))) throw Error("missing Undo");
      for (const width of [1366, 1322, 1200, 1600, 1024, 700]) {
        await p.viewport(width, 768);
        await sleep(180);
        const clipped = await p.js(`(() => {
          const selectors = ["#scan-root", "#status-message .notice-action", "#commands", "#rescan", "#names"];
          if (${scenario === "partial-windows"}) selectors.push("#scan-access");
          return selectors.filter(selector => {
            const el = document.querySelector(selector);
            const r = el.getBoundingClientRect();
            return r.width < 12 || r.right > innerWidth || el.scrollWidth > el.clientWidth + 1 ||
              !el.contains(document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2));
          });
        })()`);
        if (clipped.length) failures.push(`${scenario} at ${width}px: clipped ${clipped.join(", ")}`);
        if (width === 1366 || width === 1322 || width === 700) await p.shot(join(ctx.out, `age-${scenario}-${width}.png`));
      }
      await click("#status-message .notice-action");
      if (!(await until(async () => (await p.text("#review-marks b")) === before || !(await p.visible("#review-marks")), { timeout: 5000 })))
        failures.push(`${scenario}: Undo did not restore the marks`);
    }
    for (const e of p.takeErrors()) failures.push(`${e.kind} ${e.text ?? e.status}`);
  } finally {
    await p.close();
  }
}

export default async function toprow(ctx) {
  const failures = [];
  const notes = [];
  // hostile-names has long, mixed and right-to-left names; entities has folders that rules name, with notes.
  for (const size of [
    { w: 1440, h: 900 },
    { w: 1280, h: 800 },
    { w: 1440, h: 900, scenario: "hostile-names" },
    { w: 1280, h: 800, scenario: "entities" },
    { w: 1280, h: 800, scenario: "long-names" },
    { w: 1024, h: 760, scenario: "long-names" },
  ])
    await run(ctx, size, failures, notes);
  await upright(ctx, failures, notes);
  await hoverRules(ctx, failures, notes);
  await ageNotices(ctx, failures);
  return { failures, notes };
}
