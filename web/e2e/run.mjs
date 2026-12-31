// Browser checks of the page in a headless Chrome. See README.md, "Browser checks".
// Usage: pnpm e2e [check ...] [--url "<page address with #token=>"] [--out <folder>] [--headed] [--timeout <s>]
import { mkdirSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { closeAll, describeOpen, findChrome } from "./cdp.mjs";
import { DEFAULT_CHECK_SECONDS, DeadlineError, parseTimeout, withDeadline } from "./deadline.mjs";

const CHECKS = {
  access: "first scan access, partial maps, native file manager names and recovery after denial (mock only)",
  mount: "add a skipped mount to an SSH map, cancel, retry and rescan without touching the local tree (mock only)",
  expiry: "remove session details and stop work on an expired link, then open a fresh link (mock only)",
  layout: "no overflow, no cut text, no console error: themes x widths x states (and mock scenarios)",
  blink: "no blank map, no hidden panel, no state that comes and goes, on folder changes",
  paneljump: "the index of the panel does not move when the selection changes",
  hovertab: "the hover outline and click agree, with one glow around the enclosing folder",
  nav: "the path line follows the pointer and shows the selection off the map; the folder menu opens and closes",
  "late-menu": "delayed file details do not override the next selection, Escape, Find or a second menu (mock only)",
  toprow: "the top row, the path line and the map keep their place while the pointer travels; no tooltip obscures the map",
  setreview: "two clients edit a review before deletion (mock only): refuse, refresh and wait for the owner",
  sheet: "bottom sheet focus and keyboard access to the review (mock only)",
  deletelog: "deletion results and log warnings on desktop and phone (mock only)",
  exclusions: "excluded names, accessible review actions, counts and Undo at four widths (mock only)",
  setmap: "the maps of sheet II: no blank map, no box that moves, no band words that come and go on a switch; draw and hover times",
  scanframe: "the first scan in the map frame: nothing moves when the map comes, no part of the title block moves on a tick, no empty frame",
  livemap: "the fog of the scan: no box moves, no block jumps, the plate stays, the last frame is the map",
  preview: "scan preview and finished places on the same tree, at three display scales, and a rescan inside a folder",
  zoom: "wheel anchoring, pan, reset, menu and item targets on an enlarged map",
  named: "map names and index, row hover without a repaint, same-name folders, keyboard focus and browsing all items",
  matches: "recognized items, rule switches and navigation leave marks alone in all three access modes (mock only)",
  climb: "Up and Down along the trail: the selection moves, the path line and the plate follow, nothing moves; each level of the path line shows its size on pointer and focus",
  hosts: "SSH hosts (mock only): unavailable build, Connect, helper installation, host identity, Back, Go to, Close, a failure, a phone, the delete text",
  "source-sheets": "local and SSH sheets, separate review lists, history, replaced helpers and phone navigation (mock only)",
  keys: "shortcuts in other layouts: the Russian L and Mod+K act, a Russian letter goes into Find, the Dvorak n on the place of L does nothing",
  home: "Home and the live scan, selection, zoom, theme, native snapshots, SSH and phone (mock only)",
  "drive-marks": "Windows drive ownership, selection, M, row actions and single-child folders (mock only)",
  "drive-review": "explicit Windows drive review, cancellation, local ownership warnings and permissions (mock only)",
  firstmap: "README map of a synthetic media library (mock only, not run by default)",
  shots: "screenshots of the main states for review (not run by default)",
  styles: "computed styles of every element, to compare two builds with stylediff.mjs (not run by default)",
};
const DEFAULT = ["layout", "access", "mount", "expiry", "blink", "paneljump", "hovertab", "nav", "late-menu", "toprow", "setmap", "setreview", "sheet", "deletelog", "exclusions", "scanframe", "livemap", "preview", "zoom", "climb", "named", "matches", "keys", "hosts", "source-sheets", "home", "drive-marks", "drive-review"];

const args = process.argv.slice(2);
const option = (name) => {
  const i = args.indexOf(`--${name}`);
  if (i < 0) return undefined;
  const value = args[i + 1];
  args.splice(i, value === undefined || value.startsWith("--") ? 1 : 2);
  return value === undefined || value.startsWith("--") ? true : value;
};
const url = option("url");
const out = option("out") ?? join(tmpdir(), `maior-e2e-${new Date().toISOString().replace(/[:.]/g, "-")}`);
const headed = option("headed") === true;
let limit;
try {
  limit = parseTimeout(option("timeout"));
} catch (e) {
  console.error(String(e.message));
  process.exit(2);
}
if (option("help") || args.some((a) => !(a in CHECKS))) {
  console.error('usage: pnpm e2e [check ...] [--url "http://127.0.0.1:<port>/#token=<token>"] [--out <folder>] [--headed] [--timeout <s>]');
  console.error(`  --timeout <s>  the limit of each check (default ${DEFAULT_CHECK_SECONDS} s); on expiry the run prints the step, closes Chrome and the server, and exits with 124`);
  for (const [name, what] of Object.entries(CHECKS)) console.error(`  ${name.padEnd(10)} ${what}`);
  process.exit(2);
}
const chosen = args.length ? args : DEFAULT;

try {
  findChrome();
} catch (e) {
  console.error(String(e.message));
  process.exit(2);
}

/** The Vite dev server with the mock API on a free port; stopped at the end. */
async function startMock() {
  process.env.MOCK_SCAN_MS ??= "1500";
  const { createServer, createLogger } = await import("vite");
  const web = join(dirname(fileURLToPath(import.meta.url)), "..");
  // The Vite client reports "ResizeObserver loop" notices of the page; count them, do not print.
  const logger = createLogger("error");
  const error = logger.error;
  const counts = { resizeLoops: 0 };
  logger.error = (message, options) => (String(message).includes("ResizeObserver loop") ? counts.resizeLoops++ : error(message, options));
  const server = await createServer({ root: web, configFile: join(web, "vite.config.ts"), customLogger: logger, server: { host: "127.0.0.1", port: 0, strictPort: false, hmr: false } });
  await server.listen();
  return { server, counts, origin: `http://127.0.0.1:${server.httpServer.address().port}` };
}

let mock = null;
const stopAll = async () => {
  await closeAll();
  const server = mock?.server;
  mock = null;
  if (server) await withDeadline(server.close(), 10000, "the mock server did not close").catch((e) => console.error(e.message));
};
for (const [signal, code] of [["SIGINT", 130], ["SIGTERM", 143]]) process.on(signal, () => stopAll().finally(() => process.exit(code)));
const post = (address) => fetch(address, { method: "POST", signal: AbortSignal.timeout(10000) });

const results = [];
let timedOut = false;
try {
  let context;
  if (url) {
    const page = new URL(url);
    if (!/^#token=[A-Za-z0-9_-]{32,256}$/.test(page.hash)) throw new Error("--url needs the page address with #token=");
    context = { url: page.toString(), origin: page.origin, mock: false };
  } else {
    mock = await startMock();
    context = { url: `${mock.origin}/?token=dev`, origin: mock.origin, mock: true };
  }
  const base = { ...context, headed, out };
  /** Page address of a mock scenario (null against a real server), from its start. */
  base.scenario = async (name) => {
    if (!base.mock) return null;
    await post(`${base.origin}/__mock/reset`);
    return `${base.origin}/?token=${encodeURIComponent(name)}`;
  };
  /** The page address with more query parameters. */
  base.with = (params, address = base.url) => {
    const u = new URL(address);
    for (const [k, v] of Object.entries(params)) u.searchParams.set(k, v);
    return u.toString();
  };
  console.log(`checks against ${base.mock ? "the mock server" : base.origin}; output in ${out}`);
  for (const name of chosen) {
    mkdirSync(join(out, name), { recursive: true });
    const started = Date.now();
    if (base.mock) await post(`${base.origin}/__mock/reset`);
    const { default: check } = await import(`./checks/${name}.mjs`);
    let result;
    try {
      result = await withDeadline(check({ ...base, out: join(out, name) }), limit * 1000, `the check ${name} did not end in ${limit} s`);
    } catch (e) {
      if (e instanceof DeadlineError) {
        const where = describeOpen();
        console.log(`TIMEOUT ${name}: no end after ${limit} s`);
        for (const line of where) console.log(`     hung at: ${line}`);
        results.push({ name, failures: [`${e.message}; ${where.join("; ")}`], notes: [] });
        timedOut = true;
        break;
      }
      result = { failures: [`the check threw: ${e.stack ?? e}`], notes: [] };
    }
    if (mock?.counts.resizeLoops) {
      (result.notes ??= []).push(`the page had ${mock.counts.resizeLoops} "ResizeObserver loop" notices`);
      mock.counts.resizeLoops = 0;
    }
    const seconds = ((Date.now() - started) / 1000).toFixed(0);
    console.log(`${result.failures.length ? "FAIL" : "ok  "} ${name} (${seconds} s)`);
    for (const f of result.failures.slice(0, 20)) console.log(`     - ${f}`);
    if (result.failures.length > 20) console.log(`     ... ${result.failures.length - 20} more in report.json`);
    for (const n of result.notes ?? []) console.log(`     note: ${n}`);
    results.push({ name, ...result });
  }
} catch (e) {
  console.error(String(e.stack ?? e));
  results.push({ name: "setup", failures: [String(e.message ?? e)] });
} finally {
  await stopAll();
}
mkdirSync(out, { recursive: true });
writeFileSync(join(out, "report.json"), JSON.stringify(results, null, 1));
process.exit(timedOut ? 124 : results.some((r) => r.failures.length) ? 1 : 0);
