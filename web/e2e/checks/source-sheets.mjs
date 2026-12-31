// The local map and all four SSH roots deliberately reuse scan 1, node 1 and mark 1.
import assert from "node:assert/strict";
import { join } from "node:path";
import { CTRL, META, launch, until } from "../cdp.mjs";

const group = (s) => `#rail [data-source="${s.id}"]`;
const tab = (s, sheet) => `${group(s)} button[data-source-sheet="${sheet}"]`;
const picker = "#sheet-switch select.source-select";
const prefix = (s) => s.id === "local" ? "" : `trees/${s.id}/`;

async function wait(p, expression, what) {
  assert.ok(await until(() => p.js(expression), { timeout: 10000, every: 60 }), `${p.step}: ${what}`);
}

async function press(p, selector, count = 1) {
  const point = await until(() => p.js(`(async () => {
    const target = document.querySelector(${JSON.stringify(selector)});
    if (!target || target.disabled) return null;
    target.scrollIntoView({ block: "nearest" });
    const r = target.getBoundingClientRect();
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    // A scroll, late source list or viewport resize can move a control.
    // Wait for layout and verify the same button still owns the hit.
    await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    return target.isConnected && !target.disabled && target.contains(document.elementFromPoint(x, y)) ? [x, y] : null;
  })()`), { timeout: 4000 });
  assert.ok(point, `${p.step}: cannot reach ${selector}`);
  await p.click(...point, { count });
}

async function shown(p, source, sheet) {
  await wait(p, `document.querySelector('#app[data-tree="shown"][data-sheet="${sheet}"]') &&
    document.querySelector('${tab(source, sheet)}[aria-current="page"]') &&
    document.querySelectorAll('#rail [aria-current="page"]').length === 1 &&
    document.querySelector('#scan-root bdi')?.textContent === ${JSON.stringify(source.title)} &&
    document.querySelector('.map-surface canvas')?.width > 10`, `missing ${source.title} / ${sheet}`);
  if (sheet === "set") {
    await wait(p, `document.querySelectorAll('#review-root .set-list-open').length === 1 &&
      document.querySelector('#review-root .set-list-open')?.title.endsWith(${JSON.stringify(source.mark)})`,
      `expected only ${source.mark} in To delete`);
  }
}

async function go(p, source, sheet) {
  p.step = `${source.title} / ${sheet}`;
  await press(p, tab(source, sheet));
  await shown(p, source, sheet);
}

async function checkGroups(p, sources) {
  await wait(p, `document.querySelectorAll('#rail [data-source]').length === ${sources.length}`, "missing source groups");
  for (const source of sources) {
    const name = source.host ?? "This computer";
    assert.equal(await p.text(group(source) + " .source-name"), name);
    assert.equal(await p.text(group(source) + " .source-root"), source.root_path);
    for (const [sheet, label] of [["disk", "Disk"], ["set", "To delete"]]) {
      const title = await p.js(`document.querySelector('${tab(source, sheet)}')?.ariaLabel`);
      assert.ok([name, source.root_path, label].every((part) => title?.includes(part)), `ambiguous sheet: ${title}`);
    }
  }
  assert.equal(await p.js("document.querySelectorAll('#rail [data-source] [data-sheet]').length"), 2);
}

async function checkRail(p, ctx, last) {
  await go(p, last, "set");
  const inView = `(() => {
    const active = document.querySelector('${group(last)}');
    const clip = active.parentElement.getBoundingClientRect();
    const box = active.getBoundingClientRect();
    return box.height > 0 && box.top >= clip.top - 1 && box.bottom <= clip.bottom + 1;
  })()`;
  for (const [w, h] of [[980, 640], [700, 360], [390, 844], [1200, 480]]) {
    p.step = `last source after resize to ${w}×${h}`;
    await p.viewport(w, h, 1, w < 700);
    if (w < 700) {
      await wait(p, `document.querySelector('${picker}')?.offsetWidth > 0`, "no phone picker");
      continue;
    }
    await wait(p, inView, "current source scrolled out of view");
    if (w === 700) {
      const before = await p.js("performance.timeOrigin");
      await p.send("Page.reload");
      await wait(p, `performance.timeOrigin !== ${before}`, "the page did not reload");
      await shown(p, last, "set");
      await wait(p, inView, "the current source loaded below the bottom edge");
      await p.shot(join(ctx.out, "short-rail.png"));
    }
    assert.equal(await p.js(`[...document.querySelectorAll('#rail [data-source-sheet]')].every(button => {
      const source = button.closest('[data-source]');
      const label = source.querySelector('.source-label').getBoundingClientRect();
      const tab = button.getBoundingClientRect();
      return tab.width > 0 && tab.width <= parseFloat(getComputedStyle(button).getPropertyValue('--tab-w')) &&
        tab.left >= label.right && (source.classList.contains('is-current') || !button.querySelector('.rail-sum').textContent);
    })`), true, `${p.step}: mixed source totals or misplaced sheet tabs`);
  }
  await p.viewport(1440, 900);
}

// Pause the outgoing edit until we can verify both the route and the navigation lock.
function holdEdit() {
  const send = window.fetch;
  window.posts = [];
  window.fetch = async (input, options) => {
    const url = new URL(input, location.href);
    if (options?.method === "POST") window.posts.push(url.pathname);
    if (options?.method === "POST" && !window.edit) {
      window.edit = { path: url.pathname, instance: url.searchParams.get("map_instance") };
      await new Promise((resolve) => { window.release = resolve; });
    }
    return send(input, options);
  };
}

async function checkEdit(p, api, sources) {
  const [local, work, archive] = sources;
  await go(p, local, "set");
  await go(p, work, "set");
  p.step = "unmark one item only on build-host ~/work";
  await p.js(`(${holdEdit})()`);
  const row = await p.rect("#review-root .set-list-main");
  await p.move(row.x + 5, row.y + row.h / 2);
  await press(p, "#review-root .set-list-main .set-list-remove");
  await wait(p, "!!window.release", "no edit request");
  assert.deepEqual(await p.js("window.edit"), { path: `/api/v1/${prefix(work)}set/remove`, instance: work.instance });
  assert.equal(await p.js(`document.querySelector('${tab(archive, "set")}').disabled`), true);
  await p.js("window.release()");
  await wait(p, "!document.querySelector('#review-root .set-list-open')", "the old mark stayed");
  p.step = "Undo on an inactive source cannot edit the open list";
  await wait(p, `!document.querySelector('${tab(archive, "disk")}').disabled`, "mark still pending");
  await p.js(`document.querySelector('${tab(archive, "disk")}').focus()`);
  await p.key("Tab");
  await p.viewport(980, 410);
  await wait(p, `innerHeight === 410 && (() => {
    const focused = document.activeElement;
    const r = focused.getBoundingClientRect();
    return focused.matches('${tab(archive, "set")}') &&
      focused.contains(document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2));
  })()`, "resize hid the keyboard destination");
  await p.key("z", { modifiers: process.platform === "darwin" ? META : CTRL });
  assert.deepEqual(await p.js("window.posts"), [`/api/v1/${prefix(work)}set/remove`]);
  await p.viewport(1440, 900);
  for (const s of sources) {
    const { members } = await api(prefix(s) + "set");
    assert.deepEqual(members.map((m) => m.path), s === work ? [] : [s.mark], s.title);
  }
  // Another tab marks the same item. The next status poll must refresh just this list.
  p.step = "external edit on one of two roots on the same host";
  const { revision, scan_id } = await api(prefix(work) + "set");
  await api(prefix(work) + "set/add", { scan: scan_id, revision, id: 1, map_instance: work.instance });
  await p.js("window.dispatchEvent(new Event('focus'))");
  await shown(p, work, "set");
  await go(p, archive, "set");
  p.step = "Back and Forward between the two review lists";
  await p.js("history.back()");
  await shown(p, work, "set");
  await p.js("history.forward()");
  await shown(p, archive, "set");
}

async function checkFolder(p, api, local, work) {
  await go(p, work, "disk");
  p.step = "open a folder and return after reloading the other source";
  await press(p, "#list .is-dir .row-name", 2);
  await wait(p, "!!document.querySelector('#up:not([hidden])')", "no folder opened");
  const folder = await p.js("location.hash");
  assert.ok(folder.startsWith(`#@${work.id}/home/demo/work/`));
  await press(p, '#key-mode [data-mode="age"]');
  await wait(p, "!!document.querySelector('#key-classes button')", "no age key");
  for (const width of [700, 1200, 1321, 1440, 1601, 1761]) {
    p.step = `age key and review count at ${width}px`;
    await p.viewport(width, 700, 1, width === 700);
    await wait(p, `innerWidth === ${width} && (() => {
      const box = selector => document.querySelector(selector).getBoundingClientRect();
      const names = box('#names'), scan = box('#rescan'), find = box('#commands');
      return names.width > 0 && scan.width > 0 && find.width > 0 && names.right < scan.left &&
        scan.right < find.left && find.right <= innerWidth;
    })()`, "Names, Rescan and Find must not overlap");
  }
  await p.viewport(1440, 900);
  await press(p, '#key-mode [data-mode="place"]');
  await go(p, local, "disk");
  const started = await p.js("performance.timeOrigin");
  await p.send("Page.reload");
  await wait(p, `performance.timeOrigin !== ${started}`, "the page did not reload");
  await shown(p, local, "disk");
  await go(p, work, "disk");
  await wait(p, `location.hash === ${JSON.stringify(folder)} && !!document.querySelector('#up:not([hidden])')`,
    "the previous folder was lost");
  await go(p, local, "disk");

  p.step = "the same SSH address now belongs to a different helper";
  const order = "[...document.querySelectorAll('#rail [data-source]')].map(e => e.dataset.source)";
  const before = await p.js(order);
  await api("sources/close", { source: work.id });
  const reopened = await api("sources/open", { kind: "ssh", host: work.host, path: work.root_path });
  assert.equal(reopened.id, work.id);
  assert.notEqual((await api(prefix(work) + "status")).map_instance, work.instance);
  const loads = "performance.getEntriesByType('resource').filter(e => new URL(e.name).pathname === '/api/v1/sources').length";
  const loaded = await p.js(loads);
  await p.js("window.dispatchEvent(new Event('focus'))");
  await wait(p, `${loads} > ${loaded}`, "the page did not refresh its source list");
  assert.deepEqual(await p.js(order), before, "the reopened source displaced a different sheet");
  await go(p, work, "disk");
  assert.equal(await p.js("location.hash"), `#@${work.id}/`);
  assert.equal(await p.js("document.querySelector('#up').hidden"), true);
}

async function checkPhone(p, ctx, sources) {
  for (const [width, height] of [[390, 844], [320, 568]]) {
    p.step = `choose a source at ${width}px`;
    await p.viewport(width, height, 1, true);
    await wait(p, `document.querySelector('${picker}')?.offsetWidth > 0`, "no source picker");
    const options = new Map(await p.js(`[...document.querySelector('${picker}').options].map(o => [o.value, o.text])`));
    assert.equal(options.size, sources.length);
    for (const source of sources) {
      const label = options.get(source.id);
      assert.ok(label?.includes(source.host ?? "This computer") && label.includes(source.root_path));
    }
    const source = width === 390 ? sources[3] : sources[4];
    await p.js(`(() => {
      const field = document.querySelector('${picker}');
      field.value = "${source.id}";
      field.dispatchEvent(new Event('change', { bubbles: true }));
    })()`);
    await shown(p, source, "disk");
    await press(p, '#sheet-switch [data-sheet="set"]');
    await shown(p, source, "set");
    await wait(p, `document.querySelector('${picker}')?.value === "${source.id}" &&
      document.querySelector('#sheet-switch [data-sheet="set"]')?.ariaPressed === "true"`, "review and source disagree");
    const fits = await p.js(`document.documentElement.scrollWidth <= innerWidth &&
      [...document.querySelectorAll('#sheet-switch button, ${picker}')].every(b => {
        const r = b.getBoundingClientRect();
        return r.width > 0 && r.left >= 0 && r.right <= innerWidth && r.top >= 0 && r.bottom <= innerHeight;
      })`);
    assert.equal(fits, true, `sheet controls overflow at ${width}px`);
    await p.shot(join(ctx.out, `phone-${width}.png`));
    await press(p, '#sheet-switch [data-sheet="disk"]');
    await shown(p, source, "disk");
  }
}

async function checkLongNames(p, ctx, api) {
  p.step = "recognize a long SSH name and root before deletion";
  const host = "simulation-buildfarm-reproducible-pipeline-west-prod";
  const path = "/storage/audit/external/snapshots/2026-12-30/exports/output";
  const { id } = await api("sources/open", { kind: "ssh", host, path });
  const route = prefix({ id });
  const status = await api(route + "status");
  const { items } = await api(route + "children?id=0&limit=1");
  await api(route + "set/add", {
    id: items[0].id, scan: status.scan_id, revision: status.set.revision, map_instance: status.map_instance,
  });
  await p.js("window.dispatchEvent(new Event('focus'))");
  const source = { id, title: host + ":" + path, mark: (await api(route + "set")).members[0].path };
  await go(p, source, "set");
  const checkReview = async () => {
    await wait(p, `(() => {
      const source = document.querySelector(".set-source");
      const [machine, folder] = source.querySelectorAll("bdi");
      return machine.innerText.endsWith("prod") && folder.innerText.endsWith("output") &&
        [machine, folder].every(el => el.scrollWidth <= el.clientWidth + 1) &&
        source.title.includes("${host}") && source.title.includes("${path}") &&
        document.querySelector(".set-list-delete").ariaLabel.includes(source.title);
    })()`, "missing source suffix or incomplete review description");
  };
  await checkReview();
  assert.match(await p.text(group(source) + " .source-name"), /^sim.*prod$/);
  await p.shot(join(ctx.out, "long-source.png"));
  await p.viewport(390, 800, 1, true);
  await wait(p, `document.querySelector('${picker}')?.offsetWidth > 0`, "no phone picker");
  await checkReview();
  await p.key("h");
  await wait(p, `(() => {
    const button = document.querySelector('.home-now .home-action');
    const range = document.createRange();
    range.selectNodeContents(button.lastChild);
    return button.offsetWidth && range.getClientRects().length === 1 && button.getBoundingClientRect().right <= innerWidth;
  })()`, "the long host squeezed To delete on Home");
  await p.viewport(1280, 800);
}

export default async function sourceSheets(ctx) {
  if (!ctx.mock || process.env.MAIOR_API) return { failures: [], notes: ["mock only"] };
  const page = await launch({ w: 1440, h: 900, reduced: true, headed: ctx.headed });
  const token = "ssh-sheets";
  const api = async (path, params) => {
    const url = new URL("/api/v1/" + path, ctx.origin);
    if (params) url.search = new URLSearchParams(params);
    const response = await fetch(url, { method: params ? "POST" : "GET", headers: { "X-Maior-Token": token } });
    assert.ok(response.ok, `${path}: ${response.status}`);
    return response.status === 204 ? null : response.json();
  };
  try {
    page.step = "five source groups";
    const url = await ctx.scenario(token);
    const { sources } = await api("sources");
    assert.equal(sources.length, 5);
    for (const source of sources) {
      const status = await api(prefix(source) + "status");
      source.instance = status.map_instance;
      source.title = (source.host ? source.host + ":" : "") + status.root_path;
      source.mark = (await api(prefix(source) + "set")).members[0].path;
    }
    const [local, work, archive] = sources;
    await page.nav(ctx.with({ theme: "light" }, url));
    await shown(page, local, "disk");
    await checkGroups(page, sources);
    await page.shot(join(ctx.out, "five-sources.png"));
    await checkRail(page, ctx, sources.at(-1));
    await checkEdit(page, api, sources);
    await page.shot(join(ctx.out, "archive.png"));
    await checkFolder(page, api, local, work);
    await checkPhone(page, ctx, sources);
    await page.viewport(1280, 800);
    await go(page, work, "disk");
    page.step = "close one root while its sibling stays open";
    await press(page, group(work) + " .source-close");
    await shown(page, local, "disk");
    await checkGroups(page, sources.filter(s => s !== work));
    await go(page, archive, "set");
    await checkLongNames(page, ctx, api);

    page.step = "an offline host still has a route back to the local map";
    await page.nav(ctx.with({ theme: "dark" }, await ctx.scenario("ssh-missing")));
    await wait(page, "!!document.querySelector('#rail [data-source]:not([data-source=local]) .rail-tab')", "missing offline source");
    await press(page, '#rail [data-source]:not([data-source="local"]) [data-source-sheet="disk"]');
    await wait(page, "!!document.querySelector('#host-sheet[data-kind=failed]:not([hidden])')", "no offline sheet");
    assert.equal(await page.js("document.querySelector('#app').dataset.tree"), "none");
    await page.shot(join(ctx.out, "offline.png"));
    await go(page, local, "disk");
    assert.deepEqual(page.takeErrors(), []);
    return { failures: [], notes: ["five roots, isolated marks, Back/Forward, folder identity, phone, close and offline"] };
  } catch (error) {
    await page.shot(join(ctx.out, "failure.png"));
    throw new Error(`${page.step}: ${error.message}`, { cause: error });
  } finally {
    await page.close();
  }
}
