import { join } from "node:path";
import { launch, SHIFT, sleep } from "../cdp.mjs";

async function checkFocus(page, ctx, failures, w, h, theme, mobile) {
  page.step = `collapsed review at ${w}px`;
  await page.viewport(w, h, 1, mobile);
  await page.nav(ctx.with({ theme }, await ctx.scenario("delete-cancel")));
  if (!(await page.waitReady())) throw Error("the map did not appear");
  const tab = await page.rect("#sheet-switch [data-sheet=set]");
  await page.click(tab.x + tab.w / 2, tab.y + tab.h / 2);
  await sleep(400);
  // Count every attempted submission, including a request cancelled by the mock.
  await page.js(`(() => {
    const send = window.fetch;
    window.submissions = 0;
    window.fetch = (url, options) => {
      if (options?.method === "POST" && url.includes("/api/v1/set/delete?")) window.submissions++;
      return send(url, options);
    };
  })()`);
  const focused = "document.activeElement?.matches('.set-list-delete')";
  for (const key of [" ", "Enter"]) {
    for (let n = 0; n < 24 && !(await page.js(focused)); n++) await page.key("Tab");
    if (!(await page.js(focused))) throw Error(`${w}px: cannot reach Delete on the expanded sheet`);
    await page.key("Escape");
    await sleep(400);
    if (!(await page.js(`document.activeElement === document.querySelector('#grabber') &&
        document.querySelector('#panel').dataset.stop === "peek" &&
        document.querySelector('#review-root').inert`))) failures.push(`${w}px: focus was not returned to the grabber`);
    await page.shot(join(ctx.out, `collapsed-${w}.png`));
    await page.key(key, key === "Enter" ? { text: "\r" } : {});
    await sleep(400);
    if ((await page.js("window.submissions")) !== 0) failures.push(`${w}px: a key activated the hidden Delete button`);
    if (!(await page.js(`document.querySelector('#app').dataset.sheet === "set" &&
        document.querySelector('#panel').dataset.stop !== "peek" &&
        !document.querySelector('#review-root').inert`))) failures.push(`${w}px: the grabber did not reopen the review`);
  }
  await page.key("Escape");
  for (const modifiers of [0, SHIFT]) {
    for (let i = 0; i < 12; i++) {
      await page.key("Tab", { modifiers });
      if (await page.js("!!document.activeElement?.closest('#review-root')")) {
        failures.push(`${w}px: Tab reached a collapsed review`);
        break;
      }
    }
  }
}

export default async function sheet(ctx) {
  const failures = [];
  if (!ctx.mock) return { failures, notes: ["mock only"] };
  const page = await launch({ w: 640, h: 860, headed: ctx.headed });
  try {
    await checkFocus(page, ctx, failures, 640, 860, "light", false);
    await checkFocus(page, ctx, failures, 390, 844, "dark", true);
    for (const e of page.takeErrors()) failures.push(`${e.kind} ${e.text ?? e.status}`);
  } finally {
    await page.close();
  }
  return { failures, notes: [] };
}
