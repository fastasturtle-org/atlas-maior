import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

// Compare the last painted preview, before the end transition, with the ready map's
// fills at the same device coordinates. Subtract paper and ignore brightness so
// the deliberately pale preview is judged on hue and position, not opacity.
function sample() {
  const { fog } = window.maiorLive;
  const c = fog.element.querySelector("canvas");
  const { data } = c.getContext("2d").getImageData(0, 0, c.width, c.height);
  window.previewPixels = { data, width: c.width, height: c.height, png: c.toDataURL("image/png") };
}

function compare() {
  const { data, width, height } = window.previewPixels;
  const { box, plan, layout, palette } = window.maiorRenderer;
  const rgb = (colour) => [1, 3, 5].map((at) => parseInt(colour.slice(at, at + 2), 16));
  const paper = rgb(palette.map.paper);
  const chroma = (r, g, b) => [r - g - paper[0] + paper[1], b - g - paper[2] + paper[1]];
  let match = 0, total = 0;
  for (let i = 1; i < layout.count; ++i) {
    if (layout.firstChild[i] >= 0) continue;
    const [u, v] = chroma(...rgb(plan.colouring.ink(plan.main[i]).fill));
    if (Math.hypot(u, v) < 10) continue;
    const right = Math.min(width, box.x[i] + box.w[i]) - 1;
    const bottom = Math.min(height, box.y[i] + box.h[i]) - 1;
    for (let y = box.y[i] + 1; y < bottom; y += 3) {
      for (let x = box.x[i] + 1; x < right; x += 3) {
        const k = (y * width + x) * 4;
        const [a, b] = chroma(data[k], data[k + 1], data[k + 2]);
        const d = Math.hypot(a, b);
        total++;
        if (data[k + 3] && d > 3 && a * u + b * v > 0.96 * d * Math.hypot(u, v)) match++;
      }
    }
  }
  const f = window.maiorLive.fog;
  return { share: match / total, samples: total, maxPaint: f.maxPaintMs, paints: f.paints,
    layout: f.layoutMs, paint: f.paintMs, meanFrame: f.frameMs / f.frames, scheme: palette.scheme };
}

// Two adjacent, equal folders on a synthetic 2:1 sheet. A shared edge on
// the ready map is the last pixel of the left folder, at every scale.
async function joint() {
  const { FogModel } = await import("/src/model/fog.ts");
  const { FogBackground } = await import("/src/render/fogbg.ts");
  const fog = new FogBackground();
  const cells = [1, 2].map((id) => ({ id, parent: 0, size: 50, counted: 50, state: 2, count: 1, kind: 1, group: -1 }));
  const sizes = { cells, total: 100, final: true, revision: 1, before: true };
  fog.resize(128, 64, devicePixelRatio);
  fog.setPalette(window.maiorRenderer.palette);
  fog.attach(new FogModel(sizes, { W: 128, H: 64 }, performance.now()), null, true);
  await new Promise(requestAnimationFrame);
  const c = fog.element.querySelector("canvas");
  const pixels = c.getContext("2d").getImageData(c.width / 2 - 3, c.height / 2, 5, 1);
  const [a, b, seam, d, e] = new Uint32Array(pixels.data.buffer);
  const onePixel = a === b && d === e && b !== d && seam !== b && seam !== d && pixels.data[11] === 255;
  const unread = cells.map((cell) => ({ ...cell, state: 0, counted: 0 }));
  fog.attach(new FogModel({ ...sizes, final: false, cells: unread }, { W: 128, H: 64 }, performance.now()), null, true);
  await new Promise(requestAnimationFrame);
  const ground = c.getContext("2d").getImageData(c.width / 2 - 2, c.height / 2, 3, 1);
  const [left, outline, right] = new Uint32Array(ground.data.buffer);
  fog.clear();
  return onePixel && left === right && outline !== left;
}

const nestedHash = "#/Users/demo/Library";
async function exerciseStop(p, wait, fail) {
  const click = async (selector) => {
    const r = await p.rect(selector);
    if (!r || r.w < 1) throw Error(`missing ${selector}`);
    await p.click(r.x + r.w / 2, r.y + r.h / 2);
  };
  const media = (value) => p.send("Emulation.setEmulatedMedia", { features: [
    { name: "prefers-color-scheme", value: "dark" }, { name: "prefers-reduced-motion", value },
  ] });
  const original = await p.js("window.maiorRenderer.layout.rootId");
  if ((await p.js("location.hash")) !== nestedHash) fail("did not open the requested folder");
  await media("reduce");
  await click("#rescan");
  if (!(await wait("window.maiorLive.stats.phase === 'on'"))) throw Error("rescan did not start");
  if (await p.js("window.maiorLive.fog.element.getAnimations().some(a => a.playState === 'running')")) fail("animated a reduced-motion scan");
  await p.viewport(1160, 730, 2);
  await sleep(600);
  const actual = await p.js(`(() => { (${sample})(); return (${compare})(); })()`);
  if (!(actual.share > 0.95)) fail("changed the shown folder when resizing a rescan");
  await click("#title-block .tb-action");
  if (!(await wait("window.maiorLive.stats.phase === 'off' && window.maiorLive.fog.element.hidden", 3000))) fail("Stop left the old map locked");
  if ((await p.js("window.maiorRenderer.layout.rootId")) !== original || (await p.js("location.hash")) !== nestedHash) fail("Stop changed folders");
  const box = await p.rect(".map-surface:not(.live-map):not(.shape-map):not(.live-fills)");
  await p.move(box.x + box.w * 0.3, box.y + box.h * 0.3);
  if (!(await wait("window.maiorRenderer.marks.hover > 0", 2000))) fail("the old map did not recover its pointer after Stop");
  await media("no-preference");
  await p.viewport(1280, 800, 1.5);
  await sleep(500);
  await click("#rescan");
}

const runs = [
  ...[1, 1.5, 2].flatMap((dpr) => [false, true].map((dark) => ({ dpr, dark }))),
  { dpr: 1, dark: false, mobile: true },
  { dpr: 1, dark: true, mobile: true },
  { dpr: 1.5, dark: false, shaped: true },
  { dpr: 1.5, dark: true, nested: true },
];

export default async function preview(ctx) {
  if (!ctx.mock) return { failures: [], notes: ["needs the mock server: skipped"] };
  const failures = [], notes = [];
  for (const { dpr, dark, mobile = false, shaped = false, nested = false } of runs) {
    const name = [nested ? "nested" : shaped ? "shape" : mobile ? "phone" : "root", dark ? "night" : "day", dpr].join("-");
    const fail = (why) => failures.push(`${name}: ${why}`);
    const p = await launch({ w: mobile ? 390 : 1280, h: mobile ? 844 : 800, mobile, dpr, dark, headed: ctx.headed });
    const shot = async (at) => {
      // The debug hook adds a timing readout to the header. Leave it out of the review still.
      await p.js("document.getElementById('status-map').hidden = true");
      await p.shot(join(ctx.out, `${name}-${at}.png`));
    };
    p.step = name;
    try {
      const wait = (exp, timeout = 15000) => until(() => p.js(exp), { timeout, every: 50 });
      const url = await ctx.scenario(nested ? "rescan-live-fast" : shaped ? "first-scan-live-fast" : "first-scan-live-new-fast");
      await p.nav(ctx.with({ debug: "1" }, url) + (nested ? nestedHash : ""));
      if (nested) {
        if (!(await p.waitReady(30000))) throw Error("missing the map before rescan");
        await exerciseStop(p, wait, fail);
      }
      if (!(await wait("window.maiorLive?.stats.phase === 'on'"))) {
        fail("preview did not start");
        continue;
      }
      await p.js(`(() => {
        const host = window.maiorLive.fog.element;
        const observer = new MutationObserver(() => {
          if (host.dataset.phase !== 'ending') return;
          observer.disconnect();
          (${sample})();
        });
        observer.observe(host, { attributes: true, attributeFilter: ['data-phase'] });
      })()`);
      if (nested) {
        await sleep(1500);
        const view = await p.js(`(() => { (${sample})(); return (${compare})(); })()`);
        if (!(view.share > 0.95) || (await p.js("location.hash")) !== nestedHash) fail("rescan left the shown folder");
        if (await p.js("document.querySelector('.tb-name').textContent") !== "/ · showing Library") fail("the plate lost its scan or folder name");
      } else {
        if (shaped) {
          await wait("window.maiorLive.stats.steps >= 3");
          await sleep(650);
          await shot("progress");
        }
        await wait("window.maiorLive.fog.model?.final || window.maiorLive.stats.phase !== 'on'");
        // The sizes arrive close to ready. Take the still during the
        // reveal and let the phase observer measure the last actual paint.
        await sleep(400);
      }
      if (await p.js("window.maiorLive.stats.phase === 'on'")) await shot("live");
      if (!(await wait("window.maiorLive.stats.endDone > 0"))) {
        fail("the ready map never appeared");
        continue;
      }
      await shot("ready");
      // The page can become ready before Chrome services the full-window
      // screenshot request. Always keep the exact last preview as well.
      const png = await p.js("window.previewPixels?.png");
      if (typeof png !== "string" || !png.startsWith("data:image/png;base64,")) {
        fail("missing last preview frame");
        continue;
      }
      writeFileSync(join(ctx.out, `${name}-last.png`), Buffer.from(png.split(",")[1], "base64"));
      const result = await p.js(`(${compare})()`);
      if (!result?.samples) {
        fail(JSON.stringify(result));
        continue;
      }
      const { share, samples, maxPaint, paints, scheme, paint, layout, meanFrame } = result;
      notes.push(`${name}: ${(share * 100).toFixed(1)}% of ${samples} samples match the final hue, ${paints} paints, ${layout.toFixed(1)} ms layout and ${paint.toFixed(1)} ms paint total, ${maxPaint.toFixed(1)} ms max paint, ${meanFrame.toFixed(2)} ms/frame`);
      if (scheme !== (dark ? "dark" : "light")) fail(`wrong theme ${scheme}`);
      if (!nested && share < 0.9) fail("preview colours or positions disagree with the ready map");
      if (nested && (await p.js("location.hash")) !== nestedHash) fail("did not return to the same folder");
      if (await p.js(`(${joint})()`) !== true) fail("shared edge is not a single device pixel");
      for (const error of p.takeErrors()) fail(error.text);
    } finally {
      await p.close();
    }
  }
  return { failures, notes };
}
