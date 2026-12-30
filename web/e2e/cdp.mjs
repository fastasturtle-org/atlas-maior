// A small driver of a headless Chrome over the DevTools protocol: no dependency but Node and an
// installed Chrome. Real input events, console errors and failed requests are collected.
import { spawn, execFileSync } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync, mkdirSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { CALL_MS, withDeadline } from "./deadline.mjs";

export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const CANDIDATES = [
  "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
  join(homedir(), "Applications/Google Chrome.app/Contents/MacOS/Google Chrome"),
  "/Applications/Chromium.app/Contents/MacOS/Chromium",
  "/Applications/Google Chrome Canary.app/Contents/MacOS/Google Chrome Canary",
];

/** $CHROME, else an installed Chrome or Chromium; a clear error when there is none. */
export function findChrome() {
  if (process.env.CHROME) {
    if (!existsSync(process.env.CHROME)) throw new Error(`CHROME=${process.env.CHROME} does not exist`);
    return process.env.CHROME;
  }
  for (const path of CANDIDATES) if (existsSync(path)) return path;
  for (const name of ["google-chrome", "chromium", "chromium-browser"]) {
    try {
      return execFileSync("which", [name], { encoding: "utf8" }).trim();
    } catch {}
  }
  throw new Error("no Chrome found: install Google Chrome or set CHROME=<path of the Chrome binary>");
}

const KEY_CODES = { ArrowRight: 39, ArrowLeft: 37, ArrowUp: 38, ArrowDown: 40, Escape: 27, Enter: 13, Backspace: 8, Tab: 9, Home: 36, End: 35, PageUp: 33, PageDown: 34, " ": 32, Delete: 46 };
/** CDP modifier bits. */
export const ALT = 1, CTRL = 2, META = 4, SHIFT = 8;

/** The Chrome processes and pages of this run, so that a time limit can say what hangs and close them. */
const chromes = new Map();
const pages = new Set();
process.on("exit", () => {
  for (const [chrome, profile] of chromes) {
    chrome.kill("SIGKILL");
    rmSync(profile, { recursive: true, force: true, maxRetries: 4 });
  }
});

/** One line for each open page: its step and its last call to Chrome. */
export function describeOpen() {
  if (!pages.size) return ["no page is open"];
  return [...pages].map((p) => `step "${p.step || "-"}", last call ${p.last || "none"}`);
}

let aborted = false;

/** Closes every Chrome of this run (the profile folders go with them) and stops new ones. */
export async function closeAll() {
  aborted = true;
  await Promise.allSettled([...pages].map((p) => p.close()));
  for (const [chrome, profile] of chromes) {
    chrome.kill("SIGKILL");
    rmSync(profile, { recursive: true, force: true, maxRetries: 4 });
  }
  chromes.clear();
}

/**
 * Waits for a condition with a deadline; returns its last value (falsy when the time ran out). An expression
 * that threw ({ __error } of p.js) is not met: right after nav the page may have no body or no debug hooks yet.
 */
export async function until(condition, { timeout = 30000, every = 100 } = {}) {
  const end = Date.now() + timeout;
  for (;;) {
    const raw = await condition();
    const value = raw !== null && typeof raw === "object" && "__error" in raw ? false : raw;
    if (value || Date.now() >= end) return value;
    await sleep(every);
  }
}

/**
 * Starts Chrome with its own profile in a temp folder and gives a page.
 * Options: w, h, dpr, mobile, dark, reduced (motion), headed.
 */
export async function launch(options = {}) {
  if (aborted) throw new Error("the run was stopped");
  const profile = mkdtempSync(join(tmpdir(), "maior-e2e-chrome-"));
  const flags = [
    `--user-data-dir=${profile}`,
    "--remote-debugging-port=0",
    "--no-first-run",
    "--no-default-browser-check",
    "--hide-scrollbars",
    `--window-size=${options.w ?? 1600},${options.h ?? 1000}`,
  ];
  if (!options.headed) flags.unshift("--headless=new");
  const chrome = spawn(findChrome(), [...flags, "about:blank"], { stdio: "ignore" });
  chromes.set(chrome, profile);
  const exited = new Promise((r) => chrome.once("exit", r));
  const stop = async () => {
    if (chrome.exitCode === null) {
      chrome.kill("SIGTERM");
      if (!(await Promise.race([exited.then(() => true), sleep(3000)]))) chrome.kill("SIGKILL");
      await exited;
    }
    // Windows cache workers can hold the profile briefly after the browser exits.
    rmSync(profile, { recursive: true, force: true, maxRetries: 10 });
    chromes.delete(chrome);
  };
  try {
    // Port 0: Chrome picks a free port and writes it into the profile.
    const portFile = join(profile, "DevToolsActivePort");
    const port = await until(() => (existsSync(portFile) ? Number(readFileSync(portFile, "utf8").split("\n")[0]) || 0 : 0), { timeout: 20000 });
    if (!port) throw new Error("Chrome did not start");
    const target = await until(async () => {
      try {
        const signal = AbortSignal.timeout(5000);
        const list = await (await fetch(`http://127.0.0.1:${port}/json/list`, { signal })).json();
        return list.find((t) => t.type === "page") ?? (await (await fetch(`http://127.0.0.1:${port}/json/new?about:blank`, { method: "PUT", signal })).json());
      } catch {
        return null;
      }
    });
    if (!target?.webSocketDebuggerUrl) throw new Error("Chrome has no page");
    const page = await connect(target.webSocketDebuggerUrl, stop, exited);
    if (options.w) await page.viewport(options.w, options.h, options.dpr ?? 1, !!options.mobile);
    const features = [];
    if (options.dark !== undefined) features.push({ name: "prefers-color-scheme", value: options.dark ? "dark" : "light" });
    if (options.reduced) features.push({ name: "prefers-reduced-motion", value: "reduce" });
    if (features.length) await page.send("Emulation.setEmulatedMedia", { features });
    return page;
  } catch (e) {
    await stop();
    throw e;
  }
}

async function connect(url, stop, exited) {
  const ws = new WebSocket(url);
  await withDeadline(
    new Promise((resolve, reject) => {
      ws.addEventListener("open", resolve);
      ws.addEventListener("error", () => reject(new Error("the connection to Chrome failed")));
    }),
    CALL_MS,
    "the connection to Chrome did not open",
  ).catch((e) => {
    try {
      ws.close();
    } catch {}
    throw e;
  });
  let id = 0;
  const pending = new Map();
  /** Console errors, exceptions, failed requests and HTTP errors, with the step they came in. */
  const logs = [];
  const p = {
    /** What the check is doing; a check sets it, and a time limit prints it. */
    step: "",
    /** The last call to Chrome, for a time limit to print. */
    last: "",
    logs,
    /** The answer of Chrome to a call; it gives up after `ms` (an error that names the call and the step). */
    send(method, params = {}, ms = CALL_MS) {
      const i = ++id;
      p.last = method;
      const answer = new Promise((resolve, reject) => {
        pending.set(i, { resolve, reject });
        try {
          ws.send(JSON.stringify({ id: i, method, params }));
        } catch (e) {
          reject(e);
        }
      });
      return withDeadline(answer, ms, () => `${method} got no answer in ${ms / 1000} s (step "${p.step || "-"}")`).finally(() => pending.delete(i));
    },
    /** The value of an expression in the page (awaited); { __error } when it threw. */
    async js(expression) {
      const r = await p.send("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true });
      if (r.result?.exceptionDetails) return { __error: r.result.exceptionDetails.exception?.description ?? r.result.exceptionDetails.text };
      return r.result?.result?.value;
    },
    async viewport(w, h, dpr = 1, mobile = false) {
      await p.send("Emulation.setDeviceMetricsOverride", { width: w, height: h, deviceScaleFactor: dpr, mobile });
      await p.send("Emulation.setTouchEmulationEnabled", { enabled: mobile, maxTouchPoints: mobile ? 5 : 0 });
    },
    nav: (url) => p.send("Page.navigate", { url }),
    /** The style sheets apply (the dev server adds them by script) and the fonts are loaded. */
    styled: () => until(() => p.js(`getComputedStyle(document.body).marginTop === '0px' && document.fonts.status === 'loaded'`), { timeout: 15000 }),
    /** The map is drawn and no screen covers it. */
    async waitReady(timeout = 60000) {
      const ok = await until(() => p.js(`document.getElementById('screen')?.hidden === true && document.querySelector('.map-surface canvas')?.width > 10 && document.querySelectorAll('#list li.row').length > 0`), { timeout, every: 200 });
      if (ok === true) await Promise.all([p.styled(), sleep(700)]);
      return ok === true;
    },
    async shot(path, clip) {
      const r = await p.send("Page.captureScreenshot", { format: "png", ...(clip ? { clip: { ...clip, scale: 1 } } : {}) });
      mkdirSync(dirname(path), { recursive: true });
      writeFileSync(path, Buffer.from(r.result.data, "base64"));
      return path;
    },
    mouse: (type, x, y, extra = {}) => p.send("Input.dispatchMouseEvent", { type, x, y, button: "none", ...extra }),
    move: (x, y) => p.mouse("mouseMoved", x, y),
    async click(x, y, { button = "left", count = 1, modifiers = 0 } = {}) {
      await p.mouse("mouseMoved", x, y, { modifiers });
      for (let n = 1; n <= count; n++) {
        await p.mouse("mousePressed", x, y, { button, clickCount: n, buttons: button === "left" ? 1 : 2, modifiers });
        await p.mouse("mouseReleased", x, y, { button, clickCount: n, modifiers });
      }
    },
    /** `code` sets the physical key apart from `key`, as another layout does (`д` on `KeyL`). */
    async key(key, { modifiers = 0, text, code: place } = {}) {
      const code = place ?? (key.length === 1 ? (/[a-z]/i.test(key) ? `Key${key.toUpperCase()}` : key === " " ? "Space" : "") : key);
      const vk = /^(Key|Digit)/.test(place ?? "") ? place.charCodeAt(place.length - 1) : (KEY_CODES[key] ?? (key.length === 1 ? key.toUpperCase().charCodeAt(0) : 0));
      const typed = text ?? (key.length === 1 && !(modifiers & (CTRL | META)) ? key : undefined);
      await p.send("Input.dispatchKeyEvent", { type: typed ? "keyDown" : "rawKeyDown", key, code, windowsVirtualKeyCode: vk, modifiers, text: typed, unmodifiedText: typed });
      await p.send("Input.dispatchKeyEvent", { type: "keyUp", key, code, windowsVirtualKeyCode: vk, modifiers });
    },
    async type(text) {
      for (const ch of text) {
        if (/^[\x20-\x7e]$/.test(ch)) await p.key(ch);
        else await p.send("Input.insertText", { text: ch });
      }
    },
    async tap(x, y) {
      await p.send("Input.dispatchTouchEvent", { type: "touchStart", touchPoints: [{ x, y }] });
      await p.send("Input.dispatchTouchEvent", { type: "touchEnd", touchPoints: [] });
    },
    async longPress(x, y, ms = 800) {
      await p.send("Input.dispatchTouchEvent", { type: "touchStart", touchPoints: [{ x, y }] });
      await sleep(ms);
      await p.send("Input.dispatchTouchEvent", { type: "touchEnd", touchPoints: [] });
    },
    rect: (selector) => p.js(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); if (!e) return null; const r = e.getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height }; })()`),
    text: (selector) => p.js(`document.querySelector(${JSON.stringify(selector)})?.textContent ?? null`),
    visible: (selector) => p.js(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); return !!e && !e.hidden && !e.closest('[hidden]'); })()`),
    /** Errors since the last call: console errors, exceptions, failed requests, HTTP 5xx. */
    takeErrors() {
      const found = logs.filter((l) => l.kind === "exception" || l.kind === "netfail" || (l.kind === "console" && l.level === "error") || (l.kind === "http" && l.status >= 500));
      logs.length = 0;
      return found;
    },
    async close() {
      pages.delete(p);
      // Let Chrome finish its own cleanup, including macOS code-signing clones.
      if ((process.platform === "win32" || process.platform === "darwin") && ws.readyState === WebSocket.OPEN) {
        try {
          await Promise.race([p.send("Browser.close").catch(() => {}).then(() => exited), sleep(1200)]);
        } catch { /* The browser may close the socket before it replies. */ }
      }
      try {
        ws.close();
      } catch {}
      await stop();
    },
  };
  pages.add(p);
  ws.addEventListener("close", () => {
    for (const { reject } of pending.values()) reject(new Error(`Chrome closed the connection during ${p.last}`));
  });
  ws.addEventListener("message", (event) => {
    const m = JSON.parse(event.data);
    if (m.id && pending.has(m.id)) {
      pending.get(m.id).resolve(m);
      return;
    }
    const at = p.step;
    if (m.method === "Runtime.consoleAPICalled") {
      logs.push({ kind: "console", level: m.params.type, text: m.params.args.map((a) => a.value ?? a.description ?? a.type).join(" "), at });
    } else if (m.method === "Runtime.exceptionThrown") {
      const d = m.params.exceptionDetails;
      logs.push({ kind: "exception", text: d.exception?.description ?? d.text, at });
    } else if (m.method === "Network.loadingFailed" && !m.params.canceled) {
      logs.push({ kind: "netfail", text: m.params.errorText, at });
    } else if (m.method === "Network.responseReceived" && m.params.response.status >= 400) {
      logs.push({ kind: "http", status: m.params.response.status, text: m.params.response.url.replace(/token=[^&]+/, "token=…"), at });
    }
  });
  try {
    for (const domain of ["Page", "Runtime", "Network"]) await p.send(`${domain}.enable`);
  } catch (e) {
    pages.delete(p);
    ws.close();
    throw e;
  }
  return p;
}

/** Elements wider than the window, a page that scrolls sideways, and text cut without an ellipsis. */
export const OVERFLOW_PROBE = `(() => {
  const vw = document.documentElement.clientWidth;
  const name = (e) => e.id ? '#' + e.id : e.tagName.toLowerCase() + (e.classList.length ? '.' + [...e.classList].join('.') : '');
  const out = { scrollWidth: document.documentElement.scrollWidth, vw, wide: [], cut: [] };
  for (const e of document.querySelectorAll('body *')) {
    const cs = getComputedStyle(e);
    if (cs.display === 'none' || cs.visibility === 'hidden' || e.closest('[hidden]')) continue;
    const r = e.getBoundingClientRect();
    if (r.width === 0 || r.height === 0) continue;
    if (r.right > vw + 0.5 || r.left < -0.5) {
      let clipped = false;
      for (let a = e.parentElement; a; a = a.parentElement) {
        if (getComputedStyle(a).overflowX !== 'visible' && a.getBoundingClientRect().right <= vw + 0.5) { clipped = true; break; }
      }
      if (!clipped) out.wide.push(name(e) + ' ' + Math.round(r.left) + '..' + Math.round(r.right));
    }
    const hasText = [...e.childNodes].some((n) => n.nodeType === 3 && n.textContent.trim());
    if (hasText && e.scrollWidth > e.clientWidth + 1 && cs.overflowX !== 'visible' && cs.textOverflow !== 'ellipsis' && e.tagName !== 'CANVAS') {
      out.cut.push(name(e) + ' "' + e.textContent.slice(0, 40) + '"');
    }
  }
  out.wide = out.wide.slice(0, 10);
  out.cut = out.cut.slice(0, 10);
  return out;
})()`;
