import { join } from "node:path";
import { CTRL, META, launch, until } from "../cdp.mjs";

async function openMatches(page) {
  await page.key("k", { modifiers: process.platform === "darwin" ? META : CTRL });
  if (!(await until(() => page.visible(".commands-input"), { timeout: 3000 }))) return false;
  await page.type("Show recognized items");
  if (!(await until(() => page.js('document.querySelector(".commands-item")?.innerText.includes("Show recognized items")'), { timeout: 3000 }))) return false;
  await page.key("Enter");
  return until(() => page.visible("#matches-root .match-go"), { timeout: 5000 });
}

async function checkNextPage(page, check) {
  page.step = "continue with the first additional match";
  const first = await until(() => page.js(`(() => {
    const more = document.querySelector('#matches-root .match-more:enabled:not([aria-disabled="true"])');
    if (!more) return null;
    const section = more.closest('.match-group');
    const rows = section.querySelectorAll('.match-go');
    more.focus();
    return { key: rows[0].dataset.key, count: rows.length, focused: document.activeElement === more };
  })()`), { timeout: 4000 });
  check(first?.focused && first.count === 100, "missing a focusable Show more after 100 matches");
  if (!first?.focused) return;
  // A native button needs the Enter character as well as keydown and keyup.
  await page.key("Enter", { text: "\r" });
  const next = await until(() => page.js(`(() => {
    const first = document.querySelector('#matches-root [data-key="${first.key}"]');
    const rows = first?.closest('.match-group').querySelectorAll('.match-go');
    return rows?.[${first.count}]?.dataset.key;
  })()`), { timeout: 4000 });
  check(next, "Show more did not append rows");
  check(next && await until(() => page.js(`document.activeElement?.dataset.key === ${JSON.stringify(next)}`), { timeout: 1200 }),
    "Show more did not focus the first newly loaded match");
}

async function checkFromReview(page, check, rootPath) {
  page.step = "open a direct child of the current folder from To delete";
  await page.key("2");
  const onReview = await until(() => page.js("document.querySelector('#app').dataset.sheet === 'set'"), { timeout: 3000 });
  check(onReview, "could not open To delete");
  if (!onReview) return;
  if (await openMatches(page)) {
    const target = await until(() => page.js(`(() => {
      const child = [...document.querySelectorAll('#matches-root .match-go')].find(
        row => row.title.slice(0, row.title.lastIndexOf('/')) === ${JSON.stringify(rootPath)});
      if (!child) return null;
      child.focus();
      return child.title;
    })()`), { timeout: 3000 });
    check(target, "no recognized direct child on the review sheet");
    if (target) {
      await page.key("Enter", { text: "\r" });
      const showed = await until(() => page.js(`document.getElementById('matches-root').hidden &&
        document.querySelector('#app').dataset.sheet === 'disk' &&
        document.querySelector('#place .place-name')?.title === ${JSON.stringify(target)}`), { timeout: 3000 });
      check(showed, "a direct match opened from To delete did not appear selected on Disk");
    }
  } else check(false, "could not inspect recognized items from To delete");
  await page.key("Escape");
  await page.key("1");
}

// Hold the next rules reply while browser navigation changes the folder.
// The old rows must already be inert before the new catalogue arrives.
async function checkFolderChange(page, check, rootPath) {
  page.step = "navigate while recognized items are open";
  const folder = await until(() => page.js(`(() => {
    const root = ${JSON.stringify(rootPath)} + '/';
    const paths = [...document.querySelectorAll('#matches-root .match-go')].map(row => row.title);
    const nested = paths.find(p => p.startsWith(root) && p.slice(root.length).includes('/'));
    if (!nested) return null;
    const folder = nested.slice(0, nested.indexOf('/', root.length));
    return paths.some(p => !p.startsWith(folder + '/')) ? folder : null;
  })()`), { timeout: 4000 });
  check(folder, "missing a nested match and a sibling for the navigation check");
  if (!folder) return;
  await page.js(`(() => {
    const send = window.fetch;
    let release;
    const gate = new Promise(resolve => { release = resolve; });
    window.releaseRules = () => { window.fetch = send; release(); };
    window.fetch = async (url, options) => {
      const response = await send(url, options);
      if (new URL(url, location.href).pathname === '/api/v1/rules') {
        window.rulesHeld = true;
        await gate;
      }
      return response;
    };
    location.hash = ${JSON.stringify(folder)};
  })()`);
  const scope = JSON.stringify(folder);
  try {
    const moved = await until(() => page.js(`window.rulesHeld &&
      document.querySelector('#place .place-name')?.title === ${scope}`), { timeout: 4000 });
    check(moved, "the folder did not change while the new rules reply was delayed");
    check(await page.js(`![...document.querySelectorAll('#matches-root .match-go:enabled')].some(row =>
      !row.closest('[hidden], [inert]') && row.title !== ${scope} && !row.title.startsWith(${scope} + '/'))`),
      "matches outside the new folder were still actionable while loading");
  } finally {
    await page.js("window.releaseRules()");
  }
  if (!(await page.visible("#matches-root"))) check(await openMatches(page), "could not reopen matches in the new folder");
  check(await until(() => page.js(`document.querySelector('#matches-root .match-scope')?.textContent === ${scope} &&
    document.querySelector('#matches-root .match-go') !== null &&
    [...document.querySelectorAll('#matches-root .match-go')].every(row =>
      row.title === ${scope} || row.title.startsWith(${scope} + '/'))`), { timeout: 4000 }),
    "the refreshed list contains items from a different folder");
}

export default async function matches(ctx) {
  if (!ctx.mock) return { failures: [], notes: ["mock only"] };
  const failures = [];
  const notes = [];
  const page = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    for (const [scenario, w, h, theme] of [
      ["delete-off", 1280, 800, "light"],
      ["review-only", 390, 844, "dark"],
      ["user-rules", 1280, 800, "dark"],
    ]) {
      const address = await ctx.scenario(scenario);
      const token = new URL(address).searchParams.get("token");
      const get = async (path) => {
        const response = await fetch(`${ctx.origin}/api/v1/${path}`, { headers: { "X-Maior-Token": token } });
        if (!response.ok) throw new Error(`${path} returned ${response.status}`);
        return response.json();
      };
      const check = (condition, message) => {
        if (!condition) failures.push(`${scenario}: ${message}`);
      };
      page.step = `${scenario} at ${w}px`;
      await page.viewport(w, h);
      await page.nav(ctx.with({ theme }, address));
      if (!(await page.waitReady())) return { failures: [`${scenario}: no map`], notes };
      const before = await get("status");
      const marks = before.review_enabled ? await get("set") : null;
      if (scenario === "user-rules") await checkFromReview(page, check, before.root_path);
      if (!(await openMatches(page))) {
        failures.push(`${scenario}: no recognized items`);
        continue;
      }
      const root = "#matches-root";
      const manage = `${root} .review-actions button[aria-pressed]`;
      const rule = "developer-tools/build";
      const toggle = `${root} input[data-key="rule-${rule}"]`;
      const click = (selector) => page.js(`document.querySelector(${JSON.stringify(selector)})?.click()`);
      const scope = await page.js(`(() => {
        const path = document.querySelector(".match-scope");
        return { text: path.textContent, height: path.clientHeight, line: path.scrollHeight };
      })()`);
      check(scope.text === before.root_path && scope.height >= scope.line && scope.height > 0,
        `folder path is missing or clipped (${scope.height}/${scope.line} px)`);
      check(await page.js(`[...document.querySelectorAll(".match-go")].every(row =>
        row.title && row.querySelector(".match-reason")?.title && row.querySelector(".match-size")?.textContent)`),
        "a match lost its path, description or size");
      await page.shot(join(ctx.out, `${scenario}-matches.png`));
      if (scenario === "delete-off") await checkNextPage(page, check);
      await click(manage);
      if (!(await page.visible(toggle))) {
        failures.push(`${scenario}: rule toggle missing`);
        continue;
      }
      for (const off of [true, false]) {
        const keyboard = scenario === "delete-off";
        if (keyboard) {
          page.step = "toggle a rule with the keyboard";
          await page.js(`document.querySelector(${JSON.stringify(toggle)})?.focus()`);
          await page.key(" ");
        } else await click(toggle);
        const changed = await until(async () => {
          const catalog = await get("rules/groups");
          const row = catalog.groups.flatMap((group) => group.rules).find((item) => item.id === rule);
          return row?.off === off && (row.places > 0) === !off &&
            await page.js(`document.querySelector(${JSON.stringify(toggle)})?.matches(":enabled:not([aria-disabled=true])${off ? ":not(:checked)" : ":checked"}")`);
        }, { timeout: 5000 });
        check(changed, "the rule toggle and group results disagree");
        if (keyboard) check(await until(() => page.js(`document.activeElement?.matches(${JSON.stringify(toggle)})`), { timeout: 1200 }),
          `switching the rule ${off ? "off" : "on"} lost keyboard focus`);
      }
      await click(manage);
      if (scenario === "delete-off") await checkFolderChange(page, check, before.root_path);
      const target = await until(() => page.js(`(() => {
        const item = document.querySelector(".match-go");
        if (!item) return null;
        const target = item.title;
        item.click();
        return target;
      })()`), { timeout: 5000 });
      const selected = target && await until(() => page.js(`
        document.querySelector("#matches-root").hidden &&
        document.querySelector("#place .place-name")?.title === ${JSON.stringify(target)}
      `), { timeout: 5000 });
      check(selected, "opening a match did not select the same item on the map");
      const after = await get("status");
      check(after.scan_id === before.scan_id, "a rule change started a scan");
      check(JSON.stringify(after.set) === JSON.stringify(before.set), "the review revision changed");
      if (marks) check(JSON.stringify((await get("set")).members) === JSON.stringify(marks.members), "the marks or exclusions changed");
      for (const error of page.takeErrors()) failures.push(`${scenario}: ${error.kind} ${error.text ?? error.status}`);
      notes.push(`${scenario}: toggle and navigation checked at ${w}px`);
    }
  } finally {
    await page.close();
  }
  return { failures, notes };
}
