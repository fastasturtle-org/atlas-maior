// The local map and all four SSH roots deliberately reuse scan 1, node 1 and mark 1.
import assert from "node:assert/strict";
import { join } from "node:path";
import { launch, until } from "../cdp.mjs";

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

// Pause the outgoing edit until we can verify both the route and the navigation lock.
function holdEdit() {
  const send = window.fetch;
  window.fetch = async (input, options) => {
    const url = new URL(input, location.href);
    if (options?.method === "POST") {
      window.edit = { path: url.pathname, instance: url.searchParams.get("map_instance") };
      await new Promise((resolve) => { window.release = resolve; });
      window.fetch = send;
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
