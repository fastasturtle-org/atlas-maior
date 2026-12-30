import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

const CTRL = 2, META = 4, SHIFT = 8;
const settle = (p) => p.js("new Promise(r => requestAnimationFrame(() => requestAnimationFrame(() => r(true))))");

// Pick a file with room to click away from the caption. A folder label
// over the same file has a different, deliberate target.
function choose() {
  const r = window.maiorRenderer;
  const l = r.layout;
  const box = r.element.getBoundingClientRect();
  const options = [];
  for (let i = 1; i < l.count; i++) {
    if (l.kind[i] !== 0 || l.w[i] < 9 || l.h[i] < 9 || l.parent[i] <= 0) continue;
    const x = l.x[i] + l.w[i] * 0.53, y = l.y[i] + l.h[i] * 0.36;
    if (r.nameAt(x, y) > 0) continue;
    let parent = l.parent[i];
    while (parent > 0 && !r.folders.has(parent)) parent = l.parent[parent];
    const glow = parent > 0 && l.w[parent] >= 24 && l.h[parent] >= 24 ? parent : -1;
    options.push({ slot: i, id: l.id[i], x: box.x + x, y: box.y + y, glow, area: l.w[i] * l.h[i] });
  }
  return options.sort((a, b) => Number(b.glow > 0) - Number(a.glow > 0) || b.area - a.area)[0];
}

async function anchor(u, v) {
  const { hitTest } = await import("/src/hit/hit.ts");
  const r = window.maiorRenderer, l = r.layout;
  const x = l.width * u, y = l.height * v;
  const slot = hitTest(l, x, y);
  return { slot, id: l.id[slot], ink: r.plan.main[slot], hash: location.hash, dpr: devicePixelRatio };
}

export default async function zoom(ctx) {
  if (!ctx.mock) return { failures: [], notes: ["needs the mock server: skipped"] };
  const failures = [], notes = [];
  for (const [w, h, dpr, modifier] of [[1280, 800, 1.5, CTRL], [940, 740, 1, META], [390, 844, 1, CTRL]]) {
    const name = w < 500 ? "narrow" : modifier === CTRL ? "ctrl" : "cmd";
    const fail = (why) => failures.push(`${name}: ${why}`);
    const p = await launch({ w, h, dpr, dark: false, headed: ctx.headed });
    const wait = (exp) => until(() => p.js(exp), { timeout: 3500, every: 50 });
    const shot = async (label) => {
      await p.js("document.getElementById('status-map').style.display = 'none'");
      await p.shot(join(ctx.out, `${name}-${label}.png`));
    };
    try {
      p.step = `${name} open the dense tree`;
      await p.nav(ctx.with({ debug: "1" }, await ctx.scenario("named-places-dense")));
      if (!(await p.waitReady())) throw Error("missing the map");
      const map = await p.rect(".map-surface");
      const u = 0.37, v = 0.46;
      const x = map.x + map.w * u, y = map.y + map.h * v;
      // Chrome's input protocol scales a wheel delta by the display scale.
      const wheel = (deltaY, modifiers) => p.mouse("mouseWheel", x, y, { deltaX: 0, deltaY: deltaY * dpr, modifiers });
      const at = () => p.js(`(${anchor})(${u}, ${v})`);
      const before = await at();
      const scale = await p.js("document.getElementById('key-scale').title");
      await p.move(x, y);
      await wheel(-120, 0);
      await settle(p);
      if (await p.visible("#reset-zoom") || (await at()).hash !== before.hash) fail("ordinary wheel zoomed or entered a folder");
      await shot("full");
      p.step = `${name} wheel`;
      const t = Date.now();
      await wheel(-300, modifier);
      if (!(await wait("document.getElementById('reset-zoom').textContent.includes('200%')"))) {
        fail(`wheel did not reach 200%, ${await p.text("#reset-zoom")}`);
        continue;
      }
      await settle(p);
      const elapsed = Date.now() - t;
      const after = await at();
      if (!before?.id || after.id !== before.id || after.ink !== before.ink || after.hash !== before.hash || after.dpr !== before.dpr) {
        fail(`zoom moved the pointer's item, hue or document: ${JSON.stringify({ before, after })}`);
      }
      if (scale === await p.js("document.getElementById('key-scale').title")) fail("area scale did not follow zoom");
      for (let i = 0; i < 10; i++) await wheel(-3.5, modifier);
      await settle(p);
      if ((await at()).id !== before.id || !(await p.text("#reset-zoom")).includes("217%")) fail("lost fine wheel motion or its anchor");
      if (!(await wait("window.maiorRenderer.layout.labels.size > window.maiorRenderer.layout.source.labels.size"))) fail("zoom did not supply the smaller items' names");
      if ((await at()).id !== before.id) fail("loading names moved the anchored item");
      if (await p.js("document.documentElement.scrollWidth > window.innerWidth")) fail("the reset button widened the page");
      await shot("zoomed");

      p.step = `${name} drag`;
      const dx = map.w * 0.16, dy = -map.h * 0.1;
      await p.mouse("mousePressed", x, y, { button: "left", buttons: 1, clickCount: 1 });
      for (let i = 1; i <= 6; i++) await p.mouse("mouseMoved", x + dx * i / 6, y + dy * i / 6, { buttons: 1, button: "left" });
      await p.mouse("mouseReleased", x + dx, y + dy, { button: "left", clickCount: 1 });
      await settle(p);
      const shifted = await p.js(`(${anchor})(${u + 0.16}, ${v - 0.1})`);
      if (shifted.id !== before.id || (await p.js("window.maiorRenderer.marks.selected")) > 0) fail("pan lost the item or selected a block");
      const label = await p.js(`(() => {
        const r = window.maiorRenderer;
        const at = r.element.getBoundingClientRect();
        for (const { slot, type, box: b } of r.labelBoxes()) {
          if (type !== "region" && type !== "tab") continue;
          const x = b.x + b.w / 2, y = b.y + b.h / 2;
          if (r.nameAt(x, y) === slot) return { x: at.x + x, y: at.y + y, slot };
        }
      })()`);
      if (!label?.slot) fail("no visible folder name");
      else {
        await p.move(label.x, label.y);
        await settle(p);
        if (await p.js("window.maiorRenderer.marks.hover") !== label.slot) fail("caption hover missed the folder");
        await p.click(label.x, label.y);
        if (!(await wait(`window.maiorRenderer.marks.selected === ${label.slot}`))) fail("caption click selected a child");
        await p.key("Escape");
        await settle(p);
      }
      const item = await p.js(`(${choose})()`);
      if (!item?.id) throw Error(`no visible file ${JSON.stringify(item)}`);
      await p.move(item.x, item.y);
      await settle(p);
      if (!(await wait(`window.maiorRenderer.marks.hover === ${item.slot}`))) fail("hover missed the projected file");
      if (item.glow > 0 && (await p.js("Number(window.maiorRenderer.bandKey)")) !== item.glow) fail("wrong enclosing folder");
      await p.click(item.x, item.y);
      if (!(await wait(`window.maiorRenderer.marks.selected === ${item.slot}`))) fail("click disagrees with hover");
      await shot("selected");
      await p.key("Escape");
      await p.click(item.x, item.y, { modifiers: SHIFT });
      if (!(await wait(`window.maiorRenderer.plan.inSet.includes(${item.slot})`))) fail("Shift-click marked a different file");
      await p.click(item.x, item.y, { modifiers: SHIFT });
      if (!(await wait("window.maiorRenderer.plan.inSet.length === 0"))) fail("could not unmark the same item");
      await p.key("t");
      await p.viewport(w - 43, h - 26, 2);
      if (!(await wait("window.maiorRenderer.palette.scheme === 'dark' && window.maiorRenderer.ratio === 2"))) fail("theme or scale did not update");
      await sleep(450);
      if (!(await p.text("#reset-zoom")).includes("217%")) fail("resize or theme change reset the camera");
      const next = await p.js(`(${choose})()`);
      if (!next?.id) throw Error("no item after the viewport change");
      await p.move(next.x, next.y);
      await settle(p);
      await p.click(next.x, next.y, { button: "right" });
      if (!(await wait(`document.querySelector('#menu .chain-row.is-item')?.dataset.id === '${next.id}'`))) fail("menu described a different file");
      await shot("menu");
      await p.key("Escape");
      await sleep(150);
      for (let k = 0; k < 4; k++) await p.mouse("mouseWheel", x, y, { deltaX: 0, deltaY: -600, modifiers: modifier });
      if (!(await wait("document.getElementById('reset-zoom').textContent.includes('1600%')"))) fail("zoom limit did not hold");
      await sleep(350);
      if (await p.js("window.maiorRenderer.base.width > 2 * window.innerWidth + 1")) fail("zoom grew the canvas beyond the viewport");
      const reset = await p.rect("#reset-zoom");
      await p.click(reset.x + reset.w / 2, reset.y + reset.h / 2);
      if (!(await wait("!window.maiorRenderer.layout.source && document.getElementById('reset-zoom').hidden"))) fail("reset left part of the map hidden");
      await wheel(-300, modifier);
      await settle(p);
      const pick = await p.js(`(${choose})()`);
      await p.click(pick.x, pick.y, { count: 2 });
      if (!(await wait("location.hash.length > 1 && document.getElementById('reset-zoom').hidden"))) fail("double-click did not enter with a fresh view");
      notes.push(`${name}: first enlarged paint and two animation frames in ${elapsed} ms, selected ${item.id}, enclosing folder ${item.glow}, menu ${next.id}`);
      for (const error of p.takeErrors()) fail(error.text);
    } finally {
      await p.close();
    }
  }
  return { failures, notes };
}
