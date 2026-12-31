// An isolated desktop snapshot on the mock page. Actual native handovers are
// tested separately in the platform shells. No real paths or keys are used.
import { join } from "node:path";
import { CTRL, launch, sleep, until } from "../cdp.mjs";

const locations = {
  places: [
    { name: "Home", path: "C:\\Users\\Atlas", kind: "home" },
    { name: "System disk", path: "C:\\", kind: "drive" },
    { name: "Studio", path: "E:\\", kind: "drive" },
    { name: "Archive", path: "F:\\", kind: "drive" },
  ],
  recent: [
    { name: "Prints", path: "C:\\Users\\Atlas\\Studio\\Prints", kind: "folder" },
    { name: "North Coast", path: "E:\\North Coast", kind: "folder" },
    { name: "Gallery", path: "C:\\Users\\Atlas\\Studio\\Illustrations\\Gallery", kind: "folder" },
    { name: "Coastlines", path: "E:\\Work\\Coastlines", kind: "folder" },
    { name: "References", path: "F:\\Notebook\\References", kind: "folder" },
  ],
};

export default async function home(ctx) {
  if (!ctx.mock) return { failures: [], notes: ["needs the mock server: skipped"] };
  const failures = [], notes = [];
  const p = await launch({ w: 1280, h: 800, headed: ctx.headed });
  const click = async (selector) => {
    const r = await p.rect(selector);
    if (!r?.w || !r?.h) throw Error("not visible: " + selector);
    await p.click(r.x + r.w / 2, r.y + r.h / 2);
  };
  const check = async (expr, failure) => {
    const value = await p.js(expr);
    if (value !== true) failures.push(p.step + " — " + failure + " " + JSON.stringify(value));
  };
  const wait = (exp) => until(() => p.js(exp), { timeout: 5000, every: 60 });
  const dispatch = (name) => p.js("window.dispatchEvent(new Event('maior:" + name + "'))");
  const places = (generation, extra = {}) => p.js("window.dispatchEvent(new CustomEvent('maior:places',{detail:" +
    JSON.stringify({ ...locations, generation, ...extra }) + "}))");
  const homeTab = ".rail-home";
  const open = "document.getElementById('app').dataset.homeOpen === 'true'";
  const safe = "document.getElementById('app').dataset.switchSafe === 'true'";
  const layout = async (name) => {
    await p.move(1, 1);
    await p.styled();
    await sleep(220);
    await check("document.getElementById('home-page').scrollWidth <= document.getElementById('home-page').clientWidth", "horizontal overflow at " + name);
    await check("document.querySelectorAll('#rail [aria-current=page]').length === 1", "active tab at " + name);
    await p.shot(join(ctx.out, name + ".png"));
  };
  try {
    // Let the mock fail before the candidate's first poll. A running scan
    // is already usable, so observing it first would miss the failure.
    for (const [scenario, state] of [["scan-error", "failed"], ["scan-stopped", "cancelled"]]) {
      p.step = "first poll already " + state;
      const url = await ctx.scenario(scenario);
      if (!(await until(async () => {
        const reply = await fetch(ctx.origin + "/api/v1/status", { headers: { "X-Maior-Token": scenario } });
        return (await reply.json()).state === state;
      }, { timeout: 5000 }))) throw Error("the mock did not reach " + state);
      await p.nav(url);
      if (!(await wait("document.getElementById('app')?.dataset.homeState === 'failed'")))
        failures.push("terminal scan looked pending: " + state);
      await check("!!document.querySelector('#title-block:not([hidden]) .tb-action:not([hidden])')",
        "first window must still offer recovery");
    }
    p.step = "open Home during the first scan";
    await p.nav(ctx.with({ theme: "light" }, await ctx.scenario("first-scan-short")));
    if (!(await wait("document.getElementById('app')?.dataset.homeState === 'ready'"))) throw Error("helper unavailable");
    await click(homeTab);
    await check(open, "Home did not open during the scan");
    await check("!document.querySelector('#home-page a') && document.querySelector('#body').inert", "browser actions must stay in the served tree");
    if (!(await p.waitReady())) throw Error("background scan did not finish");
    await check(open, "finishing the scan took over Home");
    await check("!document.querySelector('.rail-tab[data-sheet=set]').hidden", "To delete unavailable when scan finished");
    await layout("browser");
    await p.key("Escape");
    await check("!(" + open + ") && !document.getElementById('body').inert", "Escape must return to the same map");
    await p.key("h");
    const oldHash = await p.js("location.hash");
    await click(".home-folders .home-action");
    if (!(await wait("location.hash !== " + JSON.stringify(oldHash)))) failures.push("navigation within the served scan");
    await check("!(" + open + ")", "opening a browser folder must show Disk");

    p.step = "open Home over a selection with zoom";
    await p.nav(ctx.with({ theme: "light" }, await ctx.scenario("home-windows")));
    if (!(await p.waitReady())) throw Error("missing the map");
    await click("#list li.row[data-id]");
    await sleep(250);
    const map = await p.rect(".map-surface");
    await p.mouse("mouseWheel", map.x + map.w / 2, map.y + map.h / 2, { deltaX: 0, deltaY: -300, modifiers: CTRL });
    if (!(await wait("document.getElementById('reset-zoom').textContent.includes('200%')"))) throw Error("missing zoom");
    const remember = `JSON.stringify([location.hash, performance.timeOrigin, document.querySelector('.place-name').textContent,
      document.getElementById('reset-zoom').textContent, document.querySelector('.map-surface canvas').width,
      document.querySelector('#review-marks').hidden, document.querySelector('#review-marks').textContent])`;
    const before = await p.js(remember);
    await places(1);
    await click(homeTab);
    await check(open + " && " + safe, "missing switch permission");
    await check("document.activeElement?.dataset.placeAction === 'browse'", "keyboard focus missing on Open Folder");
    await check("document.querySelector('[data-place-action=browse]').getAttribute('href') === '/.maior/places/1/browse'", "folder link");
    await check("document.querySelectorAll('#home-page [data-place-action]').length === 11", "wrong number of native actions");
    await layout("day");
    await click(".home-hosts button");
    await check("!(" + safe + ") && !document.querySelector('#host-root').hidden", "SSH dialog must lock switching");
    await p.key("Escape");
    await check(open + " && " + safe, "first Escape closes only SSH");
    await check("!!document.activeElement?.closest('.home-hosts')", "focus did not return to SSH on Home");
    await p.key("m");
    await p.key("ArrowUp");
    await p.key("Backspace", { modifiers: CTRL });
    await p.key("t");
    await check("document.documentElement.dataset.scheme === 'dark'", "T failed");
    await layout("night");
    await p.key("t");
    await check("document.documentElement.dataset.scheme === 'light'", "second T failed");
    await click("#home-current");
    if ((await p.js(remember)) !== before) failures.push("return changed the selected folder, zoom, route or map");
    await dispatch("resume");
    if ((await p.js(remember)) !== before) failures.push("a local focus request reloaded or reset the map");
    await p.key("2", { code: "Digit2" });
    await p.key("h");
    await check(open, "H did not open Home from To delete");
    await p.key("Escape");
    await check("document.querySelector('.rail-tab[aria-current=page]').dataset.sheet === 'set'", "lost the active To delete tab");

    p.step = "native requests and cancellations";
    await dispatch("home");
    const activeFolder = "document.activeElement?.title === " + JSON.stringify(locations.recent[1].path);
    await p.js(`document.querySelector('[data-place-action="recent/1"]').focus()`);
    await places(2, { busy: true });
    await p.key("Escape");
    await places(1);
    await check(open + " && " + safe + " && document.querySelector('#home-current').disabled", "stale snapshot unlocked handover");
    await places(3, { error: "open", recent: [...locations.recent].reverse() });
    await check("document.querySelector('.home-message').textContent.includes('current scan')", "open error missing");
    await check(activeFolder, "a failed open focused a different recent folder after reordering");
    await places(4);
    await check(activeFolder, "a history refresh lost the focused folder");
    await places(5, { recent: [] });
    await check("document.activeElement?.id === 'home-current'", "missing folder must fall back to the current map");
    await dispatch("resume");
    await check("document.querySelector('.rail-tab[aria-current=page]').dataset.sheet === 'disk'", "native resume did not return to Disk");
    await dispatch("home");
    await places(6);
    await p.viewport(800, 600);
    await layout("compact");
    await p.viewport(390, 844, 1, true);
    await layout("phone");
    await click("#home-current");
    await click("#sheet-switch [data-sheet=home]");
    await check(open, "phone Home unavailable");
    await p.viewport(720, 480);
    await p.js(`document.querySelector('[data-place-action="recent/4"]').focus()`);
    await places(7, { busy: true });
    await places(8, { error: "open" });
    await check(`['.home-message', '[data-place-action="recent/4"]'].every(selector => {
      const r = document.querySelector(selector).getBoundingClientRect();
      return r.top >= 0 && r.bottom <= innerHeight;
    })`, "the failed folder or its error scrolled out of view");
    await p.viewport(320, 640, 1, true);
    await places(9, { recent: [] });
    await layout("narrow");
    await check("!document.querySelector('.home-clear') && !!document.querySelector('.home-empty')", "empty recents");
    await places(10, { recent: [{ name: "<img src=x>", kind: "folder", path: "C:/Studio/<img src=x>" }] });
    await check("!document.querySelector('.home-page img') && document.querySelector('.home-recent').textContent.includes('<img src=x>')",
      "folder names must remain inert text");
    p.step = "native local choice while viewing an SSH map";
    await p.viewport(1280, 800);
    const ssh = await ctx.scenario("ssh-connect-fast");
    const local = async (path) => (await fetch(ctx.origin + "/api/v1/" + path, { headers: { "X-Maior-Token": "ssh-connect-fast" } })).json();
    const host = (await local("sources")).sources.find((s) => s.kind === "ssh");
    const scan = await local("status");
    for (const viaHome of [false, true]) {
      p.step = viaHome ? "choose the local root on Home" : "CLI focus while viewing an SSH map";
      await p.nav(ssh + "#@" + host.id + "/");
      if (!(await p.waitReady(15000))) throw Error("missing the generated remote map");
      await places(1);
      if (viaHome) {
        await dispatch("home");
        await click("#home-current");
        await check("location.hash.startsWith('#@')", "return to the current map changed the SSH session");
        await dispatch("home");
      } else {
        await click("#commands");
        await dispatch("resume");
        await check("!document.querySelector('#commands-root').hidden && location.hash.startsWith('#@')", "focus interrupted Find");
        await p.key("Escape");
      }
      const source = viaHome ? "home" : "map";
      await p.shot(join(ctx.out, `remote-${source}.png`));
      await dispatch("resume");
      if (!(await wait("location.hash === '' && document.querySelector('#path-host')?.hidden")) || !(await p.waitReady(15000))) {
        failures.push(`${p.step}: did not return to this computer`);
        continue;
      }
      const now = await local("status");
      if (now.state !== "ready" || now.scan_id !== scan.scan_id) failures.push(`${p.step}: restarted the scan`);
      await p.shot(join(ctx.out, `resumed-from-${source}.png`));
    }
    const errors = p.takeErrors();
    if (errors.length) failures.push("page errors " + JSON.stringify(errors));
    notes.push("One live map, native snapshots, cancellation, both themes, phone and keyboard");
  } finally {
    await p.close();
  }
  return { failures, notes };
}
