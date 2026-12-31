// The states of the page that the layout and screenshot checks visit.
import { CTRL, META, sleep, until } from "./cdp.mjs";

export const SIZES = [
  { name: "1600", w: 1600, h: 1000 },
  { name: "1280", w: 1280, h: 800 },
  { name: "1000", w: 1000, h: 900 },
  { name: "phone", w: 390, h: 844, mobile: true },
];
export const THEMES = ["light", "dark"];

async function command(p, words) {
  await p.key("k", { modifiers: process.platform === "darwin" ? META : CTRL });
  await sleep(400);
  await p.type(words);
  await sleep(600);
}

/** Opens the page and calls visit(state) in each main state: map, selection, menu, commands. */
export async function walkStates(p, url, size, visit) {
  const base = p.step;
  const at = (what) => (p.step = `${base} / ${what}`);
  await p.nav(url);
  at("waiting for the map");
  if (!(await p.waitReady())) return visit("not-ready");
  await visit("root");
  const map = await p.rect(".map-surface");
  const x = map.x + map.w * 0.5;
  const y = map.y + map.h * 0.5;
  at("selecting a block");
  if (size.mobile) {
    await p.tap(x, y);
    await sleep(700);
    await visit("selected");
    await p.longPress(x, y);
    await sleep(600);
  } else {
    await p.click(x, y);
    await sleep(800);
    await visit("selected");
    await p.click(x, y, { button: "right" });
    await sleep(600);
  }
  await visit("menu");
  await p.key("Escape");
  await sleep(300);
  at("commands");
  await command(p, "a");
  await visit("commands");
  await p.key("Escape");
  await sleep(300);
}

/** The states that only the mock can give, by scenario; visit(state) in each. */
export const SCENARIO_STATES = [
  {
    name: "first-scan",
    scenario: "first-scan",
    async open(p) {
      return until(() => p.js(`!document.getElementById('title-block')?.hidden && /\\d/.test(document.querySelector('.tb-figures').textContent)`), { timeout: 15000 });
    },
  },
  {
    name: "scan-error",
    scenario: "scan-error",
    async open(p) {
      return until(() => p.js(`!document.getElementById('title-block')?.hidden && /denied/i.test(document.getElementById('title-block').textContent)`), { timeout: 15000 });
    },
  },
  { name: "rescan", scenario: "rescan", open: (p) => p.waitReady() },
  {
    name: "scan-stopped",
    scenario: "scan-stopped",
    open: (p) => until(() => p.js(`!document.getElementById('title-block')?.hidden && /stopped/i.test(document.getElementById('title-block').textContent)`), { timeout: 15000 }),
  },
  { name: "rescan-stopped", scenario: "rescan-stopped", open: (p) => p.waitReady() },
  {
    name: "review",
    scenario: "set-warnings",
    async open(p) {
      if (!(await p.waitReady())) return false;
      await p.key("2");
      return until(() => p.visible("#review-root"), { timeout: 5000 });
    },
  },
  {
    name: "delete-partial",
    scenario: "delete-partial",
    async open(p) {
      if (!(await p.waitReady())) return false;
      await p.key("2");
      if (!(await until(() => p.visible("#review-root"), { timeout: 5000 }))) return false;
      // On a phone the bottom sheet rises first: the button is still on its way.
      await sleep(600);
      const button = await p.js(`(() => { const b = [...document.querySelectorAll('#review-root button')].find((b) => /^Delete/.test(b.textContent)); if (!b) return null; const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
      if (!button) return false;
      await p.click(...button);
      return until(() => p.js(`(() => { const o = document.querySelector('#review-root .set-list-outcome'); return !!o && !o.hidden && o.classList.contains('is-error'); })()`), { timeout: 15000 });
    },
  },
  {
    name: "matches",
    scenario: "user-rules",
    async open(p) {
      if (!(await p.waitReady())) return false;
      await command(p, "Show recognized items");
      await p.key("Enter");
      return until(() => p.visible("#matches-root .match-go"), { timeout: 5000 });
    },
  },
  { name: "rules-pending", scenario: "rules-pending", open: (p) => p.waitReady() },
  { name: "hostile-names", scenario: "hostile-names", open: (p) => p.waitReady() },
  { name: "long-names", scenario: "long-names", open: (p) => p.waitReady() },
  { name: "tiny", scenario: "tiny", open: (p) => p.waitReady() },
  {
    name: "not-entered",
    scenario: "not-entered",
    async open(p) {
      if (!(await p.waitReady())) return false;
      // Open the folder itself by address. The report now adds its contents in place.
      await p.js(`document.querySelector('#scan-access').click();
        const path = document.querySelector('.access-add bdi').textContent;
        document.querySelector('.access .review-close').click();
        location.hash = '#' + encodeURIComponent(path).replaceAll('%2F', '/')`);
      return until(() => p.js(`!!document.querySelector('.place-dates.is-cross .scan-mount:enabled')`), { timeout: 5000 });
    },
  },
  {
    name: "system-mounts",
    scenario: "system-mounts",
    async open(p) {
      if (!(await p.waitReady())) return false;
      await p.js(`document.querySelector('#scan-access').click()`);
      return until(() => p.js(`/system volume/i.test(document.querySelector('.access-body')?.textContent ?? '') &&
        document.querySelectorAll('.access-add').length === 1 &&
        document.querySelector('.access-add bdi').textContent === '/Volumes/Backup'`), { timeout: 5000 });
    },
  },
];
