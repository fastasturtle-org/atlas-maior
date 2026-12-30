// Real embedded assets and a disposable browser profile. The startup URL
// travels from the child pipe to DevTools, never on a command line.
import { spawn, execFileSync } from "node:child_process";
import { once } from "node:events";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { createInterface } from "node:readline";
import { launch } from "../../web/e2e/cdp.mjs";

function check(ok, message) {
  if (!ok) throw new Error(message);
}

check(process.argv.length === 3, "Usage: node tests/desktop/page.mjs <maior>");
const cli = resolve(process.argv[2]);
const temp = mkdtempSync(join(tmpdir(), "maior-session-"));
const cwd = join(temp, "generated project");
const env = { ...process.env, HOME: temp.replaceAll("\\", "/") };
for (const name of ["build", "out", "source"]) {
  mkdirSync(join(cwd, name), { recursive: true });
  writeFileSync(join(cwd, name, "sample.bin"), Buffer.alloc(65536));
}

const server = spawn(cli, ["serve", "--desktop", "--", cwd], {
  env, windowsHide: true, stdio: ["pipe", "pipe", "ignore"],
});
const exited = once(server, "exit");
const lines = createInterface({ input: server.stdout });
const limit = setTimeout(() => server.kill(), 60000);
let page;
try {
  const [line] = await Promise.race([once(lines, "line"), exited.then(() => [])]);
  check(line, "Missing desktop startup event");
  const ready = JSON.parse(line);
  check(ready.event === "ready" && /^http:\/\/127\.0\.0\.1:\d+\/#token=[A-Za-z0-9_-]{32,256}$/.test(ready.url),
    "Unexpected desktop event or URL");
  page = await launch({ w: 1280, h: 800, dpr: 1.25 });
  await page.nav(ready.url);
  check(await page.waitReady(15000), "The embedded map did not load");
  const safe = () => page.js("!location.href.includes('token=') && performance.getEntriesByType('resource').every(r => !r.name.includes('token='))");
  check(await safe() === true, "The page retained the startup credential in an address");
  const previous = await page.js("performance.timeOrigin");
  const focus = once(lines, "line");
  const open = JSON.parse(execFileSync(cli, ["open", ".", "--json", "--wait"], { env, cwd, windowsHide: true, timeout: 10000 }));
  check(open.tree === ready.tree && open.state === "ready", "The CLI opened another tree");
  const [event] = await Promise.race([focus, exited.then(() => [])]);
  check(event && JSON.parse(event).event === "focus", "Missing focus event");
  check(previous === await page.js("performance.timeOrigin"), "Reopening reloaded the page");
  await page.send("Page.reload");
  check(await page.waitReady(15000) && await safe() === true, "The reloaded page lost its session");
  check(page.takeErrors().length === 0, "The embedded map reported a browser error");
  console.log("ok: embedded map, credential removal, CLI focus, reload");
} finally {
  server.stdin.end();
  await page?.close();
  await exited;
  clearTimeout(limit);
  rmSync(temp, { recursive: true, force: true, maxRetries: 10 });
}
