import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

function fits() {
  const box = document.querySelector(".drive-review");
  return [box, box.querySelector("bdi"), ...box.querySelectorAll("button")].every((item) => {
    const r = item.getBoundingClientRect();
    return r.left >= 0 && r.right <= innerWidth && r.top >= 0 && r.bottom <= innerHeight &&
      r.width > 0 && item.scrollWidth <= item.clientWidth + 1;
  });
}

function hoveredFolder() {
  const renderer = window.maiorRenderer;
  const layout = renderer.layout;
  const label = renderer.labelBoxes().find((t) => layout.labels.get(layout.id[t.slot]) === "ST");
  if (!label) return null;
  const bounds = renderer.element.getBoundingClientRect();
  return [bounds.left + label.box.x + 5, bounds.top + label.box.y + 5];
}

export default async function driveReview(ctx) {
  if (!ctx.mock || process.env.MAIOR_API) return { failures: [], notes: ["mock only"] };
  const page = await launch({ w: 1280, h: 800, reduced: true, headed: ctx.headed });
  const failures = [];
  const wait = (exp) => until(() => page.js(exp), { timeout: 3500, every: 50 });
  const check = (ok, text) => { if (!ok) failures.push(page.step + " — " + text); };
  const click = async (selector) => {
    const r = await page.rect(selector);
    if (!r?.h || !r.w) throw new Error(page.step + " — missing " + selector);
    await page.click(r.x + r.w / 2, r.y + r.h / 2);
  };
  const opened = "document.querySelector('#drive-review-root')?.hidden === false";
  const focused = "document.activeElement.matches('.drive-review .is-quiet')";
  try {
    for (const [w, h, theme, scenario] of [[1280, 800, "light", "drive-marks"], [390, 844, "dark", "drive-review-only"]]) {
      page.step = "ownership review " + w;
      const read = async (route) => {
        const reply = await fetch(ctx.origin + "/api/v1/" + route, { headers: { "X-Maior-Token": scenario } });
        if (!reply.ok) throw new Error("Missing test folder");
        return reply.json();
      };
      const url = await ctx.scenario(scenario);
      const status = await read("status");
      const st = await read("resolve?" + new URLSearchParams({ scan: status.scan_id, path: "C:/ST" }));
      const before = await read("set");
      if (status.root_path !== "C:/" || !st.can_review_owner || st.deletable || before.members[0]?.path !== "C:/Qt") {
        throw new Error("Expected the generated Windows drive");
      }
      await page.viewport(w, h);
      await page.nav(ctx.with({ theme }, url));
      if (!(await page.waitReady(8000))) throw new Error("Missing drive map");
      await page.js(`(() => {
        window.edits = [];
        const send = window.fetch;
        window.fetch = (url, opts) => {
          if (opts?.method === "POST") window.edits.push(new URL(url, location.href).pathname);
          return send(url, opts);
        };
      })()`);
      if (w === 390) {
        await page.key("p");
        await sleep(220);
        await click("#grabber");
        await sleep(250);
      }
      await click('#list .row[data-id="' + st.id + '"] .row-name');
      if (!(await wait("!!document.querySelector('.review-drive:not([hidden])')"))) throw new Error("Missing review action");
      check(!(await page.visible(".delete-now")), "the selected folder allowed immediate deletion");
      await page.move(8, 8);
      await sleep(180);
      check(await page.js(`[".place-lock span", ".review-drive", ".place-row"].every(selector => {
        const el = document.querySelector(selector);
        return el.clientWidth > 0 && el.scrollWidth <= el.clientWidth + 1 && el.scrollHeight <= el.clientHeight + 1;
      })`) === true, "clipped lock or review action");
      await page.shot(join(ctx.out, "selection-" + w + ".png"));
      await page.key("m");
      check(await wait(opened + " && " + focused), "M did not open the review with Cancel focused");
      check(await page.text(".drive-path") === "C:\\ST", "M targeted another folder");
      await page.key("Enter", { text: "\r" });
      check(await wait("document.querySelector('#drive-review-root').hidden"), "Enter did not cancel");
      check(await page.js("window.edits.length === 0"), "M or cancellation submitted an edit");
      await click(".review-drive");
      check(await wait(opened + " && " + focused), "Cancel did not have initial focus");
      check(await page.text(".drive-path") === "C:\\ST", "review did not name the folder");
      check(await page.js(`(${fits})()`) === true, "clipped path or buttons");
      await page.shot(join(ctx.out, "review-" + w + ".png"));
      await page.key("m");
      await page.key("h");
      await page.js("window.dispatchEvent(new Event('maior:home'))");
      check(await page.js(opened + " && " + focused), "a shortcut escaped the review");
      await page.key("Escape");
      check(await wait("document.activeElement.matches('.review-drive')"), "dismissal lost focus");
      check((await read("set")).revision === before.revision && await page.js("window.edits.length === 0"),
        "M or cancellation granted an exception");
      if (w === 1280) {
        await page.key("Enter", { text: "\r" });
        check(await wait(opened + " && " + focused), "keyboard could not reopen the review");
        await page.key("Tab");
        check(await page.js("document.activeElement.matches('.mark-anyway')"), "Tab did not reach Mark anyway");
        await page.key("Enter", { text: "\r" });
      } else {
        await click(".review-drive");
        await click(".mark-anyway");
      }
      check(await wait("document.querySelector('#status-message')?.textContent.includes('Marked ST')"), "the explicit mark failed");
      const after = await read("set");
      check(after.revision === before.revision + 1 && after.members.length === 2 &&
        after.members.some((m) => m.path === st.path && m.owner_reviewed) &&
        await page.js("window.edits.join() === '/api/v1/set/mark-drive-folder'"), "wrong item or request");
      await page.key("2");
      check(await wait("document.querySelector('.set-list-warning')?.textContent.includes('Owned by another user or group')"),
        "missing ownership warning in To delete");
      check(await page.visible(".set-list-delete") === status.delete_enabled, "the permission to delete changed");
      await page.shot(join(ctx.out, "marked-" + w + ".png"));
      for (const error of page.takeErrors()) failures.push(page.step + " — " + (error.text ?? error.kind));
      // Resizing a live map requests a new layout. Leave this fixture before the
      // next scenario resets its server, or a stale reply can reload this sheet.
      await page.nav("about:blank");
      if (!(await wait("location.href === 'about:blank'"))) throw new Error("The previous map did not close");
    }

    page.step = "closed panel and a concurrent edit";
    await page.viewport(1280, 800);
    await page.nav(ctx.with({ debug: "1" }, await ctx.scenario("drive-marks")));
    if (!(await page.waitReady(8000))) throw new Error("Missing drive map");
    const request = async (endpoint, method = "GET") => {
      const reply = await fetch(ctx.origin + "/api/v1/" + endpoint, { method, headers: { "X-Maior-Token": "drive-marks" } });
      if (!reply.ok) throw new Error("Drive fixture unavailable");
      return reply.json();
    };
    const before = await request("set");
    if (before.members[0]?.path !== "C:/Qt") throw new Error("Unexpected drive fixture");
    await page.key("p");
    await sleep(450);
    const at = await page.js(`(${hoveredFolder})()`);
    if (!Array.isArray(at)) throw new Error("Missing ST folder caption");
    await page.move(...at);
    check(await wait("document.querySelector('.locator')?.title.startsWith('C:\\\\ST')"), "missing hover on ST");
    await page.key("m");
    check(await wait("document.querySelector('#status-message .notice-action')?.textContent === 'Show folder'"),
      "no route to the hidden review action");
    await click("#status-message .notice-action");
    check(await wait("document.querySelector('#app')?.dataset.panel === 'open' && !!document.querySelector('.review-drive:not([hidden])')"),
      "the refusal did not lead back to the selected folder");
    await sleep(350);
    const point = await page.js(`(${hoveredFolder})()`);
    if (!Array.isArray(point)) throw new Error("Missing ST folder with open panel");
    await page.click(...point, { button: "right" });
    const menuAction = "#menu .item-mark[data-owner-review]";
    check(await wait("!!document.querySelector('" + menuAction + "')"), "missing explicit owner review on the map menu");
    check(await page.text("#menu .chain-row.is-item .chain-label") === "ST\\", "wrong Windows folder in the menu");
    await page.js("document.getElementById('status-map').style.display = 'none'");
    await page.shot(join(ctx.out, "menu-1280.png"));
    await click(menuAction);
    check(await wait(opened + " && " + focused) && await page.text(".drive-path") === "C:\\ST", "the map menu reviewed a different item");
    await page.key("Escape");
    check((await request("set")).revision === before.revision, "opening a menu review made an edit");
    await click(".review-drive");
    check(await wait(opened), "review did not open");
    const child = await request("resolve?" + new URLSearchParams({ scan: before.scan_id, path: "C:/ST/STM32CubeIDE" }));
    await request("set/add?" + new URLSearchParams({ scan: before.scan_id, id: child.id, revision: before.revision }), "POST");
    await page.js("window.dispatchEvent(new Event('focus'))");
    check(await wait("document.querySelector('#drive-review-root').hidden && document.querySelector('#status-message').textContent.includes('review changed')"),
      "an old review survived a revision change");
    check((await request("set")).members.map((m) => m.path).sort().join("|") === "C:/Qt|C:/ST/STM32CubeIDE",
      "a proposal for a child marked its parent");
    for (const error of page.takeErrors()) failures.push(page.step + " — " + (error.text ?? error.kind));
  } finally {
    await page.close();
  }
  return { failures };
}
