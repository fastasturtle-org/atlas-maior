import { CTRL, META, launch, sleep, until } from "../cdp.mjs";

// Keep a real node reply pending while the next pointer or keyboard action runs.
function holdFirstItem() {
  const renderer = window.maiorRenderer;
  const layout = renderer.layout;
  const box = renderer.element.getBoundingClientRect();
  const files = [];
  let group;
  for (let slot = 1; slot < layout.count; slot++) {
    const id = layout.id[slot];
    if (layout.w[slot] < 4 || layout.h[slot] < 4 || layout.kind[slot] === 1) continue;
    const x = layout.x[slot] + layout.w[slot] / 2;
    const y = layout.y[slot] + layout.h[slot] / 2;
    if (renderer.nameAt(x, y) > 0) continue;
    const point = { id, slot, x: x + box.x, y: y + box.y, area: layout.w[slot] * layout.h[slot] };
    if (id < 0) group ??= point;
    else if (layout.kind[slot] === 0) files.push(point);
  }
  files.sort((a, b) => b.area - a.area);
  const [first, second] = files;
  const send = window.fetch;
  const held = new Promise((resolve) => {
    window.releaseMenu = () => { window.fetch = send; resolve(); };
  });
  window.fetch = async (url, options) => {
    const address = new URL(url, location.href);
    const response = await send(url, options);
    if (address.pathname === "/api/v1/node" && address.searchParams.get("id") === String(first.id)) {
      window.menuHeld = true;
      await held;
    }
    return response;
  };
  return { first, second, group };
}

export default async function lateMenu(ctx) {
  if (!ctx.mock) return { failures: [], notes: ["mock only"] };
  const page = await launch({ w: 1280, h: 800, reduced: true, headed: ctx.headed });
  const failures = [];
  const wait = (exp) => until(() => page.js(exp), { timeout: 3500, every: 50 });
  const click = (item, button = "left") => page.click(item.x, item.y, { button });
  const check = (ok, text) => { if (!ok) failures.push(page.step + ": " + text); };
  try {
    for (const action of ["select", "escape", "find", "second", "group"]) {
      page.step = "pending menu / " + action;
      await page.nav(ctx.with({ debug: "1" }, await ctx.scenario("named-places-dense")));
      if (!(await page.waitReady(10000))) throw new Error("Missing test map");
      const { first, second, group } = await page.js(`(${holdFirstItem})()`);
      if (!first || !second || !group) throw new Error("Missing file or small-items cell");
      if (action === "escape") {
        await click(second);
        check(await wait(`window.maiorRenderer.marks.selected === ${second.slot}`), "no prior selection");
      }
      await click(first, "right");
      if (!(await wait("window.menuHeld"))) throw new Error("The requested menu did not wait for details");
      if (action === "select") await click(second);
      if (action === "escape") await page.key("Escape");
      if (action === "find") {
        await page.key("k", { modifiers: process.platform === "darwin" ? META : CTRL });
        await page.type("build");
      }
      if (action === "second") await click(second, "right");
      if (action === "group") await click(group, "right");
      await page.js("window.releaseMenu()");
      await sleep(250);
      if (action === "second") {
        check(await wait(`document.querySelector('#menu .chain-row.is-item')?.dataset.id === '${second.id}'`), "wrong item");
      } else if (action === "group") {
        check(await page.visible("#menu .menu-group-title"), "the group lost its menu");
      } else {
        check(!(await page.visible("#menu")), "the old menu opened");
        if (action === "find") {
          check(await page.js("document.activeElement?.classList.contains('commands-input') && document.activeElement.value === 'build'"), "Find lost its query or focus");
        } else {
          check(await page.js(`window.maiorRenderer.marks.selected === ${second.slot}`), "selection changed");
        }
      }
      for (const error of page.takeErrors()) failures.push(page.step + ": " + (error.text ?? error.kind));
    }
  } finally {
    await page.close();
  }
  return { failures };
}
