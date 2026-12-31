// SSH hosts from the page (mock only): "Open SSH host…" in the command box, a refusal in the dialog,
// Connect, the connection sheet, the map of the host with its name before the path, Back to this
// computer, Go to the host, Close, helper availability and installation, the host name on a phone.
import { join } from "node:path";
import { CTRL, META, launch, sleep, until } from "../cdp.mjs";

const MOD = process.platform === "darwin" ? META : CTRL;

/** The errors of the page, without the answer 400 of the bad host that the check asks for. */
function errorsOf(p) {
  return p.takeErrors().filter((e) => !(e.kind === "console" && /status of 400/.test(e.text)) && !(e.kind === "http" && e.status < 500));
}

async function command(p, words) {
  await p.key("k", { modifiers: MOD });
  await sleep(300);
  await p.type(words);
  await sleep(300);
  const labels = await p.js(`[...document.querySelectorAll('#commands-list .menu-label')].map((e) => e.textContent)`);
  await p.key("Enter");
  return labels;
}

const hashOf = (p) => p.js("location.hash");
const sheetText = (p) => p.js(`(() => { const s = document.getElementById('host-sheet'); return s && !s.hidden ? s.innerText : null; })()`);

async function hostId(origin, token) {
  const r = await fetch(`${origin}/api/v1/sources`, { headers: { "X-Maior-Token": token } });
  return (await r.json()).sources.find((s) => s.kind === "ssh")?.id ?? null;
}

async function homeFolders(p, ctx) {
  const hashes = new Map();
  for (const folder of ["work", "archive"]) {
    p.step = `open build-host with ~/${folder}`;
    await command(p, "ssh");
    if (!(await until(() => p.visible("#host-path"), { timeout: 3000 }))) throw Error("missing host form");
    await p.type("build-host");
    await p.key("Tab");
    await p.key("End");
    await p.type("/" + folder);
    await p.key("Enter");
    if (!(await until(async () => /^#@h-/.test(await hashOf(p)), { timeout: 5000 })) || !(await p.waitReady(20000)))
      throw Error(`cannot open ~/${folder}`);
    hashes.set(folder, await hashOf(p));
    await command(p, "back to this");
    if (!(await until(async () => (await hashOf(p)) === "", { timeout: 5000 })) || !(await p.waitReady(20000)))
      throw Error("cannot return to this computer");
  }
  if (new Set(hashes.values()).size !== 2) throw Error("expected two distinct host sessions");
  for (const folder of ["archive", "work"]) {
    p.step = `select ~/${folder} on Home`;
    if (folder === "work") {
      await p.viewport(390, 844, 1, true);
      await p.key("t");
    }
    await p.key("h");
    if (!(await until(() => p.js(`document.querySelectorAll(".home-hosts bdi").length === ${hashes.size}`), { timeout: 5000 })))
      throw Error("missing folder on Home");
    const tree = await p.send("Accessibility.getFullAXTree");
    const names = tree.result.nodes.filter(n => n.role?.value === "button").map(n => n.name?.value ?? "");
    for (const path of hashes.keys()) {
      if (!names.some(n => n.includes("build-host") && n.includes("~/" + path))) throw Error(`missing accessible path to ~/${path}`);
    }
    const point = await p.js(`(() => {
      const path = [...document.querySelectorAll(".home-hosts bdi")].find(e => e.textContent === "~/${folder}");
      if (!path) return null;
      path.scrollIntoView({ block: "center" });
      const r = path.getBoundingClientRect();
      return r.width && r.height ? [r.x + r.width / 2, r.y + r.height / 2] : null;
    })()`);
    if (!point) throw Error(`missing visible path to ~/${folder}`);
    await p.shot(join(ctx.out, `home-${folder}.png`));
    await p.click(...point);
    if (!(await until(async () => (await hashOf(p)) === hashes.get(folder), { timeout: 5000 })) || !(await p.waitReady(20000)))
      throw Error(`wrong tree for ~/${folder}`);
    await command(p, "close build");
    if (!(await until(async () => (await hashOf(p)) === "", { timeout: 5000 })) || !(await p.waitReady(20000)))
      throw Error(`cannot close ~/${folder}`);
    hashes.delete(folder);
  }
}

export default async function hosts(ctx) {
  const failures = [];
  const notes = [];
  const local = await ctx.scenario("ssh-local");
  if (!local) return { failures, notes: ["needs the mock server"] };
  const fail = (text) => failures.push(text);

  let p = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    p.step = "local map";
    await p.nav(ctx.with({ theme: "light" }, local));
    if (!(await p.waitReady())) return { failures: ["the map did not appear"], notes };

    p.step = "open the dialog";
    const offered = await command(p, "ssh");
    if (!offered.includes("Open SSH host…")) fail(`no "Open SSH host…" in the command box: ${JSON.stringify(offered)}`);
    if (!(await until(() => p.visible(".host-dialog"), { timeout: 3000 }))) return { failures: [...failures, "the dialog did not open"], notes };
    await until(() => p.js(`document.querySelectorAll('.host-choice').length === 2`), { timeout: 3000 });
    const names = await p.js(`[...document.querySelectorAll('.host-choice')].map((e) => e.textContent)`);
    if (JSON.stringify(names) !== JSON.stringify(["build-host", "nas"])) fail(`the names of the SSH config are ${JSON.stringify(names)}`);
    if (!(await p.text("#host-install"))?.includes("Linux")) fail("no Linux installation notice before Connect");
    await p.shot(join(ctx.out, "dialog.png"));

    p.step = "a bad host";
    await p.type("-x");
    await p.key("Enter");
    await sleep(500);
    const refusal = await p.text(".host-error");
    if (!(await p.visible(".host-dialog")) || !/not a host name/.test(refusal ?? "")) fail(`a bad host: dialog ${await p.visible(".host-dialog")}, text ${JSON.stringify(refusal)}`);

    p.step = "connect";
    await p.js(`(() => { const f = document.getElementById('host-name'); f.value = ''; f.dispatchEvent(new Event('input')); })()`);
    await sleep(100);
    const chosen = await p.js(`(() => { const c = document.querySelector('.host-choice'); c?.click(); return document.getElementById('host-name').value; })()`);
    if (chosen !== "build-host") fail(`a click on a name of the SSH config gives ${JSON.stringify(chosen)}`);
    await sleep(200);
    await p.js(`document.querySelector('.host-dialog .button.is-solid').click()`);
    if (!(await until(async () => /^#@h-[0-9a-f]{10}\/$/.test(await hashOf(p)), { timeout: 5000 }))) fail(`the address is ${await hashOf(p)} after Connect`);
    const id = (await hashOf(p)).slice(2, 14);
    await until(async () => (await sheetText(p)) !== null, { timeout: 5000 });
    const step = await sheetText(p);
    if (!/Connecting to build-host…|Checking Atlas Maior on build-host…/.test(step ?? "")) fail(`the sheet says ${JSON.stringify(step)}`);
    await p.shot(join(ctx.out, "connecting.png"));

    p.step = "the map of the host";
    if (!(await p.waitReady(20000))) return { failures: [...failures, "the map of the host did not appear"], notes };
    const tag = await p.js(`(() => { const t = document.getElementById('path-host'); const r = t.getBoundingClientRect(); const path = document.getElementById('path').getBoundingClientRect(); return { shown: !t.hidden && r.width > 0, text: t.textContent, right: r.right, pathLeft: path.left, inBar: r.top >= 0 && r.bottom <= 64 }; })()`);
    if (!tag.shown || tag.text !== "build-host:") fail(`the host before the path: ${JSON.stringify(tag)}`);
    if (tag.right > tag.pathLeft + 1) fail(`the host covers the path line: ${JSON.stringify(tag)}`);
    const title = await p.js("document.title");
    if (!title.includes("build-host")) fail(`the title is ${JSON.stringify(title)}`);
    if (await p.visible(".place-reveal")) fail("Reveal is offered on a host");
    if (!(await p.visible("#rescan"))) fail("no Rescan in the top bar of the host map");
    await p.shot(join(ctx.out, "host-map.png"));

    p.step = "back to this computer";
    const onHost = await command(p, "o");
    for (const label of ["Open SSH host…", "Back to this computer", "Close build-host"]) if (!onHost.includes(label)) fail(`no "${label}" on the host: ${JSON.stringify(onHost)}`);
    await p.key("Escape");
    await command(p, "back to this");
    if (!(await until(async () => (await hashOf(p)) === "", { timeout: 5000 }))) fail(`the address is ${await hashOf(p)} after Back`);
    if (!(await p.waitReady(20000))) fail("the local map did not come back");
    if (await p.visible("#path-host")) fail("the host name stays on this computer");

    p.step = "go to the host and close it";
    const goes = await command(p, "go to");
    if (!goes.includes("Go to build-host")) fail(`no "Go to build-host": ${JSON.stringify(goes)}`);
    if (!(await until(async () => (await hashOf(p)) === `#@${id}/`, { timeout: 5000 }))) fail(`Go to: the address is ${await hashOf(p)}`);
    await p.waitReady(20000);
    await command(p, "close build");
    if (!(await until(async () => (await hashOf(p)) === "", { timeout: 5000 }))) fail(`Close: the address is ${await hashOf(p)}`);
    await p.waitReady(20000);
    const left = await (await fetch(`${ctx.origin}/api/v1/sources`, { headers: { "X-Maior-Token": "ssh-local" } })).json();
    if (left.sources.length !== 1) fail(`after Close the server lists ${left.sources.length} trees`);
    await homeFolders(p, ctx);
    for (const e of errorsOf(p)) fail(`${e.kind} ${e.text?.slice(0, 160) ?? e.status}`);
  } finally {
    await p.close();
  }

  p = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    p.step = "SSH disabled without a Linux helper";
    await p.nav(ctx.with({ theme: "dark" }, await ctx.scenario("ssh-no-bundle")));
    if (!(await p.waitReady())) return { failures: [...failures, "no local map without a Linux helper"], notes };
    await command(p, "ssh");
    if (!(await p.visible('#commands-list [aria-disabled="true"]')) || (await p.visible(".host-dialog"))) fail("Enter opened a disabled SSH action");
    await p.key("Escape");
    await p.key("h");
    if (!(await until(() => p.visible(".home-hosts button:disabled"), { timeout: 2000 }))) fail("no disabled SSH action on Home");
    if (await p.js("performance.getEntriesByType('resource').some(r => /\\/api\\/v1\\/(sources|ssh|trees)/.test(r.name))")) fail("a disabled action sent a host request");
    await p.shot(join(ctx.out, "ssh-disabled.png"));

    p.step = "a matching Linux helper";
    const installation = await ctx.scenario("ssh-install");
    const installingId = await hostId(ctx.origin, "ssh-install");
    await p.nav(`${ctx.with({ theme: "light" }, installation)}#@${installingId}/`);
    if (!(await until(async () => /Installing Atlas Maior/.test((await sheetText(p)) ?? ""), { timeout: 5000 }))) fail("no installation step");
    if (await p.visible("#rescan")) fail("Rescan during installation");
    await p.shot(join(ctx.out, "installing.png"));
    if (!(await p.waitReady(10000))) fail("no map after installation");

    p.step = "a problem sheet";
    const url = await ctx.scenario("ssh-missing");
    const id = await hostId(ctx.origin, "ssh-missing");
    await p.nav(`${ctx.with({ theme: "dark" }, url)}#@${id}/`);
    await until(async () => /Not installed/i.test((await sheetText(p)) ?? ""), { timeout: 8000 });
    const text = (await sheetText(p)) ?? "";
    for (const part of ["Atlas Maior is not installed on build-host.", "Connect again", "Back to this computer"]) {
      if (!text.includes(part)) fail(`the sheet of missing has no "${part}": ${JSON.stringify(text)}`);
    }
    if (await p.visible("#host-sheet code")) fail("the failure offered an installation command");
    if (await p.visible("#rescan")) fail("Rescan is in the top bar of the connection sheet");
    if (await p.js(`document.querySelector('.map-surface canvas')?.width > 10 && !document.getElementById('host-sheet').hidden && document.getElementById('app').dataset.tree === 'shown'`)) fail("a map under the problem sheet");
    await p.shot(join(ctx.out, "missing.png"));
    p.step = "Connect again";
    await p.js(`[...document.querySelectorAll('#host-sheet .tb-action')].find((b) => b.textContent === 'Connect again').click()`);
    await sleep(150);
    const again = (await sheetText(p)) ?? "";
    if (!/Connecting to build-host…|Checking|Not installed/i.test(again)) fail(`after Connect again the sheet says ${JSON.stringify(again)}`);
    p.step = "back from the sheet";
    await p.js(`[...document.querySelectorAll('#host-sheet .tb-action')].find((b) => b.textContent === 'Back to this computer').click()`);
    if (!(await until(async () => (await hashOf(p)) === "", { timeout: 5000 }))) fail(`Back from the sheet: the address is ${await hashOf(p)}`);
    for (const e of errorsOf(p)) fail(`${e.kind} ${e.text?.slice(0, 160) ?? e.status}`);
  } finally {
    await p.close();
  }

  p = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    p.step = "OpenSSH Client is missing on Windows";
    const url = await ctx.scenario("ssh-client-missing");
    const id = await hostId(ctx.origin, "ssh-client-missing");
    await p.nav(`${ctx.with({ theme: "light" }, url)}#@${id}/`);
    await until(async () => /OpenSSH Client/i.test((await sheetText(p)) ?? ""), { timeout: 8000 });
    const text = (await sheetText(p)) ?? "";
    for (const part of ["OpenSSH Client", "Optional features", "Connect again", "Back to this computer"]) {
      if (!text.includes(part)) fail(`Windows recovery is missing "${part}": ${JSON.stringify(text)}`);
    }
    if (await p.visible("#host-sheet code")) fail("a missing client offered a host installation command");
    await p.shot(join(ctx.out, "client-missing.png"));
    for (const e of errorsOf(p)) fail(`${e.kind} ${e.text?.slice(0, 160) ?? e.status}`);
  } finally {
    await p.close();
  }

  p = await launch({ w: 375, h: 760, dpr: 2, mobile: true, headed: ctx.headed });
  try {
    p.step = "the host on a phone";
    const url = await ctx.scenario("ssh-delete");
    const id = await hostId(ctx.origin, "ssh-delete");
    await p.nav(`${ctx.with({ theme: "light" }, url)}#@${id}/`);
    if (!(await p.waitReady(20000))) return { failures: [...failures, "the host map did not appear on a phone"], notes };
    const tag = await p.js(`(() => { const t = document.getElementById('path-host').getBoundingClientRect(); const c = document.querySelector('.crumb.is-current')?.getBoundingClientRect(); return { w: t.width, left: t.left, right: t.right, crumb: c ? c.left : null, page: document.documentElement.scrollWidth }; })()`);
    if (!(tag.w > 20) || tag.right > 375 || tag.page > 375) fail(`the host on a phone: ${JSON.stringify(tag)}`);
    if (tag.crumb !== null && tag.crumb < tag.right - 1) fail(`the host covers the folder name on a phone: ${JSON.stringify(tag)}`);
    await p.shot(join(ctx.out, "phone-host.png"));
    for (const e of errorsOf(p)) fail(`${e.kind} ${e.text?.slice(0, 160) ?? e.status}`);
  } finally {
    await p.close();
  }
  p = await launch({ w: 1280, h: 800, headed: ctx.headed });
  try {
    p.step = "delete on a host";
    const url = await ctx.scenario("ssh-delete");
    const id = await hostId(ctx.origin, "ssh-delete");
    await p.nav(`${ctx.with({ theme: "light" }, url)}#@${id}/`);
    if (!(await p.waitReady(20000))) return { failures: [...failures, "the host map did not appear"], notes };
    const row = await p.rect("#list li.row");
    await p.click(row.x + 40, row.y + row.h / 2);
    await sleep(500);
    await p.key("Backspace", { modifiers: MOD });
    const wanted = "Dialog on this computer, for build-host";
    if (!(await until(() => p.js(`document.body.innerText.includes(${JSON.stringify(wanted)})`), { timeout: 5000 }))) fail(`no "${wanted}" while the dialog is open`);
    const line = await p.js(`(() => { const e = document.querySelector('.delete-state'); return e ? { scroll: e.scrollWidth, client: e.clientWidth } : null; })()`);
    if (!line || line.scroll > line.client) fail(`the wait text is cut: ${JSON.stringify(line)}`);
    await p.shot(join(ctx.out, "delete-wait.png"));
    for (const e of errorsOf(p)) fail(`${e.kind} ${e.text?.slice(0, 160) ?? e.status}`);
  } finally {
    await p.close();
  }
  return { failures, notes };
}
