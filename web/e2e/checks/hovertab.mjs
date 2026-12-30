// Check the pixels at the pointer, the folder that glows around it, and
// the result of clicking the same point. Use the real fractional event positions.
import { join } from "node:path";
import { launch, sleep } from "../cdp.mjs";

const READ = `(async () => {
  await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
  const R = window.maiorRenderer;
  const L = R?.layout;
  if (!L || !R.box) return null;
  const hover = R.marks.hover;
  if (hover <= 0) return { hover };
  const b = R.box;
  const x = b.x[hover], y = b.y[hover], w = b.w[hover], h = b.h[hover];
  const overlay = document.querySelector('canvas.map-overlay');
  const g = overlay.getContext('2d');
  const mid = y + Math.floor(h / 2);
  const alpha = (dx) => g.getImageData(x + dx, mid, 1, 1).data[3];
  const underTag = R.labelBoxes().some((l) => {
    if (l.type !== 'tab' || l.slot === hover) return false;
    const b = l.box;
    const x0 = Math.round(b.x * R.ratio), y0 = Math.round(b.y * R.ratio);
    return x >= x0 && x < x0 + Math.round(b.w * R.ratio) && mid >= y0 && mid < y0 + Math.round(b.h * R.ratio);
  });
  const ancestors = new Set();
  for (let i = hover; i > 0; i = L.parent[i]) ancestors.add(i);
  const named = new Set(R.mapLabels().filter((l) => l.type === 'region' || l.type === 'tab').map(l => l.slot));
  const folder = [...ancestors].find(i => named.has(i) && L.kind[i] === 1);
  const lit = document.querySelectorAll('canvas.map-band.is-on').length;
  return { hover, w, h, edge: alpha(0), middle: alpha(2), underTag, lit, folder,
    expected: !!folder && Math.min(L.w[folder], L.h[folder]) >= 24,
    glow: lit ? Number(R.bandKey) : 0, draws: R.drawCount, group: L.kind[hover] === 2,
    popup: !!document.querySelector('#tooltip:not([hidden]), .map-veil, .hover-tab') };
})()`;

export default async function hovertab(ctx) {
  const failures = [];
  const notes = [];
  for (const token of ["", "entities", "named-places"]) {
    for (const theme of ["light", "dark"]) {
      const address = token ? await ctx.scenario(token) : ctx.url;
      if (!address) continue;
      const run = [theme, token].filter(Boolean).join(" ");
      const p = await launch({ w: 1600, h: 1000, headed: ctx.headed });
      try {
        p.step = `${run} waiting for the map`;
        await p.nav(ctx.with({ theme, debug: "1" }, address));
        if (!(await p.waitReady())) {
          failures.push(`${run}: the map did not appear`);
          continue;
        }
        await sleep(600);
        const map = await p.rect(".map-surface");
        let frames = 0, places = 0, draws;
        const picks = [];
        for (let j = 0; j < 10; j++) {
          for (let i = 0; i < 16; i++) {
            const x = map.x + ((i + 0.5) * map.w) / 16;
            const y = map.y + ((j + 0.5) * map.h) / 10;
            p.step = `${run} point ${i},${j}`;
            await p.move(x, y);
            const st = await p.js(READ);
            if (!st || st.__error) throw Error(`${run}: renderer unavailable ${st?.__error ?? ""}`);
            if (st.hover <= 0) continue;
            draws ??= st.draws;
            if (st.draws !== draws) failures.push(`${p.step}: moving the pointer repainted the map`);
            if (st.popup || st.lit > 1) failures.push(`${p.step}: extra layers over the map`);
            if (st.w > 6 && st.h > 6) {
              frames++;
              if (st.underTag ? st.edge !== 0 : st.edge < 245 || st.middle !== 0) failures.push(`${p.step}: hover frame missing, too wide or over a label (${st.edge}, ${st.middle})`);
            }
            if (st.expected) {
              if (st.glow !== st.folder) failures.push(`${p.step}: expected a glow on ${st.folder}, found ${st.glow}`);
              if (st.folder !== st.hover) places++;
            }
            if (i === (j * 7) % 16 || (st.group && !picks.some((v) => v.group))) picks.push({ x, y, group: st.group });
          }
        }
        if (!frames || (token === "named-places" && !places)) failures.push(`${run}: no measurable outlines or folder glows`);
        await p.shot(join(ctx.out, `${run}-hover.png`));
        for (const { x, y } of picks) {
          await p.move(x, y);
          const { hover, group } = await p.js(READ);
          if (group) {
            await p.click(x, y, { button: "right" });
            await sleep(150);
            if (!(await p.visible("#menu .menu-group-title")) || await p.visible("#menu .item-delete, #menu .item-mark")) {
              failures.push(`${run}: small items need a non-destructive folder menu`);
            }
            await p.key("Escape");
            await p.move(x, y);
            await sleep(120);
          }
          await p.click(x, y);
          await sleep(160);
          const selected = await p.js("window.maiorRenderer.marks.selected");
          if (selected !== hover) failures.push(`${run}: at ${x},${y} the frame was on ${hover}, the click selected ${selected}`);
          await p.key("Escape");
          await sleep(130);
        }
        await p.move(15, 20);
        await sleep(240);
        if (await p.js("document.querySelector('canvas.map-band').classList.contains('is-on') || window.maiorRenderer.marks.hover > 0")) failures.push(`${run}: a hover stayed on exit`);
        notes.push(`${run}: ${frames} outlines, ${places} enclosing folders, ${picks.length} clicks`);
        for (const e of p.takeErrors()) failures.push(`${run}: ${e.kind} ${e.text.slice(0, 160)}`);
      } finally {
        await p.close();
      }
    }
  }
  await checkRegionCaption(ctx, failures, notes);
  return { failures, notes };
}

// The work title crosses the right edge of main on the dense fixture.
// A hole in the glow used to look like a rectangular notch behind the title.
async function checkRegionCaption(ctx, failures, notes) {
  for (const theme of ["light", "dark"]) {
    const address = await ctx.scenario("named-places-dense");
    if (!address) return;
    const p = await launch({ w: 1920, h: 1080, headed: ctx.headed });
    try {
      p.step = `${theme}: glow through a title and outlines over the same title`;
      await p.nav(ctx.with({ theme, debug: "1" }, address));
      if (!(await p.waitReady())) return failures.push(`${p.step}: no map`);
      await sleep(350);
      const read = `(() => {
        const R = window.maiorRenderer;
        const L = R.layout;
        const label = R.labelBoxes().find(t => t.type === "region" && L.labels.get(L.id[t.slot]) === "work");
        if (!label) return null;
        const n = R.nameCanvases.find(n => n.slot === label.slot);
        const b = label.box;
        const owner = Number(R.bandKey);
        const x = Math.round(R.box.x[owner] + R.box.w[owner] - 2);
        const y = Math.round((b.y + b.h / 2) * R.ratio);
        const glow = document.querySelector("canvas.map-band.is-on");
        return {
          cut: x / R.ratio > b.x && x / R.ratio < b.x + b.w,
          alpha: glow && glow.getContext("2d").getImageData(x, y, 1, 1).data[3],
          visible: !n.el.classList.contains('is-faded'),
          active: R.nameAt(b.x + b.w / 2, b.y + b.h / 2) === label.slot,
          owner: L.labels.get(L.id[owner]),
        };
      })()`;
      // The title over these small cells used to disappear and stop receiving
      // pointer hits when approached one frame at a time instead of directly.
      const target = await p.js(`(() => {
        const R = window.maiorRenderer;
        const t = R.labelBoxes().find(t => t.type === "region" && R.layout.labels.get(R.layout.id[t.slot]) === "work");
        const r = R.element.getBoundingClientRect();
        return t && {x:r.x+t.box.x+t.box.w/2, y:r.y+t.box.y+t.box.h/2, w:t.box.w, slot:t.slot};
      })()`);
      if (!target) failures.push(`${p.step}: missing work label`);
      else {
        for (const dir of [0, -1, 1]) {
          await p.move(15, 20);
          await sleep(55);
          if (dir) {
            for (const k of [1, 0.9, 0.5]) {
              await p.move(target.x + dir * (target.w/2 + 2) * k, target.y);
              await sleep(50);
            }
          }
          await p.move(target.x, target.y);
          const hover = await p.js(READ);
          const title = await p.js(read);
          if (hover?.hover !== target.slot || !title?.visible || !title.active) {
            failures.push(`${p.step}: target changed with pointer approach ${dir}`);
          }
        }
      }
      await p.move(832, 305);
      await sleep(260);
      const rest = await p.js(read);
      if (!rest?.visible || !rest.active || rest.owner !== "main" || !rest.cut || !(rest.alpha > 10)) {
        failures.push(`${p.step}: discontinuous glow or inactive label ${JSON.stringify(rest)}`);
      }
      await p.shot(join(ctx.out, `${theme}-work-glow.png`));
      await p.click(800, 258);
      await sleep(400);
      for (let i = 0; i < 3; i++) {
        const st = await p.js(read);
        if (!st || st.visible || st.active) failures.push(`${p.step}: obscured name or hit target at step ${i}`);
        await p.key("ArrowUp");
        await sleep(280);
      }
      await p.move(15, 20);
      await p.key("Escape");
      await sleep(280);
      const clear = await p.js(read);
      if (!clear?.visible || !clear.active) failures.push(`${p.step}: title or hit target did not return`);
      notes.push(`${theme}: glow alpha ${rest?.alpha} under the work title, checked three selection levels`);
      for (const e of p.takeErrors()) failures.push(`${p.step}: ${e.kind} ${e.text.slice(0, 100)}`);
    } finally {
      await p.close();
    }
  }
}
