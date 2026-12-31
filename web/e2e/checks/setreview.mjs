import { join } from "node:path";
import { CTRL, META, launch, sleep, until } from "../cdp.mjs";

// Hold the lookup that decides what M changes. The command can stay open as the list catches up.
async function pendingExclusion(ctx, page) {
  page.step = "open the review while an exclusion is being saved";
  await page.viewport(1320, 845);
  await page.nav(await ctx.scenario("delete-cancel"));
  if (!(await page.waitReady())) throw new Error("Missing mock map");
  await page.js('(' + (() => {
    const send = window.fetch;
    const row = document.querySelector("#list .row");
    window.submissions = 0;
    window.fetch = async (url, options) => {
      const { pathname, searchParams } = new URL(url, location.href);
      if (pathname.endsWith("/set/delete") && options?.method === "POST") window.submissions++;
      const response = await send(url, options);
      if (pathname.endsWith("/node") && searchParams.get("id") === row.dataset.id && !window.release) {
        await new Promise((resolve) => { window.release = resolve; });
      }
      return response;
    };
  }).toString() + ')()');
  const row = await page.rect("#list .row");
  await page.click(row.x + 40, row.y + row.h / 2);
  await page.key("m");
  await page.key("2");
  const wait = (exp) => until(() => page.js(exp), { timeout: 5000 });
  if (!(await wait("!!window.release && document.querySelector('.set-list-delete')?.disabled"))) {
    throw new Error("The button allowed a delete before the lookup finished");
  }
  await page.js("document.querySelector('.set-list-delete').click()");
  await page.key("k", { modifiers: process.platform === "darwin" ? META : CTRL });
  await page.type("Delete the marked items");
  await page.key("Enter");
  if (!(await wait("document.querySelector('.commands-item[aria-disabled=true]')?.offsetWidth > 0"))) {
    throw new Error("The command allowed a delete before the exclusion");
  }
  await page.shot(join(ctx.out, "pending-exclusion.png"));
  await page.js("window.release()");
  if (!(await wait("document.querySelector('.set-list-kept') && document.querySelector('.set-list-delete:enabled') && !document.querySelector('.commands-item[aria-disabled=true]') && window.submissions === 0"))) {
    throw new Error("The exclusion did not update both controls or a delete was submitted");
  }
  await page.key("Escape");
  await page.shot(join(ctx.out, "saved-exclusion.png"));
}

async function unknownWhileAway(ctx, page) {
  page.step = "an interrupted request finishes on another sheet";
  await page.nav(await ctx.scenario("delete-cancel"));
  if (!(await page.waitReady())) throw new Error("Missing mock map");
  await page.key("2");
  const wait = (exp) => until(() => page.js(exp), { timeout: 8000 });
  if (!(await wait("!!document.querySelector('.set-list-delete:enabled')"))) throw new Error("Missing review");
  await page.js('(' + (() => {
    const send = window.fetch;
    window.posts = window.reads = 0;
    window.fetch = (url, options) => {
      if (new URL(url, location.href).pathname.endsWith("/set/delete")) {
        if (options?.method === "POST") {
          window.posts++;
          return Promise.reject(new TypeError("Failed to fetch"));
        }
        window.reads++;
      }
      return send(url, options);
    };
    document.querySelector(".set-list-delete").click();
  }).toString() + ')()');
  if (!(await wait("document.body.innerText.includes('Checking deletion status')"))) throw new Error("No pending notice");
  await page.key("1");
  if (!(await wait("window.reads === 3 && document.querySelector('#app').dataset.sheet === 'disk'"))) throw new Error("Missing status checks");
  await sleep(250);
  await page.key("2");
  if (!(await wait("document.body.innerText.includes('Deletion status unknown') && posts === 1 && reads === 3"))) {
    throw new Error("The unknown status was lost or the request was repeated");
  }
  await page.shot(join(ctx.out, "unknown-on-return.png"));
}

export default async function setreview(ctx) {
  const failures = [];
  if (!ctx.mock || process.env.MAIOR_API) return { failures, notes: ["mock only"] };
  const page = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    await pendingExclusion(ctx, page);
    await unknownWhileAway(ctx, page);
    for (const [w, h, theme] of [[1280, 800, "light"], [390, 844, "dark"]]) {
      page.step = `review at ${w}px`;
      await page.viewport(w, h);
      await page.nav(ctx.with({ theme }, await ctx.scenario("delete-cancel")));
      if (!(await page.waitReady())) return { failures: ["the map did not appear"], notes: [] };
      await page.key("2");
      if (!(await until(() => page.js("document.querySelectorAll('.set-list-row').length === 3 && !!document.querySelector('.set-list-delete:enabled')")))) {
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
