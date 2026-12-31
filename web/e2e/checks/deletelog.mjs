import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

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
  } finally {
    await page.close();
  }
  return { failures, notes: [] };
}
