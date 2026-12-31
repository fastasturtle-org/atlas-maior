import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

// On reload, hold the first progress reply until both the review and the new map have loaded.
function waitForProgress() {
  const send = window.fetch;
  window.posts = window.reads = 0;
  window.fetch = async (url, options) => {
    const path = new URL(url, location.href).pathname;
    if (path.endsWith("/delete") && options?.method === "POST") window.posts++;
    const response = await send(url, options);
    if (path === "/api/v1/delete" && options?.method === "GET" && ++window.reads === 1) {
      await new Promise((resolve) => { window.release = resolve; });
    }
    return response;
  };
}

// A rejected POST never ran. A replacement discovered by a later progress GET
// cannot tell us whether the old server completed the request.
async function replaced(ctx, page, wait, refused) {
  page.step = refused ? "a new helper refuses an outdated removal" : "the helper changes before the first progress read";
  await page.viewport(1280, 800);
  await page.nav(await ctx.scenario("delete-cancel"));
  if (!(await page.waitReady())) throw new Error("Missing mock map");
  await page.js("document.querySelector('#list .row').click()");
  if (!(await wait("document.querySelector('.delete-now:enabled')?.offsetWidth > 0"))) throw new Error("Missing Delete now");
  const hook = await page.send("Page.addScriptToEvaluateOnNewDocument", { source: `{
    const request = window.fetch;
    window.fetch = (url, options) => {
      if (options?.method === "POST" && new URL(url, location.href).pathname.endsWith("/delete"))
        sessionStorage.setItem("removalPosts", "replayed");
      return request(url, options);
    };
  }` });
  await page.js(`(() => {
    sessionStorage.setItem("removalPosts", "0");
    const request = window.fetch;
    window.fetch = async (target, options) => {
      if (new URL(target, location.href).pathname !== "/api/v1/delete") return request(target, options);
      if (options.method === "POST") {
        sessionStorage.setItem("removalPosts", String(Number(sessionStorage.getItem("removalPosts")) + 1));
        if (!${refused}) {
          await request(target, options);
          throw new TypeError("Failed to fetch");
        }
      }
      return Response.json({error: "map_replaced"}, {status: 409});
    };
    document.querySelector(".delete-now").click();
  })()`);
  const expected = refused ? "Request declined" : "Deletion status unknown";
  if (!(await wait(`document.querySelector("#delete-log:not([hidden]) p")?.innerText.includes("${expected}")`)))
    throw new Error("Missing replacement result: " + expected);
  if (!(await page.waitReady()) || await page.js('sessionStorage.getItem("removalPosts")') !== "1")
    throw new Error("The new page was unavailable or repeated a removal");
  await page.send("Page.removeScriptToEvaluateOnNewDocument", { identifier: hook.result.identifier });
  await page.viewport(375, 700);
  await sleep(350);
  const fits = await page.js(`(() => {
    const log = document.querySelector("#delete-log");
    const button = log.querySelector("button").getBoundingClientRect();
    return log.scrollWidth <= log.clientWidth + 1 && log.scrollHeight <= log.clientHeight + 1 &&
      document.elementFromPoint(button.x + button.width / 2, button.y + button.height / 2) === log.querySelector("button");
  })()`);
  if (!fits) throw new Error("The result or Dismiss is clipped on a narrow map");
  await page.shot(join(ctx.out, refused ? "declined.png" : "unknown.png"));
  await page.js('document.querySelector("#delete-log button").click()');
}

async function reloadItem(ctx, page, wait) {
  page.step = "reload while the mock is removing a single folder";
  await page.viewport(1320, 845);
  await page.nav(await ctx.scenario("delete-log-error"));
  if (!(await page.waitReady())) throw new Error("Missing mock map");
  await page.js("document.querySelector('#list .row').click()");
  if (!(await wait("document.querySelector('.delete-now:enabled')?.offsetWidth > 0"))) throw new Error("Missing Delete now");
  await page.js("document.querySelector('.delete-now').click()");
  if (!(await wait("document.body.innerText.includes('Deleting build')"))) throw new Error("No running job");
  const hook = await page.send("Page.addScriptToEvaluateOnNewDocument", { source: "(" + waitForProgress.toString() + ")()" });
  await page.send("Page.reload");
  if (!(await wait("!!window.release && document.querySelector('#list .row')?.offsetWidth > 0"))) throw new Error("No recovery read");
  await page.key("2");
  if (!(await wait("document.querySelector('.set-list-delete')?.disabled && document.querySelector('.set-list-clear')?.disabled"))) {
    throw new Error("The new page allowed changes before the first progress reply");
  }
  await page.key("1");
  await page.js("window.release()");
  const warning = "document.querySelector('#delete-log:not([hidden]) p')?.innerText.includes('Item deleted. Could not write to the deletion log.')";
  if (!(await wait(warning + " && !window.posts"))) throw new Error("The recovered outcome is missing or a POST was replayed");
  await sleep(700);
  await page.shot(join(ctx.out, "item-reloaded.png"));
  await page.js("document.querySelector('#delete-log button').click()");
  await page.send("Page.reload");
  if (!(await page.waitReady()) || !(await page.js("!window.posts && !window.reads && document.querySelector('#delete-log').hidden"))) {
    throw new Error("Dismissed item result came back");
  }
  await page.send("Page.removeScriptToEvaluateOnNewDocument", { identifier: hook.result.identifier });
  page.step = "blocked tab storage still lets the original page follow a cancelled request";
  await page.send("Page.addScriptToEvaluateOnNewDocument", {
    source: "for (const key of ['getItem', 'setItem', 'removeItem']) Object.defineProperty(sessionStorage, key, { value() { throw new Error('Storage disabled'); } })",
  });
  await page.nav(await ctx.scenario("delete-cancel"));
  if (!(await page.waitReady())) throw new Error("Missing map without tab storage");
  await page.js("document.querySelector('#list .row').click()");
  if (!(await wait("document.querySelector('.delete-now:enabled')?.offsetWidth > 0"))) throw new Error("Missing Delete now");
  await page.js("document.querySelector('.delete-now').click()");
  if (!(await wait("document.body.innerText.includes('Cancelled. Nothing was deleted.')"))) throw new Error("Missing cancellation");
}

export default async function deletelog(ctx) {
  const failures = [];
  if (!ctx.mock || process.env.MAIOR_API) return { failures, notes: ["mock only"] };
  const page = await launch({ w: 1280, h: 800, headed: ctx.headed });
  const wait = (expression) => until(() => page.js(expression), { timeout: 10000 });
  try {
    for (const kind of ["item", "set"]) {
      page.step = `${kind} removal with a failed log write`;
      await page.viewport(1280, 800);
      await page.nav(ctx.with({ theme: kind === "item" ? "light" : "dark" }, await ctx.scenario("delete-log-error")));
      if (!(await page.waitReady())) throw new Error("Missing mock map");
      const selector = kind === "item" ? ".delete-now" : ".set-list-delete";
      await page.js(`document.querySelector("${kind === "item" ? "#list li.row" : "#review-marks"}").click()`);
      if (!(await wait(`document.querySelector("${selector}:enabled")?.offsetWidth > 0`))) throw new Error("Missing " + selector);
      await page.js(`document.querySelector("${selector}").click()`);
      if (!(await wait(`document.querySelector("#app[data-sheet=disk] #delete-log")?.offsetWidth > 0`))) {
        throw new Error("Missing log warning on Disk after " + kind + " removal");
      }
      const message = await page.text("#delete-log p");
      const outcome = kind === "item" ? "Item deleted." : "Deleted 3 items, ";
      if (!message.startsWith(outcome) || !message.endsWith(" Could not write to the deletion log.")) failures.push(`${kind}: wrong outcome or warning`);
      for (const [w, h] of [[1280, 800], [390, 844]]) {
        page.step = `${kind} warning at ${w}px`;
        await page.viewport(w, h);
        await sleep(900); // Let the new map and bottom sheet settle after the resize.
        const fits = await wait(`(() => {
          const log = document.querySelector("#delete-log");
          const rect = log.getBoundingClientRect();
          const button = log.querySelector("button").getBoundingClientRect();
          return rect.width > 0 && rect.left >= 0 && rect.right <= innerWidth &&
            rect.top >= document.querySelector(".topbar").getBoundingClientRect().bottom &&
            rect.bottom <= document.querySelector("#body").getBoundingClientRect().top &&
            [log, ...log.children].every(e => e.scrollWidth <= e.clientWidth + 1 && e.scrollHeight <= e.clientHeight + 1) &&
            document.elementFromPoint(button.x + button.width / 2, button.y + button.height / 2) === log.querySelector("button");
        })()`);
        if (!fits) failures.push(`${kind}: the warning or Dismiss was clipped at ${w}px`);
        await page.shot(join(ctx.out, `${kind}-${w}.png`));
      }
      await page.js('document.querySelector("#delete-log button").click()');
      if (await page.visible("#delete-log")) failures.push(`${kind}: Dismiss left the warning open`);
      for (const error of page.takeErrors()) failures.push(`${kind}: ${error.kind} ${error.text ?? error.status}`);
    }
    await replaced(ctx, page, wait, false);
    await replaced(ctx, page, wait, true);
    await reloadItem(ctx, page, wait);
    for (const error of page.takeErrors()) failures.push("reload: " + error.text);
  } finally {
    await page.close();
  }
  return { failures, notes: [] };
}
