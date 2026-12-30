import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

function fits() {
  const reason = document.querySelector(".place-lock span");
  const row = document.querySelector(".place-row");
  const notice = document.querySelector("#status-message .notice-text");
  return reason.clientHeight > 0 && reason.scrollHeight <= reason.clientHeight + 1 &&
    notice.clientWidth > 0 && notice.scrollWidth <= notice.clientWidth + 1 &&
    row.scrollWidth <= row.clientWidth + 1 && row.getBoundingClientRect().bottom < innerHeight &&
    document.documentElement.scrollWidth <= innerWidth;
}

function caption() {
  const renderer = window.maiorRenderer;
  const layout = renderer.layout;
  const bounds = renderer.element.getBoundingClientRect();
  const label = renderer.labelBoxes().find((t) => layout.labels.get(layout.id[t.slot]) === "ST");
  if (!label) return null;
  const id = layout.id[label.slot];
  return { id, child: layout.chains.get(id)?.[0], x: bounds.left + label.box.x + 4, y: bounds.top + label.box.y + 5 };
}

export default async function driveMarks(ctx) {
  if (!ctx.mock || process.env.MAIOR_API) return { failures: [], notes: ["mock only"] };
  const page = await launch({ w: 1280, h: 800, reduced: true, headed: ctx.headed });
  const failures = [];
  const check = (ok, text) => { if (!ok) failures.push(page.step + " — " + text); };
  const wait = (exp) => until(() => page.js(exp), { timeout: 3500, every: 50 });
  const point = async (selector) => {
    const r = await page.rect(selector);
    if (!r?.h || !r.w) throw new Error(page.step + " — missing " + selector);
    return [r.x + r.w / 2, r.y + r.h / 2];
  };
  const read = async (endpoint) => {
    const response = await fetch(ctx.origin + "/api/v1/" + endpoint, { headers: { "X-Maior-Token": "drive-protected" } });
    if (!response.ok) throw new Error("Missing drive-marks fixture");
    return response.json();
  };
  const members = async () => (await read("set")).members.map((m) => m.path).sort().join("|");
  const refusal = "Cannot mark C:\\ST · Owned by another user or group";
  const notice = () => wait("document.querySelector('#status-message .notice-text')?.textContent === " + JSON.stringify(refusal));
  try {
    for (const [w, h, theme] of [[1280, 800, "light"], [930, 740, "dark"]]) {
      page.step = "protected selection " + w;
      const url = await ctx.scenario("drive-protected");
      const status = await read("status");
      if (status.root_path !== "C:/" || status.system !== "Windows" || await members() !== "C:/Qt") {
        throw new Error("Expected the generated Windows drive and a marked Qt folder");
      }
      const item = (name) => read("resolve?" + new URLSearchParams({ scan: status.scan_id, path: "C:/" + name }));
      const st = await item("ST"), qt = await item("Qt");
      await page.viewport(w, h);
      await page.nav(ctx.with({ theme }, url));
      if (!(await page.waitReady(8000))) throw new Error("No drive map");
      if (w < 1200) {
        await page.key("p");
        await sleep(350);
      }
      const row = (id) => '#list .row[data-id="' + id + '"] .row-name';
      await page.click(...await point(row(st.id)));
      check(await wait("document.querySelector('.place-lock:not([hidden])')?.textContent === 'Owned by another user or group'"),
        "missing lock reason");
      await page.move(...await point(row(qt.id)));
      check(await wait("document.querySelector('.locator')?.title === 'C:\\\\Qt'"), "Qt was not under the pointer");
      await page.key("m");
      check(await notice() && await members() === "C:/Qt", "M acted on the wrong folder");
      await page.move(8, 8);
      await sleep(200);
      check(await page.js(`(${fits})()`) === true, "protection reason did not fit");
      await page.shot(join(ctx.out, "protected-" + w + ".png"));
      if (w === 1280) {
        await page.key("Escape");
        await page.move(...await point(row(qt.id)));
        await sleep(120);
        await page.key("m");
        check(await wait("document.querySelector('#status-message').textContent.includes('Unmarked Qt')") &&
          await members() === "", "M did not unmark the hovered Qt folder");
        await page.click(...await point(row(qt.id)));
        await wait("!!document.querySelector('.place .set-toggle:not([hidden])')");
        await page.click(...await point(".place .set-toggle"));
        check(await until(async () => await members() === "C:/Qt", { timeout: 3000 }), "mouse did not mark Qt");
      }
    }

    page.step = "collapsed chain";
    await page.viewport(1280, 800);
    await page.nav(ctx.with({ debug: "1" }, await ctx.scenario("drive-protected")));
    if (!(await page.waitReady(8000))) throw new Error("No chain map");
    const target = await page.js(`(${caption})()`);
    if (!target?.child) throw new Error("Missing ST folder caption or collapsed chain");
    await page.click(target.x, target.y, { button: "right" });
    const child = '#menu .chain-row[data-id="' + target.child + '"] .sign-mark';
    check(await wait("document.querySelector(" + JSON.stringify(child) + ")?.dataset.move === 'add'"), "missing explicit child action");
    check(await page.js("Number(document.activeElement.dataset.id) === " + target.id) &&
      !(await page.visible("#menu .item-mark")) && !(await page.visible("#menu .item-delete")), "menu substituted the child");
    await page.key("m");
    check(await notice() && await members() === "C:/Qt", "focused protected head changed marks");
    await page.click(...await point(child));
    check(await wait("document.querySelector(" + JSON.stringify(child) + ")?.dataset.move === 'remove'") &&
      await members() === "C:/Qt|C:/ST/STM32CubeIDE", "explicit child action changed its parent");
    for (const error of page.takeErrors()) failures.push(error.text ?? error.kind);
  } finally {
    await page.close();
  }
  return { failures };
}
