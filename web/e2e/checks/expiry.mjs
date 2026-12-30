import { join } from "node:path";
import { CTRL, META, SHIFT, launch, sleep, until } from "../cdp.mjs";

// Keep a real search body in flight, even if its caller cancels the request.
// Count attempts after refusal, including clipboard writes and all POSTs.
function watchSession() {
  const send = window.fetch;
  const run = window.sessionTest = {
    copies: 0, late: 0, oldPath: document.querySelector("#place .place-name").title,
  };
  Object.defineProperty(navigator, "clipboard", { value: { writeText: async () => { run.copies++; } } });
  window.fetch = async (input, options) => {
    const path = new URL(input, location.href).pathname;
    if (!path.startsWith("/api/v1/")) return send(input, options);
    if (run.ended) run.late++;
    if (run.ended || (run.refuse && path.endsWith(run.refuse))) {
      run.ended = true;
      return Response.json({ error: "forbidden" }, { status: 403 });
    }
    if (run.offline && path.endsWith("/status")) throw new TypeError("Failed to fetch");
    const response = await send(input, options);
    if (run.hold && path.endsWith(run.hold)) {
      const body = await response.text();
      response.text = () => new Promise(resolve => {
        run.release = () => resolve(body);
        run.signal = options.signal;
      });
    }
    return response;
  };
}

export default async function expiry(ctx) {
  if (!ctx.mock || process.env.MAIOR_API) return { failures: [], notes: ["mock only"] };
  const page = await launch({ w: 1280, h: 800, reduced: true, headed: ctx.headed });
  const mod = process.platform === "darwin" ? META : CTRL;
  const check = (ok, message) => {
    if (ok !== true) throw new Error(page.step + ": " + message);
  };
  const wait = async (expression, message) => {
    check(await until(() => page.js(expression), { timeout: 5000, every: 60 }), message);
  };
  const open = async (scenario, narrow = false) => {
    page.step = scenario + (narrow ? " narrow" : " desktop");
    await page.viewport(narrow ? 390 : 1280, narrow ? 844 : 800);
    await page.nav(ctx.with({ theme: narrow ? "dark" : "light", debug: "1" }, await ctx.scenario(scenario)));
    check(await page.waitReady(15000), "no ready map");
    await page.js("(" + watchSession.toString() + ")()");
  };
  const find = async (words) => {
    await page.key("k", { modifiers: mod });
    await wait('document.activeElement?.classList.contains("commands-input")', "Find has no focus");
    await page.type(words);
  };
  const focus = "window.dispatchEvent(new Event('focus'))";
  const refuse = "sessionTest.refuse = '/status'; " + focus;
  const verifyClosed = async (label) => {
    await wait('!document.querySelector("#screen")?.hidden && document.activeElement?.id === "screen"', "no access focus");
    check(await page.js(`(() => {
      const screen = document.querySelector("#screen");
      return !screen.inert && screen.contains(document.elementFromPoint(innerWidth / 2, innerHeight / 2)) &&
        screen.scrollWidth <= screen.clientWidth && !sessionStorage.getItem("maior.token") &&
        !location.hash && document.title === "Atlas Maior" &&
        !document.body.outerHTML.includes(sessionTest.oldPath) &&
        !window.maiorRenderer && !window.maiorLive && !document.querySelector("canvas, input, [role=dialog], [role=menu], #list, .match-go, .commands-item, .set-list-row") &&
        document.body.childElementCount === 1;
    })()`), "old data, controls or route left in the page");
    if (label) await page.shot(join(ctx.out, label + ".png"));
    if (await page.js("!!sessionTest.release")) {
      check(await page.js("sessionTest.signal.aborted"), "late request was not aborted");
      await page.js("sessionTest.release()");
    }
    await page.key("Escape");
    await page.key("k", { modifiers: mod });
    for (const key of ["c", "m", "h", "Enter", "2", "Tab"]) await page.key(key);
    await page.key("r", { modifiers: SHIFT });
    await page.js("location.hash = '/old/folder'; " + focus);
    await wait("location.hash === ''", "a stale folder route survived");
    await sleep(250);
    check(await page.js(`!sessionTest.late && !sessionTest.copies &&
      [document.body, document.getElementById("screen")].includes(document.activeElement) &&
      document.body.childElementCount === 1 && !document.getElementById("screen").hidden`),
      "a shortcut or late reply revived a closed session");
  };
  try {
    await open("user-rules");
    await find("Show recognized items");
    await page.key("Enter");
    await wait('!!document.querySelector("#matches-root .match-go") && document.querySelector("#screen").inert',
      "no active catalogue");
    await page.js(refuse);
    await verifyClosed("closed");

    page.step = "fresh startup link in the same tab";
    await page.js('location.hash = "token=fresh-start-after-session-expiry"');
    check(await page.waitReady(12000), "the new map did not load");
    check(await page.js(`!location.hash && sessionStorage.getItem("maior.token") === "fresh-start-after-session-expiry" &&
      document.querySelector("#list").innerText.includes("Fresh map")`), "the new credential or folder is wrong");
    await find("Rescan");
    await page.key("Escape");

    await open("user-rules", true);
    await find("build");
    await wait('!!document.querySelector(".commands-item .commands-detail")', "no search results");
    await page.js("sessionTest.hold = '/search'");
    await page.type("s");
    await wait("!!sessionTest.release", "no pending search body");
    await page.js(refuse);
    await verifyClosed("closed-phone");

    await open("partial-windows");
    await page.js("sessionTest.offline = true; " + focus);
    await wait('document.querySelector("#status-message").innerText.includes("No connection")', "no offline message");
    check(await page.js('!!sessionStorage.getItem("maior.token") && !!document.querySelector("#list li.row")'),
      "offline discarded the old map");
    await page.js("sessionTest.offline = false; " + focus);
    await wait('!document.querySelector("#status-message").innerText.includes("No connection")', "no recovery");
    await page.js('document.getElementById("scan-access").click()');
    check(await page.visible("#access-root"), "missing access report");
    await page.js(refuse);
    await verifyClosed();

    await open("home-windows");
    page.step = "expiration on desktop Home";
    await page.js(`window.dispatchEvent(new CustomEvent("maior:places", {detail:{
      generation:1, places:[], recent:[{name:"Sketches",path:"D:/Sample/Sketches",kind:"folder"}]
    }}))`);
    await page.key("h");
    check(await page.js('document.querySelector("#home-page")?.innerText.includes("Sketches")'), "no desktop history");
    await page.js(refuse);
    await verifyClosed();
    await page.js('window.dispatchEvent(new Event("maior:home"))');
    check(await page.js('!document.body.outerHTML.includes("Sketches") && !document.querySelector("#home-page")'), "home data survived");

    await open("partial-windows");
    const map = await page.rect(".map-surface");
    await page.click(map.x + map.w * 0.47, map.y + map.h * 0.4, { button: "right" });
    await wait('!!document.querySelector("#menu [role=menuitem]")', "no folder menu");
    await page.js(refuse);
    await verifyClosed();

    await open("review-only");
    await page.key("2");
    await wait('document.querySelectorAll(".set-list-row").length === 3 && location.hash === "#;2"', "no review rows");
    await page.js(refuse);
    await verifyClosed();

    await open("ssh-local");
    await find("Open SSH host");
    await page.js("sessionTest.refuse = '/ssh/hosts'");
    await page.key("Enter");
    await verifyClosed();
    return { failures: page.takeErrors().map(e => e.at + ": " + e.text), notes: [] };
  } finally {
    await page.close();
  }
}
