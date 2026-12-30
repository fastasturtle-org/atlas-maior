import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

export default async function setreview(ctx) {
  const failures = [];
  if (!ctx.mock) return { failures, notes: ["mock only"] };
  const page = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    for (const [w, h, theme] of [[1280, 800, "light"], [390, 844, "dark"]]) {
      page.step = `review at ${w}px`;
      await page.viewport(w, h);
      await page.nav(ctx.with({ theme }, await ctx.scenario("delete-cancel")));
      if (!(await page.waitReady())) return { failures: ["the map did not appear"], notes: [] };
      await page.key("2");
      if (!(await until(() => page.js("document.querySelectorAll('.set-list-row').length === 3")))) {
        return { failures: ["the initial three marks did not appear"], notes: [] };
      }
      // Change the mock list between the click and the POST, just as a second window could.
      await page.js(`(() => {
        const send = window.fetch;
        window.submissions = 0;
        window.fetch = async (url, options) => {
          if (options?.method === "POST" && url.includes("/api/v1/set/delete?") && ++window.submissions === 1) {
            const headers = { "X-Maior-Token": "delete-cancel" };
            const list = await (await send("/api/v1/set", { headers })).json();
            const query = new URLSearchParams({ entry: list.members[0].entry, revision: list.revision });
            await send("/api/v1/set/remove?" + query, { method: "POST", headers });
          }
          return send(url, options);
        };
        document.querySelector(".set-list-delete").click();
      })()`);
      const reviewed = await until(() => page.js(`
        document.querySelector(".set-list-phase")?.innerText.includes("Review the list again") &&
        document.querySelectorAll(".set-list-row").length === 2`), { timeout: 5000 });
      if (!reviewed) failures.push(`${w}px: the current list and review message did not appear`);
      await page.js("window.dispatchEvent(new Event('focus'))");
      await sleep(500);
      if ((await page.js("window.submissions")) !== 1) failures.push(`${w}px: unexpected delete count`);
      await page.shot(join(ctx.out, `conflict-${w}.png`));
      for (const error of page.takeErrors()) {
        if (error.status !== 409 && !/status of 409/.test(error.text)) failures.push(`${w}px: ${error.kind} ${error.text ?? error.status}`);
      }

      page.step = `review without delete at ${w}px`;
      await page.nav(ctx.with({ theme }, await ctx.scenario("review-only")));
      if (!(await page.waitReady())) return { failures: ["the review-only map did not appear"], notes: [] };
      if (!(await until(() => page.js('document.querySelector("#review-marks .review-label span")?.hidden === true'), { timeout: 5000 }))) {
        failures.push(`${w}px: the header offers delete in a review-only session`);
      }
      await page.key("2");
      const editable = await until(() => page.js(`
        document.querySelectorAll(".set-list-row").length === 3 &&
        document.querySelector(".set-list-note")?.innerText.includes("File deletion is off") &&
        !document.querySelector(".set-list-delete") && document.querySelector(".set-list-undo")?.disabled === false`),
        { timeout: 5000 });
      if (!editable) failures.push(`${w}px: the review-only controls did not appear`);
      await sleep(500);
      await page.shot(join(ctx.out, `review-only-${w}.png`));
      await page.js('document.querySelector(".set-list-undo")?.click()');
      if (!(await until(() => page.js('document.querySelectorAll(".set-list-row").length === 0'), { timeout: 5000 }))) {
        failures.push(`${w}px: one Undo did not restore the list`);
      }
      for (const error of page.takeErrors()) failures.push(`${w}px: ${error.kind} ${error.text ?? error.status}`);
    }
  } finally {
    await page.close();
  }
  return { failures, notes: [] };
}
