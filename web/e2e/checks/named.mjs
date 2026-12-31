// Real names link the index and the lettering even when sibling folders have
// the same alias. A pointer click sends arrows to the map. Tab keeps list navigation.
import { join } from "node:path";
import { launch, sleep, until } from "../cdp.mjs";

const STATE = `(() => {
  const R = window.maiorRenderer;
  const L = R.layout;
  const rows = [...document.querySelectorAll('#list.is-map .row[data-id]')].map(e => ({
    id: +e.dataset.id, name: e.querySelector('.row-name').textContent,
    inner: e.classList.contains('is-inner'), selected: e.getAttribute('aria-selected') === 'true'
  }));
  const names = R.mapLabels().filter(l => l.type !== 'figure').map(l => ({
    id: L.id[l.slot], name: l.type === 'file' ? l.lines.join('') : l.text
  }));
  return {
    draws: R.drawCount, rows, names, selected: L.id[R.marks.selected], hover: L.id[R.marks.hover],
    bands: document.querySelectorAll('canvas.map-band.is-on').length,
    visible: R.labelBoxes().length, focused: document.activeElement?.dataset.id,
  };
})()`;

async function narrowNames(p, ctx, theme, failures) {
  p.step = `${theme}: long file names in the narrowest side panel`;
  await p.viewport(1280, 720, theme === "light" ? 1 : 1.5);
  await p.nav(ctx.with({ theme }, await ctx.scenario("long-names")));
  if (!(await p.waitReady())) throw Error("the map did not appear");
  const find = await p.rect("#commands");
  await p.click(find.x + 10, find.y + 10);
  await p.send("Input.insertText", { text: "AbstractTransactional" });
  if (!(await until(() => p.js(`document.querySelector(".commands-item")?.textContent.includes("AbstractTransactional")`),
    { timeout: 5000 }))) throw Error("no matching Java file");
  await p.key("Enter");
  if (!(await until(() => p.js(`document.querySelector(".place-name")?.title.endsWith(".java")`), { timeout: 5000 })))
    throw Error("no selected Java file");
  const path = await p.js(`document.querySelector(".place-name").title`);
  const edge = await p.rect("#panel-edge");
  const x = edge.x + edge.w / 2;
  await p.mouse("mousePressed", x, 200, { button: "left", buttons: 1 });
  await p.mouse("mouseMoved", x + 80, 200, { button: "left", buttons: 1 });
  await p.mouse("mouseReleased", x + 80, 200, { button: "left" });
  await sleep(450);
  const fits = (selector) => p.js(`(() => {
    const name = document.querySelector("${selector}");
    return name.clientWidth > 0 && name.scrollWidth <= name.clientWidth &&
      name.textContent.endsWith(".java") && name.textContent.split("…").length === 2;
  })()`);
  if ((await p.rect("#panel")).w !== 280 || (await fits(".place-name")) !== true)
    failures.push(`${theme}: the selected name lost its extension or overflowed`);
  await p.shot(join(ctx.out, `${theme}-narrow-file.png`));
  await p.key("m");
  if (!(await until(() => p.visible("#review-marks"), { timeout: 5000 }))) throw Error("missing mark");
  await p.key("2");
  if (!(await until(() => p.visible(".set-list-open"), { timeout: 5000 }))) throw Error("missing review row");
  await sleep(400);
  if ((await fits(".set-list-open .set-list-name")) !== true ||
      !(await p.js(`document.querySelector(".set-list-open").getAttribute("aria-label")`)).endsWith(path))
    failures.push(`${theme}: the review lost the extension or full accessible path`);
  await p.shot(join(ctx.out, `${theme}-narrow-review.png`));
}

export default async function named(ctx) {
  const failures = [];
  const notes = [];
  for (const theme of ["light", "dark"]) {
    const address = await ctx.scenario("named-places");
    if (!address) return { failures, notes: ["no mock server: skipped"] };
    const p = await launch({ w: 1280, h: 800, headed: ctx.headed });
    const point = async (selector) => {
      const r = await p.rect(selector);
      if (!r?.h) throw Error(`${theme}: missing ${selector}`);
      return [r.x + 22, r.y + r.h / 2];
    };
    const click = async (selector) => {
      await p.click(...await point(selector));
      await sleep(250);
    };
    const command = async (text) => {
      await click("#commands");
      await p.send("Input.insertText", { text });
      await sleep(150);
      if (!(await p.text(".commands-item"))?.includes(text)) failures.push(`${theme}: missing command ${text}`);
      await p.key("Enter");
      await sleep(350);
    };
    try {
      p.step = `${theme} waiting for the map`;
      await p.nav(ctx.with({ theme, debug: "1" }, address));
      if (!(await p.waitReady())) {
        failures.push(`${theme}: the map did not appear`);
        continue;
      }
      await sleep(450);
      const first = await p.js(STATE);
      if (first.__error) throw Error(first.__error);
      const { rows, names } = first;
      if (await p.js("!!document.querySelector('.named-list')")) failures.push(`${theme}: duplicate list of known folders`);
      const clean = (s) => s.replace(/\s+/g, "");
      if (!rows.length || first.visible < rows.length || rows.length !== names.length ||
        !rows.every((r) => names.some((n) => n.id === r.id && clean(r.name) === clean(n.name)))) {
        failures.push(`${theme}: the index does not match the printed names`);
      }
      for (const name of ["IntelliJIdea2027.1", "bazel", ".branch-deck", "main"]) {
        if (!rows.some((r) => r.name === name)) failures.push(`${theme}: missing real name ${name}`);
      }
      const twins = rows.filter((r) => r.name.startsWith("Bazel output · ") && r.inner);
      if (new Set(twins.map((r) => r.name)).size !== 2) failures.push(`${theme}: missing checkout identities`);
      if (twins.length !== 2) failures.push(`${theme}: expected two different folders with opaque names`);
      notes.push(`${theme}: ${names.length} printed names, ${rows.filter((r) => r.inner).length} indented`);
      await p.shot(join(ctx.out, `${theme}-rest.png`));
      for (const twin of twins) {
        const pos = await point(`#list [data-id="${twin.id}"]`);
        const before = await p.js(STATE);
        await p.move(...pos);
        await sleep(260);
        const hot = await p.js(STATE);
        if (hot.hover !== twin.id || hot.bands !== 1 || hot.draws !== before.draws) failures.push(`${theme}: wrong hover or repaint for ${twin.id}`);
        await p.shot(join(ctx.out, `${theme}-row-${twin.id}.png`));
        await p.click(...pos);
        await sleep(350);
        const picked = await p.js(STATE);
        if (await p.visible(".step-plate:not([hidden]):not([data-mode=button])")) failures.push(`${theme}: selection replaced a printed checkout with a hash`);
        if ((await p.text("#place .place-name")) !== twin.name) failures.push(`${theme}: wrong checkout name in the selection card`);
        if (picked.selected !== twin.id || !picked.rows.some((r) => r.selected && r.id === twin.id)) failures.push(`${theme}: wrong selection for ${twin.id}`);
        await p.key("ArrowUp");
        await sleep(300);
        const wider = await p.js(STATE);
        if (wider.selected === picked.selected || wider.focused !== undefined) failures.push(`${theme}: Up stayed in the index after a click`);
        await p.key("ArrowDown");
        await sleep(300);
        if ((await p.js(STATE)).selected !== twin.id) failures.push(`${theme}: Down did not return to ${twin.id}`);
        await p.key("Escape");
        await sleep(220);
      }
      await p.move(15, 20);
      await p.js(`document.getElementById('list').focus()`);
      await p.key("ArrowDown");
      await sleep(300);
      const key = await p.js(STATE);
      if (+key.focused !== rows[0].id || key.selected !== rows[0].id) failures.push(`${theme}: the keyboard cannot enter the index`);
      await p.key("Escape");
      await click("#names");
      const hidden = await p.js(STATE);
      if (hidden.visible || hidden.rows.length !== rows.length) failures.push(`${theme}: hiding labels also lost the index, or names stayed on the map`);
      await click("#names");
      await command("Bazel output · stable");
      const stable = twins.find((e) => e.name.endsWith("stable"));
      if (!stable || (await p.js(STATE)).selected !== stable.id) failures.push(`${theme}: Find did not select the printed name`);
      if (!(await p.js("document.activeElement.matches('.map-surface') && getComputedStyle(document.activeElement).outlineStyle === 'none'"))) {
        failures.push(`${theme}: choosing a search result left a focus frame behind`);
      }
      await p.key("Escape");
      await sleep(250);
      // This check only runs on the named-places mock. Verify the advertised
      // shortcut on the action itself, including its second press to undo.
      const tab = await p.js(`(() => {
        const r = window.maiorRenderer;
        const t = r.labelBoxes().find(t => r.layout.id[t.slot] === ${stable?.id});
        const b = r.element.getBoundingClientRect();
        return t ? [b.left + t.box.x + 5, b.top + t.box.y + 6] : null;
      })()`);
      if (!tab) failures.push(`${theme}: no labelled target for the menu`);
      else {
        await p.click(...tab, { button: "right" });
        await sleep(420);
        const mark = "#menu .item-mark";
        const label = mark + " .menu-label";
        const initial = await p.text(label);
        if (!(await p.visible(mark))) failures.push(`${theme}: no mark action`);
        else {
          await p.move(...await point(mark));
          await sleep(120);
          await p.key("m");
          await sleep(400);
          if ((await p.text(label)) === initial) failures.push(`${theme}: M on the labelled action did nothing`);
          await p.key("m");
          await sleep(400);
          if ((await p.text(label)) !== initial) failures.push(`${theme}: M did not restore the initial mark`);
        }
        await p.key("Escape");
        await sleep(200);
      }
      await command("Browse all items in this folder");
      if (!(await p.visible(".index-back")) || (await p.js(STATE)).rows.length) failures.push(`${theme}: the full list did not open`);
      await click(".index-back");
      if ((await p.js(STATE)).rows.length !== rows.length) failures.push(`${theme}: did not return to the map index`);
      await command("Show recognized items");
      if (!(await until(() => p.visible("#matches-root .match-go"), { timeout: 5000 })))
        failures.push(`${theme}: the list of recognized items did not open`);
      await p.key("Escape");
      await sleep(350);
      if (await p.visible("#matches-root")) failures.push(`${theme}: the list did not close`);
      await narrowNames(p, ctx, theme, failures);
      for (const e of p.takeErrors()) failures.push(`${theme}: ${e.kind} ${e.text.slice(0, 160)}`);
    } finally {
      await p.close();
    }
  }
  return { failures, notes };
}
