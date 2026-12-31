import { join } from "node:path";
import { CTRL, META, launch, sleep, until } from "../cdp.mjs";

const folder = "/Media/Videos";
const file = folder + "/Northern lights.mov";
const name = ".set-list-kept .set-list-open";
const include = ".set-list-kept .set-list-remove";
const unmark = ".set-list-main .set-list-remove";

async function setup(ctx, excluded = file) {
  const url = await ctx.scenario("first-map");
  const call = async (route, query = {}, method = "GET") => {
    const response = await fetch(ctx.origin + "/api/v1/" + route + "?" + new URLSearchParams(query), {
      headers: { "X-Maior-Token": "first-map" }, method,
    });
    if (!response.ok) throw new Error(route + " failed");
    return response.json();
  };
  const status = await call("status");
  if (!status.review_enabled || status.delete_enabled) throw new Error("Expected a review-only mock");
  const scan = status.scan_id;
  const set = () => call("set");
  const add = async (action, path) => {
    const { id } = await call("resolve", { scan, path });
    const { revision } = await set();
    await call("set/" + action, { scan, id, revision }, "POST");
    return set();
  };
  const full = await add("add", folder);
  const kept = await add("keep", excluded);
  return { url, set, full, kept };
}

async function nested(ctx, page, w, h, check) {
  const clips = folder + "/Clips";
  const clip = clips + "/Clip 014.mov";
  const { url, set, full, kept } = await setup(ctx, clips);
  const wait = (exp) => until(() => page.js(exp), { timeout: 5000, every: 60 });
  const press = async (selector) => {
    const box = await page.rect(selector);
    if (!box?.w || !box.h) throw new Error(page.step + ": missing " + selector);
    await page.click(box.x + box.w / 2, box.y + box.h / 2);
  };
  page.step = "item inside an excluded folder " + w;
  await page.viewport(w, h);
  await page.nav(ctx.with({ theme: w === 390 ? "dark" : "light" }, url));
  if (!(await page.waitReady(8000))) throw new Error("Missing sample map");
  await page.js(`(() => {
    const send = window.fetch;
    window.reviewEdits = [];
    window.fetch = (url, options) => {
      if (options?.method === "POST") window.reviewEdits.push(new URL(url, location.href).pathname);
      return send(url, options);
    };
  })()`);
  await page.key("k", { modifiers: process.platform === "darwin" ? META : CTRL });
  await page.type("Clip 014");
  if (!(await wait(`document.querySelector('.found-main')?.title === ${JSON.stringify(clip)}`))) {
    throw new Error("Missing clip in Find");
  }
  await page.key("Enter", { text: "\r" });
  const selected = (path) => wait(`document.querySelector('.place.is-selected .place-name')?.title === ${JSON.stringify(path)}`);
  if (!(await selected(clip))) throw new Error("Could not select the clip");
  await page.key("m");
  const line = w === 390 ? "#sheet-status" : "#status-message";
  const action = line + " .notice-action";
  check(await wait(`document.querySelector('${action}')?.textContent === "Show folder"`), "missing Show folder");
  const clear = await page.js(`(() => {
    const line = document.querySelector("${line}"), text = line.querySelector(".notice-text");
    const button = line.querySelector(".notice-action");
    return text.textContent.includes("Whole folder excluded") && text.textContent.includes("Clips")
      && text.scrollWidth <= text.clientWidth + 1 && button.offsetWidth > 0 && button.scrollWidth <= button.clientWidth + 1;
  })()`);
  check(clear, "the notice did not show the full scope and action");
  await page.shot(join(ctx.out, "nested-" + w + ".png"));
  await press(action);
  if (!(await selected(clips))) throw new Error("Show folder did not select Clips");
  await sleep(350);
  const toggle = ".place .set-toggle";
  const scoped = await page.js(`(() => {
    const b = document.querySelector("${toggle}"), name = b.querySelector(".label");
    return name.textContent === "Include folder" && name.offsetWidth > 0 && b.scrollWidth <= b.clientWidth + 1 &&
      b.title.includes("entire Clips folder") && b.getBoundingClientRect().bottom <= innerHeight;
  })()`);
  check(scoped, "the separate Include folder control was clipped or unclear");
  await page.shot(join(ctx.out, "folder-" + w + ".png"));
  await page.send("Input.dispatchKeyEvent", { type: "rawKeyDown", key: "m", code: "KeyM", autoRepeat: true });
  await page.send("Input.dispatchKeyEvent", { type: "keyUp", key: "m", code: "KeyM" });
  const unchanged = await set();
  check(unchanged.revision === kept.revision && unchanged.files === 4 && unchanged.allocated === kept.allocated &&
    unchanged.members[0]?.kept[0]?.path === clips && await page.js("window.reviewEdits.length === 0"),
    "selecting the folder edited the list");
  await press(toggle);
  check(await wait(`document.querySelector('${action}')?.textContent === "Undo"`), "missing Undo");
  const included = await set();
  check(included.files === full.files && included.allocated === full.allocated && included.kept === 0 &&
    await page.js("window.reviewEdits.length === 1 && window.reviewEdits[0] === '/api/v1/set/unkeep'"),
    "Include folder did not make exactly one explicit edit");
  await press(action);
  check(await until(async () => {
    const restored = await set();
    return restored.files === kept.files && restored.allocated === kept.allocated && restored.members[0]?.kept[0]?.path === clips;
  }, { timeout: 2500 }), "Undo did not restore the folder exclusion");
  for (const error of page.takeErrors()) check(false, error.text ?? error.status);
}

async function tabTo(page, selector) {
  for (let turn = 0; turn < 30; turn++) {
    await page.key("Tab");
    if (await page.js(`document.activeElement?.matches(${JSON.stringify(selector)})`)) return true;
  }
  return false;
}

function controls() {
  const bounds = (e) => {
    const b = e.getBoundingClientRect();
    return [b.left, b.top, b.width, b.height];
  };
  const rows = [...document.querySelectorAll(".set-list-main, .set-list-kept")];
  const positions = rows.flatMap((row) => [bounds(row.querySelector(".set-list-name")), bounds(row.querySelector(".set-list-size"))]);
  const fit = rows.every((row) => {
    const button = row.querySelector(".set-list-remove");
    const box = button.parentElement;
    return button.offsetWidth > 0 && button.scrollWidth <= button.clientWidth + 1 && box.scrollWidth <= box.clientWidth + 1;
  });
  const file = document.querySelector(".set-list-kept .set-list-name");
  return { fit, extension: file.textContent.endsWith(".mov") && file.scrollWidth <= file.clientWidth + 1,
    positions: JSON.stringify(positions) };
}

export default async function exclusions(ctx) {
  if (!ctx.mock || process.env.MAIOR_API) return { failures: [], notes: ["mock only"] };
  const failures = [];
  const page = await launch({ w: 1280, h: 800, reduced: true, headed: ctx.headed });
  const check = (ok, text) => { if (!ok) failures.push(page.step + ": " + text); };
  const wait = (exp) => until(() => page.js(exp), { timeout: 3500, every: 60 });
  // Keep the machine's clipboard untouched, even when running this check interactively.
  await page.send("Page.addScriptToEvaluateOnNewDocument", { source: `
    Object.defineProperty(navigator, "clipboard", {value: {writeText: async path => { window.copiedPath = path; }}});
  ` });
  try {
    for (const [w, h, touch] of [[1280, 800, false], [1366, 768, false], [900, 640, false], [390, 844, false], [390, 844, true]]) {
      const mode = w + (touch ? "-touch" : "");
      page.step = "excluded item " + mode;
      const { url, set, full, kept } = await setup(ctx);
      await page.viewport(w, h, 1, touch);
      await page.nav(ctx.with({ theme: w === 390 ? "dark" : "light" }, url));
      if (!(await page.waitReady(8000))) throw new Error("Missing sample map");
      const at = async (selector, action) => {
        const box = await page.rect(selector);
        if (!box?.w || !box.h) throw new Error(page.step + ": missing " + selector);
        await action(box.x + box.w / 2, box.y + box.h / 2);
      };
      const activate = (selector) => at(selector, touch ? page.tap : page.click);
      const review = async () => {
        await activate("#review-marks");
        if (!(await until(() => page.visible(name), { timeout: 4000 }))) throw new Error("Missing exclusion");
        await sleep(420);
      };
      await review();
      const before = await page.js(`(${controls})()`);
      check(before.fit, "action does not fit its column");
      if (!touch) await at(name, page.move);
      await sleep(140);
      const after = await page.js(`(${controls})()`);
      check(after.fit && before.positions === after.positions, "hover moved a label or clipped a button");
      check(before.extension && after.extension, "the excluded filename lost its extension");
      check(await page.text(include) === "Include", "unclear exclusion action");
      await page.shot(join(ctx.out, "review-" + mode + ".png"));
      await activate(name);
      const exact = await wait(`document.getElementById("app").dataset.sheet === "disk" &&
        document.querySelector(".place.is-selected .place-name")?.title === ${JSON.stringify(file)}`);
      check(exact, "excluded name did not select its own file");
      await page.key("c");
      check(await wait(`window.copiedPath === ${JSON.stringify(file)}`), "wrong copied path");
      check((await set()).revision === kept.revision, "navigation changed marks");
      await page.shot(join(ctx.out, "selected-" + mode + ".png"));
      await review();
      if (touch) {
        await activate(include);
      } else {
        await page.move(1, 1);
        check(await tabTo(page, unmark), "Tab cannot reach the member's Unmark");
        check(await page.js("getComputedStyle(document.activeElement).opacity === '1'"), "focused Unmark is invisible");
        check(await tabTo(page, name), "Tab cannot reach the excluded name");
        if (w === 1280) {
          await page.js("window.focusedExclusion = document.activeElement");
          const map = await page.rect(".map-surface");
          const x = map.x + map.w / 2, y = map.y + map.h / 2;
          await page.move(x, y);
          await page.mouse("mouseWheel", x, y, { deltaX: 0, deltaY: -300, modifiers: CTRL });
          check(await wait("document.getElementById('reset-zoom').textContent.includes('200%')"), "the map did not zoom");
          await at(name, page.move);
          check(await wait("document.activeElement === window.focusedExclusion && document.activeElement.matches(':hover')"),
            "zoom replaced the focused exclusion or lost its pointer target");
        }
        await page.js("window.copiedPath = null");
        await page.key("c");
        check(await wait(`window.copiedPath === ${JSON.stringify(file)}`), "focused name copied a different item");
        await page.key("Enter", { text: "\r" });
        check(await wait(`document.getElementById("app").dataset.sheet === "disk" &&
          document.querySelector(".place.is-selected .place-name")?.title === ${JSON.stringify(file)}`), "Enter chose a different item");
        check((await set()).revision === kept.revision, "Enter edited the review");
        await review();
        check(await tabTo(page, include), "Tab cannot reach Include");
        await page.key("Enter", { text: "\r" });
      }
      check(await wait("!document.querySelector('.set-list-kept')"), "Include did not finish");
      const next = await set();
      check(next.files === full.files && next.allocated === full.allocated && next.kept === 0 && next.places === 1,
        "Include changed the wrong item or totals");
      await activate(".set-list-undo");
      check(await wait("!!document.querySelector('.set-list-kept')"), "Undo failed");
      const restored = await set();
      check(restored.files === kept.files && restored.allocated === kept.allocated &&
        restored.members[0]?.kept[0]?.path === file, "Undo lost the excluded file");
      if (!touch) await at(".set-list-main .set-list-open", page.move);
      await activate(unmark);
      check(await wait("!document.querySelector('.set-list-row')"), "Unmark did not finish");
      check((await set()).places === 0 && await page.js("document.getElementById('app').dataset.sheet === 'set'"),
        "Unmark navigated away or left a member behind");
      for (const error of page.takeErrors()) failures.push(page.step + ": " + (error.text ?? error.status));
    }
    for (const [w, h] of [[1280, 800], [1366, 768], [900, 640], [390, 844]]) await nested(ctx, page, w, h, check);
  } finally {
    await page.close();
  }
  return { failures };
}
