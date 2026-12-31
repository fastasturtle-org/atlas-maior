import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

export default async function access(ctx) {
  const failures = [];
  if (!ctx.mock || process.env.MAIOR_API) return { failures, notes: ["mock only"] };
  const page = await launch({ w: 1280, h: 800, reduced: true, headed: ctx.headed });
  const click = async (selector) => {
    const box = await page.js(`document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect().toJSON()`);
    if (!(box?.width > 0) || !(box.height > 0)) throw new Error("Missing " + selector);
    await page.click(box.x + box.width / 2, box.y + box.height / 2);
  };
  const check = (ok, text) => { if (!ok) failures.push(page.step + " — " + text); };
  const checkErrors = (offline = false) => {
    for (const error of page.takeErrors()) {
      if (offline && error.kind === "netfail" && error.text === "net::ERR_INTERNET_DISCONNECTED") continue;
      failures.push(error.kind + " " + (error.text ?? error.status));
    }
  };
  const shot = (name) => page.shot(join(ctx.out, name + ".png"));
  try {
    page.step = "ordinary map";
    await page.nav(await ctx.scenario("delete-off"));
    check(await page.waitReady(10000), "no map");
    check(!(await page.visible("#scan-access")) && !(await page.visible(".access")), "unexpected startup prompt");
    for (const [w, h, theme] of [[1280, 800, "light"], [390, 844, "dark"]]) {
      await page.viewport(w, h);
      for (const [system, word] of [["windows", "File Explorer"], ["mac", "Finder"], ["linux", "your account"]]) {
        page.step = system + " " + w;
        await page.nav(ctx.with({ theme }, await ctx.scenario("partial-" + system)));
        if (!(await page.waitReady(10000))) throw new Error("No partial map at " + page.step);
        check(!(await page.visible(".access")), "details opened automatically");
        const visible = await page.js(`(() => {
          const b = document.querySelector('#scan-access');
          return !b.hidden && b.offsetWidth > 55 && b.offsetHeight <= 22 && b.scrollWidth <= b.offsetWidth + 2
            && document.documentElement.scrollWidth <= innerWidth && b.getBoundingClientRect().bottom < 65;
        })()`);
        check(visible === true, "clipped access notice");
        const reveal = await page.js("document.querySelector('.place-reveal')?.getAttribute('aria-label')");
        check(system === "linux" ? !(await page.visible(".place-reveal")) : reveal?.includes(word), "file manager mismatch");
        if (system === "windows") {
          check((await page.text("#scan-root bdi")) === "C:\\Studio", "wrong drive or separator");
          check(await page.js("document.querySelector('.locator')?.title === document.querySelector('#scan-root bdi')?.textContent"), "inconsistent Windows paths");
          check((await page.text(".place-reveal .label")) === "Show in File Explorer", "wrong Windows button");
        }
        await shot(system + "-partial-" + w);
        const offline = system === "windows" && w === 1280;
        if (offline) {
          checkErrors();
          await page.send("Network.emulateNetworkConditions", { offline: true, latency: 0, downloadThroughput: 0, uploadThroughput: 0 });
        }
        await click("#scan-access");
        check(await page.visible(".access"), "details did not open");
        const report = await page.text(".access-body");
        if (offline) {
          check(await page.js("navigator.onLine === false"), "the offline test did not take effect");
          await page.send("Network.emulateNetworkConditions", { offline: false, latency: 0, downloadThroughput: -1, uploadThroughput: -1 });
          await sleep(100);
          checkErrors(true);
        }
        check(report?.includes(word) && report.includes("Access denied") && report.includes("Online-only files"), "incomplete guidance");
        check(report?.includes("Full Disk Access") === (system === "mac"), "wrong macOS permission advice");
        check(await page.js("!document.querySelector('.access a') && !location.href.includes('Private')"), "a private path entered a link");
        check(await page.js("document.querySelector('.access-body').scrollWidth <= document.querySelector('.access-body').clientWidth + 1"), "horizontal overflow");
        await shot(system + "-details-" + w);
        await page.key("Escape");
        check(!(await page.visible(".access")) && await page.js("document.activeElement.id === 'scan-access'"), "Escape lost focus");
        await click("#scan-access");
        await click(".access .button.is-solid");
        const clean = await until(() => page.js("document.querySelector('#scan-access').hidden && document.querySelector('#access-root').hidden && !document.querySelector('#rescan').disabled"), { timeout: 8000 });
        check(clean && await page.waitReady(8000), "rescan did not restore the map");
      }
      page.step = "combined root " + w;
      await page.nav(ctx.with({ theme }, await ctx.scenario("partial-root")));
      check(await page.waitReady(8000), "partial root did not load");
      await click("#scan-access");
      check((await page.text(".access-body"))?.includes("532 access denied"), "missing full denial count");
      check(!(await page.visible(".access-help")), "unexpected help text");
      await shot("combined-" + w);
      await click(".access-group:nth-of-type(2) .access-toggle");
      check(await page.visible(".access-add") && await page.text(".access-add bdi") === "/Volumes/Backup", "missing volume action");
      check(await page.js(`document.querySelectorAll(".access-body li button").length === 1 &&
        !document.querySelector(".access-body li a")`), "system mounts must be static");
      await page.key("Escape");
      page.step = "unreadable root " + w;
      await page.nav(ctx.with({ theme }, await ctx.scenario("scan-error")));
      check(await until(() => page.visible(".tb-access"), { timeout: 8000 }), "missing recovery action");
      check(!(await page.visible(".access")), "failure opened a dialog");
      await shot("denied-" + w);
      await click(".tb-access");
      check((await page.text(".access-body"))?.includes("choose another folder"), "missing way to change the root");
      await page.key("Escape");
      await click(".title-block .tb-action:not(.tb-access)");
      check(await page.waitReady(8000), "cannot recover after access denial");
      page.step = "skipped mount " + w;
      await page.nav(ctx.with({ theme }, await ctx.scenario("not-entered")));
      check(await page.waitReady(8000), "map with mounts did not appear");
      await click("#scan-access");
      check((await page.text(".access-body"))?.includes("file systems"), "mount details absent");
      check(await page.text(".access-add span") === "Scan & add", "missing action on the path");
      const hash = await page.js("location.hash");
      await click(".access-add bdi");
      check(!(await page.visible(".access")), "mount selection left the dialog open");
      check(await until(() => page.js(`!document.querySelector("#scan-access").hidden &&
        document.querySelector("#scan-access").title.includes("1 skipped folder")`), { timeout: 8000 }), "skipped count did not drop");
      check(await page.js("location.hash") === hash, "adding a mount navigated away from the original folder");
    }
    await sleep(100);
    checkErrors();
  } finally {
    await page.close();
  }
  return { failures, notes: [] };
}
