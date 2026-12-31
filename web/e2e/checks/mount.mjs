import assert from "node:assert/strict";
import { join } from "node:path";
import { launch, until } from "../cdp.mjs";

export default async function mount(ctx) {
  if (!ctx.mock || process.env.MAIOR_API) return { failures: [], notes: ["mock only"] };
  const page = await launch({ w: 1440, h: 900, reduced: true, headed: ctx.headed });
  const token = "ssh-mount";
  const get = async (path) => {
    const response = await fetch(ctx.origin + "/api/v1/" + path, { headers: { "X-Maior-Token": token } });
    assert.ok(response.ok, path + " returned " + response.status);
    return response.json();
  };
  const wait = async (condition, message) => {
    assert.ok(await until(() => page.js(condition), { timeout: 10000, every: 60 }), message);
  };
  const click = async (selector, count = 1) => {
    const box = await page.rect(selector);
    assert.ok(box?.w && box.h, "cannot click " + selector);
    await page.click(box.x + box.w / 2, box.y + box.h / 2, { count });
  };
  const shot = (name) => page.shot(join(ctx.out, name + ".png"));
  try {
    page.step = "open a skipped folder in the SSH map";
    const url = await ctx.scenario(token);
    const { sources } = await get("sources");
    const { id } = sources.find((s) => s.kind === "ssh" && s.root_path === "/");
    const host = (path) => get(`trees/${id}/${path}`);
    const local = await get("status");
    const localMarks = await get("set");
    const before = await host("status");
    const marks = await host("set");
    const path = "/home/demo/work";
    const target = before.ready.not_entered.items.find((m) => m.path === path);
    await page.nav(url + "#@" + id + path);
    await wait("!!document.querySelector('button.scan-mount:not(:disabled)')", "no action for the skipped folder");
    await page.styled();
    assert.equal(await page.text(".scan-mount"), "Scan & add to map");
    await shot("skipped-folder");
    page.step = "stop a mount scan started from the place block";
    await click(".scan-mount");
    await wait("document.querySelector('.edition-action')?.hidden === false", "no Stop");
    assert.deepEqual((await host("status")).scanning.mount, target);
    await click(".edition-action");
    await wait("document.querySelector('.edition-run')?.textContent === 'scan stopped' && !document.querySelector('.scan-mount').disabled",
      "cannot retry after Stop");
    const stopped = await host("status");
    assert.equal(stopped.cancelled, true);
    assert.equal(stopped.scan_id, before.scan_id);
    assert.deepEqual(stopped.ready, before.ready);
    assert.deepEqual(await host("set"), marks);

    page.step = "add the mount from the access dialog at the SSH root";
    await click("#scan-root");
    assert.ok(await page.waitReady(8000), "the SSH root did not load");
    const root = `location.hash === "#@${id}/" && document.querySelector("#scan-root").disabled &&
      document.querySelector("#scan-root bdi").textContent === "build-host:/" &&
      document.querySelector('#app[data-tree="shown"][data-sheet="disk"]') &&
      document.querySelector('.map-surface canvas')?.width > 10`;
    await wait(root, "expected the remote disk sheet at /");
    const start = await page.js("performance.timeOrigin");
    const hasBranch = "document.querySelector('#list').textContent.includes('workspace.tar.gz')";
    assert.equal(await page.js(hasBranch), false);
    await click("#scan-access");
    await click(".access-group:has(.access-add) .access-toggle[aria-expanded=false]");
    assert.equal(await page.text(".access-add bdi"), path);
    assert.equal(await page.text(".access-add span"), "Scan & add");
    assert.deepEqual(await page.js(`[...document.querySelectorAll(".access-group:has(.access-add) li > bdi")].map(b => b.textContent)`),
      ["/dev", "/proc"]);
    await shot("access");
    await page.js("performance.clearResourceTimings()");
    await click(".access-add bdi", 2);
    await wait(`document.querySelector('#access-root').hidden && !document.querySelector('.edition-action').hidden &&
      document.querySelector('.edition-run').textContent.includes('work')`, "map did not start adding work");
    assert.equal(await page.js(root), true, "lost the SSH map while scanning");
    assert.deepEqual((await host("status")).ready, before.ready);
    assert.equal(await page.js(hasBranch), false);
    await shot("adding");
    await wait(`!document.querySelector('#scan-access').hidden && document.querySelector('#scan-access').title.includes('2 skipped folders') &&
      !document.querySelector('#review-marks').hidden && !document.querySelector('#rescan').disabled`, "map or marks did not refresh");
    await wait(hasBranch, "new files did not appear on the map");
    assert.equal(await page.js(root), true, "lost the SSH root after adding the folder");
    const requests = await page.js(`performance.getEntriesByType('resource').map(e => new URL(e.name))
      .filter(u => u.pathname.endsWith("/scan/mount")).map(u => u.pathname)`);
    assert.deepEqual(requests, [`/api/v1/trees/${id}/scan/mount`], "duplicate or misrouted scan");
    const after = await host("status");
    assert.notEqual(after.scan_id, before.scan_id);
    const branch = await host("resolve?path=" + encodeURIComponent(path));
    assert.ok(branch.files > 0 && !branch.not_entered);
    assert.deepEqual(after.ready.crossed_mounts, [{ path, allocated: branch.allocated }]);
    assert.equal(after.ready.allocated, before.ready.allocated + branch.allocated);
    assert.deepEqual(after.ready.not_entered.items.map(m => m.path), ["/dev", "/proc"]);
    await shot("added");

    page.step = "rescan the SSH map without losing the folder or the marks";
    await click("#rescan");
    await wait("!document.querySelector('.edition-action').hidden", "rescan did not start");
    await wait("!document.querySelector('#scan-access').hidden && !document.querySelector('#rescan').disabled", "rescan did not finish");
    const again = await host("status");
    assert.notEqual(again.scan_id, after.scan_id);
    assert.deepEqual(again.ready.crossed_mounts, after.ready.crossed_mounts);
    assert.equal(again.ready.allocated, after.ready.allocated);
    await wait(hasBranch, "the added files disappeared after a rescan");
    assert.equal(await page.js(root), true);
    assert.equal(await page.js("performance.timeOrigin"), start, "unexpected reload");
    assert.deepEqual((await host("set")).members.map(m => m.path), marks.members.map(m => m.path));
    assert.deepEqual(await get("status"), local);
    assert.deepEqual(await get("set"), localMarks);
    assert.deepEqual(page.takeErrors(), []);
    return { failures: [], notes: [] };
  } catch (error) {
    await shot("failure");
    throw new Error(`${page.step}: ${error.message}`, { cause: error });
  } finally {
    await page.close();
  }
}
