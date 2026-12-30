// No sideways scroll, no element past the window, no text cut without an ellipsis and no console
// error, in both themes at four widths, in the main states and (with the mock) in each scenario.
import { join } from "node:path";
import { launch, OVERFLOW_PROBE, sleep } from "../cdp.mjs";
import { SCENARIO_STATES, SIZES, THEMES, walkStates } from "../states.mjs";

function judge(failures, where, probe, errors) {
  if (!probe || probe.__error) return failures.push(`${where}: the probe failed ${probe?.__error ?? ""}`);
  if (probe.scrollWidth > probe.vw) failures.push(`${where}: the page scrolls sideways (${probe.scrollWidth} > ${probe.vw})`);
  for (const w of probe.wide) failures.push(`${where}: past the window: ${w}`);
  for (const c of probe.cut) failures.push(`${where}: cut text: ${c}`);
  for (const e of errors) failures.push(`${where}: ${e.kind} ${e.status ?? ""} ${e.text.slice(0, 160)}`);
}

// Place needs no key. The Age key fits in the same masthead without moving the map.
// The area scale lives next to the index and stays separate from disk space.
const BAND_PROBE = `(() => {
  const band = document.getElementById('legend');
  const b = document.querySelector('.topbar').getBoundingClientRect();
  const map = document.getElementById('map').getBoundingClientRect();
  const body = document.querySelector('.panel-body');
  const list = document.getElementById('list');
  const row = list.querySelector('li.row');
  const rowH = row ? row.getBoundingClientRect().height : 0;
  const inside = [...band.querySelectorAll('li, .legend-controls')].filter((e) => e.getBoundingClientRect().height > 0);
  return {
    layout: document.querySelector('.app').dataset.layout,
    band: { top: b.top, h: b.height, overflow: band.scrollWidth - band.clientWidth },
    map: [map.left, map.top, map.width, map.height].map(Math.round).join(','),
    rows: document.querySelectorAll('#key-classes li').length,
    out: inside.filter((e) => { const r = e.getBoundingClientRect(); return r.bottom > b.bottom + 0.5 || r.right > b.right + 0.5; }).length,
    whole: body.classList.contains('is-whole'),
    scales: body.querySelectorAll('#key-scale .scale-square').length,
    listH: list.clientHeight,
    rowH,
    room: rowH > 0 ? (document.getElementById('key-scale').getBoundingClientRect().top - list.getBoundingClientRect().top) / rowH : 0,
    all: list.scrollHeight <= list.clientHeight + 1,
    count: list.querySelectorAll('li.row').length,
  };
})()`;

// At these sizes the column must not scroll as a whole, and the index must have room for this many rows or more.
const BAND_SIZES = [
  { name: "1280x800", w: 1280, h: 800, must: true, least: 11 },
  { name: "1440x900", w: 1440, h: 900, must: true, least: 11 },
  { name: "1600x1000", w: 1600, h: 1000, must: true, least: 11 },
  { name: "drawer 1000x900", w: 1000, h: 900, open: true, least: 5 },
];
async function bandFits(ctx, failures, notes) {
  for (const theme of THEMES) {
    for (const size of BAND_SIZES) {
      const p = await launch({ ...size, headed: ctx.headed });
      try {
        let first = null;
        for (const colour of ["place", "age"]) {
          const where = `band ${theme} ${size.name} ${colour}`;
          p.step = where;
          await p.nav(ctx.with({ theme, colour }));
          if (!(await p.waitReady())) {
            failures.push(`${where}: the map did not appear`);
            continue;
          }
          if (size.open && (await p.js(`document.querySelector('.app').dataset.panel !== 'open'`))) {
            await p.key("p");
            await sleep(600);
          }
          await sleep(400);
          const k = await p.js(BAND_PROBE);
          if (size.open && k.layout !== "drawer") failures.push(`${where}: the layout is ${k.layout}, not the drawer`);
          if (colour === "place" ? k.rows !== 0 : k.rows < 6) failures.push(`${where}: unexpected key with ${k.rows} classes`);
          if (k.scales !== 3) failures.push(`${where}: found ${k.scales} scale squares in the panel`);
          if (k.band.h <= 0 || k.band.overflow > 1) failures.push(`${where}: controls missing or overflowing`);
          if (colour === "age" && !size.open) {
            const swatch = await p.rect("#key-classes .key-row");
            const pressed = `document.querySelector('#key-classes .key-row').getAttribute('aria-pressed')`;
            await p.click(swatch.x + swatch.w / 2, swatch.y + swatch.h / 2);
            await sleep(120);
            if ((await p.js(pressed)) !== "true") failures.push(`${where}: clicking the first swatch did not highlight it`);
            await p.key("Escape");
            await sleep(120);
            if ((await p.js(pressed)) !== "false") failures.push(`${where}: Escape did not clear the age highlight`);
            if ((await p.js(BAND_PROBE)).map !== k.map) failures.push(`${where}: the map moved when filtering by age`);
          }
          if (k.out > 0) failures.push(`${where}: ${k.out} parts of the band lie outside it`);
          first ??= k;
          if (k.map !== first.map) failures.push(`${where}: the map moved or changed its size with the mode (${first.map} -> ${k.map})`);
          if (k.band.top !== first.band.top || k.band.h !== first.band.h) failures.push(`${where}: the band moved with the mode`);
          const out = size.must ? failures : notes;
          if (k.whole) out.push(`${where}: the column scrolls as a whole`);
          const rows = k.rowH > 0 ? k.listH / k.rowH : 0;
          if (!k.whole && !k.all && Math.abs(rows - Math.round(rows)) > 0.03) out.push(`${where}: the index shows ${rows.toFixed(2)} rows, not a whole number`);
          if (Math.floor(k.room + 0.03) < size.least) out.push(`${where}: the index has room for ${k.room.toFixed(2)} rows, under ${size.least}`);
          if (colour === "place") notes.push(`${where}: the index has room for ${Math.floor(k.room + 0.03)} rows (${k.count} rows in the folder)`);
          if (colour === "age") await p.shot(join(ctx.out, `band-${theme}-${size.name.replace(/\W+/g, "-")}.png`));
        }
      } finally {
        await p.close();
      }
    }
  }
}

// Moving from a phone to a wide window moves two real DOM nodes in
// opposite directions. The original sibling can already have moved.
async function switchSizes(ctx, failures) {
  const p = await launch({ w: 390, h: 844, headed: ctx.headed });
  try {
    await p.nav(ctx.with({ theme: "dark", colour: "place" }));
    if (!(await p.waitReady())) return failures.push("resize: no initial map");
    for (const [w, h] of [[390, 844], [320, 640], [768, 800], [1280, 800], [390, 844]]) {
      p.step = `resize ${w}x${h}`;
      await p.viewport(w, h, 1.5);
      await sleep(600);
      const before = await p.rect(".map-surface");
      for (const mode of ["age", "place"]) {
        const r = await p.rect(`#key-mode [data-mode="${mode}"]`);
        await p.click(r.x + r.w / 2, r.y + r.h / 2);
        await sleep(280);
        if (JSON.stringify(await p.rect(".map-surface")) !== JSON.stringify(before)) failures.push(`${p.step}: ${mode} moved the map`);
        const correct = await p.js(`(() => {
          const phone = document.getElementById('app').dataset.layout === 'sheet';
          const volume = document.getElementById('status-free');
          const key = document.getElementById('key-classes');
          const pressed = document.querySelector('#key-mode [aria-pressed=true]');
          const { color, backgroundColor } = getComputedStyle(pressed);
          return !!volume.closest(phone ? '#sheet-head' : '#status') && !!key.closest(phone ? '#status' : '#legend')
            && pressed.dataset.mode === '${mode}' && color !== backgroundColor && (!!key.children.length === ('${mode}' === 'age'));
        })()`);
        if (correct !== true) failures.push(`${p.step}: misplaced key, volume or unreadable ${mode} button`);
        if (mode === "age") {
          const key = await p.rect("#key-classes .key-row");
          await p.click(key.x + key.w / 2, key.y + key.h / 2);
          await sleep(120);
          if (!(await p.js(`document.querySelector('#key-classes .key-row').getAttribute('aria-pressed') === 'true'`))) failures.push(`${p.step}: first age swatch did not respond`);
          await p.key("Escape");
        }
        judge(failures, p.step + " " + mode, await p.js(OVERFLOW_PROBE), p.takeErrors());
      }
    }
  } finally {
    await p.close();
  }
}

export default async function layout(ctx) {
  const failures = [];
  const notes = [];
  await switchSizes(ctx, failures);
  await bandFits(ctx, failures, notes);
  for (const theme of THEMES) {
    for (const size of SIZES) {
      const p = await launch({ ...size, dpr: size.mobile ? 3 : 1, headed: ctx.headed });
      try {
        p.step = `${theme} ${size.name} start`;
        await walkStates(p, ctx.with({ theme }), size, async (state) => {
          const where = `${theme} ${size.name} ${state}`;
          p.step = where;
          if (state === "not-ready") return failures.push(`${where}: the map did not appear`);
          judge(failures, where, await p.js(OVERFLOW_PROBE), p.takeErrors());
          if (state === "root" || state === "selected") {
            const issues = await p.js(`(() => {
              const failures = [];
              const disk = document.querySelector('#status-free');
              if (!disk.hidden && !disk.querySelector('.disk-bar').getBoundingClientRect().width) failures.push('disk bar hidden');
              const dates = document.querySelector('.place-dates:not(.is-cross)');
              if (dates && (dates.scrollHeight > dates.clientHeight + 1 || [...dates.querySelectorAll('.date-line')].some((l) => l.scrollWidth > l.clientWidth + 1))) failures.push('dates cut');
              if (document.getElementById('where')) failures.push('a Where block in the side panel');
              return failures;
            })()`);
            for (const issue of issues) failures.push(`${where}: ${issue}`);
          }
          await p.shot(join(ctx.out, `${theme}-${size.name}-${state}.png`));
        });
      } finally {
        await p.close();
      }
    }
  }
  for (const state of SCENARIO_STATES) {
    for (const size of [SIZES[0], SIZES[3]]) {
      const url = await ctx.scenario(state.scenario);
      if (!url) continue;
      const p = await launch({ ...size, dpr: size.mobile ? 3 : 1, headed: ctx.headed });
      const where = `${state.name} ${size.name}`;
      p.step = where;
      try {
        await p.nav(ctx.with({ theme: "light" }, url));
        if (!(await state.open(p)) || !(await p.styled())) failures.push(`${where}: the state did not appear`);
        judge(failures, where, await p.js(OVERFLOW_PROBE), p.takeErrors().filter((e) => !(state.name === "delete-partial" && e.kind === "http")));
        await p.shot(join(ctx.out, `scenario-${state.name}-${size.name}.png`));
      } finally {
        await p.close();
      }
    }
  }
  return { failures, notes };
}
