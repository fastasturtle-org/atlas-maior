// Shortcuts in other keyboard layouts: the key L of the Russian layout (`д` on KeyL) switches the names,
// Mod and its key K (`л` on KeyK) opens Find, `д` typed in Find goes into the field and switches nothing,
// and the Dvorak `n` on KeyL does nothing.
import { CTRL, META, launch, sleep } from "../cdp.mjs";

const MOD = process.platform === "darwin" ? META : CTRL;
const STATE = `(() => ({
  names: document.querySelector('.names-toggle')?.getAttribute('aria-pressed') ?? null,
  find: !document.getElementById('commands-root').hidden,
  field: document.querySelector('#commands-root input')?.value ?? null,
}))()`;

export default async function keys(ctx) {
  const failures = [];
  const notes = [];
  const p = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    p.step = "waiting for the map";
    await p.nav(ctx.url);
    if (!(await p.waitReady())) return { failures: ["the map did not appear"], notes };
    await sleep(800);
    const start = await p.js(STATE);
    if (start.names === null) return { failures: ["no names switch in the legend band"], notes };

    p.step = "Russian L";
    await p.key("д", { code: "KeyL" });
    await sleep(400);
    let st = await p.js(STATE);
    if (st.names === start.names) failures.push(`д on KeyL did not switch the names (aria-pressed stays ${st.names})`);
    await p.key("д", { code: "KeyL" });
    await sleep(400);
    st = await p.js(STATE);
    if (st.names !== start.names) failures.push(`a second д on KeyL did not switch the names back (${st.names})`);

    p.step = "Dvorak n on KeyL";
    await p.key("n", { code: "KeyL" });
    await sleep(400);
    st = await p.js(STATE);
    if (st.names !== start.names) failures.push("n on KeyL (Dvorak) switched the names");

    p.step = "Russian Mod+K";
    await p.key("л", { code: "KeyK", modifiers: MOD });
    await sleep(500);
    st = await p.js(STATE);
    if (!st.find) failures.push("Mod and л on KeyK did not open Find");

    p.step = "Russian letter in Find";
    if (st.find) {
      await p.key("д", { code: "KeyL" });
      await sleep(400);
      st = await p.js(STATE);
      if (st.field !== "д") failures.push(`д typed in Find did not go into the field (value ${JSON.stringify(st.field)})`);
      if (st.names !== start.names) failures.push("д typed in Find switched the names");
      if (!st.find) failures.push("д typed in Find closed it");
      await p.key("Escape");
      await sleep(400);
    }
    p.step = "map focus after a toolbar click and visible keyboard focus";
    const names = await p.rect("#names");
    await p.click(names.x + 8, names.y + names.h / 2);
    await p.key("ArrowDown");
    await sleep(200);
    const focus = `(() => {
      const e = document.activeElement;
      const style = getComputedStyle(e);
      return { id: e.id, map: e.matches('.map-surface'), row: e.matches('.row'), visible: e.matches(':focus-visible'), outline: style.outlineStyle, shadow: style.boxShadow };
    })()`;
    const surface = await p.js(focus);
    if (!surface.map || surface.outline !== "none") failures.push("Down after clicking Names left a focus frame behind");
    await p.key("Tab", { modifiers: 8 });
    const tab = await p.js(focus);
    if (!tab.visible || (tab.outline === "none" && tab.shadow === "none")) failures.push("Shift+Tab gave no visible focus to the previous control");
    await p.key("l");
    for (const sheet of ["set", "disk"]) {
      const sheetTab = await p.rect(`.rail-tab[data-sheet="${sheet}"]`);
      await p.click(sheetTab.x + 12, sheetTab.y + sheetTab.h / 2);
      await sleep(350);
      await p.move(1121, 146);
      await p.key("Escape");
      await sleep(180);
      const active = await p.js(focus);
      if (!active.map || active.outline !== "none") failures.push(`Escape left keyboard focus on the ${sheet} tab`);
    }
    await p.viewport(1050, 760, 1);
    await sleep(650);
    if (await p.js("document.getElementById('app').dataset.panel !== 'open'")) await p.key("p");
    await sleep(450);
    const list = await p.js(focus);
    if (list.id !== "list" || list.outline !== "none" || list.shadow === "none") failures.push("drawer keyboard focus is missing or frames the entire list");
    await p.key("ArrowDown");
    await sleep(350);
    const row = await p.js(focus);
    if (!row.row || row.outline !== "none" || row.shadow === "none") failures.push("keyboard focus must mark the row without framing it");
    for (const e of p.takeErrors()) failures.push(`${e.kind} ${e.text.slice(0, 160)}`);
  } finally {
    await p.close();
  }
  return { failures, notes };
}
