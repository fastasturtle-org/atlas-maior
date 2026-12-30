// Frame-time measurements of the map in a real Chrome, driven over the DevTools protocol.
// Usage: pnpm perf --url "<page address with #token=>" [--dpr 1,2] [--labels on,off]
//                  [--only a,b,c,d,e] [--out report.md] [--headed]
// See README.md, "Performance".
import { spawn } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const args = parseArgs(process.argv.slice(2));
if (!args.url) {
  console.error('usage: pnpm perf --url "http://127.0.0.1:<port>/#token=<token>" [--dpr 1,2] [--labels on,off] [--only a,b,c,d,e] [--out file] [--headed]');
  process.exit(2);
}
const CHROME = process.env.CHROME ?? "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome";
const DPRS = (args.dpr ?? "1,2").split(",").map(Number);
const LABELS = (args.labels ?? "on,off").split(",");
const ONLY = new Set((args.only ?? "a,b,c,d,e").split(","));
const FRAME = 1000 / 60;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function parseArgs(list) {
  const out = {};
  for (let i = 0; i < list.length; i++) {
    const a = list[i];
    if (!a.startsWith("--")) continue;
    const next = list[i + 1];
    if (next === undefined || next.startsWith("--")) out[a.slice(2)] = true;
    else out[a.slice(2)] = list[++i];
  }
  return out;
}

// ---- Chrome and the protocol ----

async function launch() {
  const dir = mkdtempSync(join(tmpdir(), "maior-perf-"));
  const port = 9400 + Math.floor(Math.random() * 400);
  const flags = [
    `--user-data-dir=${dir}`,
    `--remote-debugging-port=${port}`,
    "--no-first-run",
    "--no-default-browser-check",
    "--hide-scrollbars",
    "--ignore-gpu-blocklist",
    "--enable-gpu-rasterization",
    "--window-size=1600,1000",
  ];
  if (!args.headed) flags.unshift("--headless=new");
  const proc = spawn(CHROME, [...flags, "about:blank"], { stdio: "ignore" });
  let targets = [];
  for (let i = 0; i < 100 && !targets.length; i++) {
    try {
      targets = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).filter((t) => t.type === "page");
    } catch {}
    if (!targets.length) await sleep(100);
  }
  if (!targets.length) throw new Error("Chrome did not start");
  const ws = new WebSocket(targets[0].webSocketDebuggerUrl);
  await new Promise((r, j) => {
    ws.addEventListener("open", r);
    ws.addEventListener("error", j);
  });
  let id = 0;
  const pending = new Map();
  const listeners = [];
  ws.addEventListener("message", (e) => {
    const m = JSON.parse(e.data);
    if (m.id && pending.has(m.id)) {
      const { resolve, reject } = pending.get(m.id);
      pending.delete(m.id);
      if (m.error) reject(new Error(`${m.error.message} (${m.error.code})`));
      else resolve(m.result);
    } else if (m.method) for (const l of listeners) l(m);
  });
  const send = (method, params = {}) =>
    new Promise((resolve, reject) => {
      const i = ++id;
      pending.set(i, { resolve, reject });
      ws.send(JSON.stringify({ id: i, method, params }));
    });
  const close = async () => {
    ws.close();
    proc.kill();
    await sleep(300);
    rmSync(dir, { recursive: true, force: true });
  };
  return { send, on: (f) => listeners.push(f), close };
}

async function evaluate(send, expression) {
  const r = await send("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(`page: ${r.exceptionDetails.exception?.description ?? r.exceptionDetails.text}`);
  return r.result.value;
}

// The recorder in the page: animation frame times, long tasks, the app spans and the input times.
const RECORDER = `(() => {
  if (window.__perf) return;
  const p = (window.__perf = { rec: false, frames: [], long: [], inputs: [], t0: 0 });
  new PerformanceObserver((list) => { if (p.rec) for (const e of list.getEntries()) p.long.push(e.duration); }).observe({ type: "longtask" });
  const tick = (t) => { if (p.rec) p.frames.push(t); requestAnimationFrame(tick); };
  requestAnimationFrame(tick);
  for (const type of ["dblclick", "keydown", "pointerdown"]) addEventListener(type, (e) => { if (p.rec) p.inputs.push({ type, t: e.timeStamp }); }, true);
  p.start = () => { p.frames = []; p.long = []; p.inputs = []; p.t0 = performance.now(); p.rec = true; return p.t0; };
  p.stop = () => {
    p.rec = false;
    const spans = performance.getEntriesByType("measure").filter((m) => m.name.startsWith("maior:") && m.startTime >= p.t0)
      .map((m) => ({ name: m.name.slice(8), start: m.startTime, end: m.startTime + m.duration }));
    return { frames: p.frames, long: p.long, inputs: p.inputs, spans, t0: p.t0, t1: performance.now() };
  };
  // Resolves with the time at which the map shows a layout made for its current size.
  p.sharp = (timeout = 8000) => new Promise((resolve) => {
    const end = performance.now() + timeout;
    const check = () => {
      const t = document.getElementById("status-map")?.textContent ?? "";
      const m = /layout (\\d+)×(\\d+) on (\\d+)×(\\d+)/.exec(t);
      if (m && m[1] === m[3] && m[2] === m[4] && !document.querySelector(".map.is-loading")) resolve(performance.now());
      else if (performance.now() > end) resolve(null);
      else requestAnimationFrame(check);
    };
    check();
  });
})()`;

// ---- Numbers ----

function frameStats(frames) {
  const d = [];
  for (let i = 1; i < frames.length; i++) d.push(frames[i] - frames[i - 1]);
  if (!d.length) return { n: 0, mean: NaN, p95: NaN, worst: NaN, dropped: 0 };
  const sorted = [...d].sort((a, b) => a - b);
  const dropped = d.reduce((s, x) => s + Math.max(0, Math.round(x / FRAME) - 1), 0);
  return {
    n: d.length,
    mean: d.reduce((s, x) => s + x, 0) / d.length,
    p95: sorted[Math.min(sorted.length - 1, Math.floor(sorted.length * 0.95))],
    worst: sorted[sorted.length - 1],
    dropped,
  };
}

function summary(values) {
  if (!values.length) return { mean: NaN, p95: NaN, worst: NaN };
  const s = [...values].sort((a, b) => a - b);
  return { mean: s.reduce((a, b) => a + b, 0) / s.length, p95: s[Math.min(s.length - 1, Math.floor(s.length * 0.95))], worst: s[s.length - 1] };
}

const f1 = (x) => (Number.isFinite(x) ? x.toFixed(1) : "–");

// ---- Scenarios ----

async function setSize(send, w, h, dpr) {
  await send("Emulation.setDeviceMetricsOverride", { width: Math.round(w), height: Math.round(h), deviceScaleFactor: dpr, mobile: false });
}

async function record(send, body) {
  await evaluate(send, "window.__perf.start()");
  const extra = (await body()) ?? {};
  const r = await evaluate(send, "window.__perf.stop()");
  return { ...r, ...extra };
}

async function rectOf(send, selector) {
  return evaluate(send, `(() => { const r = document.querySelector(${JSON.stringify(selector)})?.getBoundingClientRect(); return r ? { x: r.x, y: r.y, w: r.width, h: r.height } : null; })()`);
}

async function mouse(send, type, x, y, extra = {}) {
  await send("Input.dispatchMouseEvent", { type, x, y, button: type === "mouseMoved" ? "none" : "left", ...extra });
}

/** (a) Resize the window over 3 s: down and back, or down only (then a new layout must come). */
async function resize(ctx, back) {
  const { send, dpr, net } = ctx;
  const steps = 180;
  net.treemaps = 0;
  const r = await record(send, async () => {
    for (let i = 0; i <= steps; i++) {
      const k = !back ? i / steps : i <= steps / 2 ? i / (steps / 2) : 2 - i / (steps / 2);
      await setSize(send, 1600 - 600 * k, 1000 - 300 * k, dpr);
      await sleep(Math.max(0, 3000 / steps - 2));
    }
    const last = await evaluate(send, "performance.now()");
    const sharp = await evaluate(send, "window.__perf.sharp()");
    return { last, sharp };
  });
  const stretch = r.frames.filter((t) => t <= r.last);
  const draws = r.spans.filter((s) => s.name === "draw" && s.start <= r.last).map((s) => s.end - s.start);
  const result = { frames: frameStats(stretch), long: r.long, toSharp: r.sharp ? r.sharp - r.last : NaN, requests: net.treemaps, draws: summary(draws), drawCount: draws.length };
  if (!back) {
    await setSize(send, 1600, 1000, dpr);
    await evaluate(send, "window.__perf.sharp()");
  }
  return result;
}

/** (b) Drag the panel edge 150 px left and back over 2 s. */
async function panelDrag(ctx) {
  const { send } = ctx;
  let edge = null;
  for (let i = 0; i < 40 && !(edge?.w > 0); i++) {
    edge = await rectOf(send, ".panel-edge");
    if (!(edge?.w > 0)) await sleep(50);
  }
  if (!edge || edge.w === 0) return { skipped: "no panel edge" };
  const x0 = edge.x + edge.w / 2;
  const y = edge.y + edge.h / 2;
  const r = await record(send, async () => {
    await mouse(send, "mousePressed", x0, y, { clickCount: 1 });
    for (let i = 1; i <= 120; i++) {
      const k = i <= 60 ? i / 60 : 2 - i / 60;
      await mouse(send, "mouseMoved", x0 - 150 * k, y, { buttons: 1 });
      await sleep(14);
    }
    await mouse(send, "mouseReleased", x0, y, { clickCount: 1 });
    await evaluate(send, "window.__perf.sharp()");
  });
  return { frames: frameStats(r.frames), long: r.long };
}

/** (c) Sweep the pointer over the map for 3 s: outline, folder glow, path and index. */
async function sweep(ctx) {
  const { send } = ctx;
  const map = await rectOf(send, ".map-surface");
  const rows = 6;
  const per = 30;
  const r = await record(send, async () => {
    for (let row = 0; row < rows; row++) {
      for (let i = 0; i <= per; i++) {
        const k = row % 2 ? 1 - i / per : i / per;
        await mouse(send, "mouseMoved", map.x + 4 + (map.w - 8) * k, map.y + map.h * ((row + 0.5) / rows));
        await sleep(14);
      }
    }
    const path = await evaluate(send, "document.querySelector('.locator[data-mode=hover]')?.textContent ?? ''");
    await mouse(send, "mouseMoved", map.x - 30, map.y - 30);
    return { path };
  });
  return { frames: frameStats(r.frames), long: r.long, path: r.path };
}

/** (d) Enter the largest folder from the index and go up again, 10 times. */
async function enterUp(ctx) {
  const { send, net } = ctx;
  const runs = [];
  for (let i = 0; i < 10; i++) {
    for (const step of ["enter", "up"]) {
      net.server = [];
      const r = await record(send, async () => {
        if (step === "enter") {
          const row = await rectOf(send, "#list .row.is-dir");
          if (!row) return { skipped: true };
          const x = row.x + 30;
          const y = row.y + row.h / 2;
          await mouse(send, "mousePressed", x, y, { clickCount: 1 });
          await mouse(send, "mouseReleased", x, y, { clickCount: 1 });
          await mouse(send, "mousePressed", x, y, { clickCount: 2 });
          await mouse(send, "mouseReleased", x, y, { clickCount: 2 });
        } else {
          await send("Input.dispatchKeyEvent", { type: "keyDown", key: "Backspace", code: "Backspace", windowsVirtualKeyCode: 8 });
          await send("Input.dispatchKeyEvent", { type: "keyUp", key: "Backspace", code: "Backspace", windowsVirtualKeyCode: 8 });
        }
        await sleep(30);
        const sharp = await evaluate(send, "window.__perf.sharp()");
        await sleep(260);
        return { sharp };
      });
      if (r.skipped) continue;
      const input = r.inputs.find((e) => e.type === (step === "enter" ? "dblclick" : "keydown"))?.t;
      if (input === undefined) continue;
      const after = (name) => r.spans.filter((s) => s.name === name && s.start >= input);
      const fetchSpan = after("treemap:fetch")[0];
      const draw = after("draw").find((s) => !fetchSpan || s.start >= fetchSpan.end);
      const first = r.frames.find((t) => t > input);
      const anim = r.frames.filter((t) => draw && t >= draw.end && t <= draw.end + 260);
      runs.push({
        step,
        firstFrame: first - input,
        toSharp: draw ? draw.end - input : NaN,
        server: net.server[0] ?? NaN,
        fetch: fetchSpan ? fetchSpan.end - fetchSpan.start : NaN,
        parse: after("treemap:parse")[0]?.end - after("treemap:parse")[0]?.start,
        build: after("treemap:build")[0]?.end - after("treemap:build")[0]?.start,
        place: after("place")[0] ? after("place")[0].end - after("place")[0].start : 0,
        draw: draw ? draw.end - draw.start : NaN,
        anim: frameStats(anim),
        long: r.long,
      });
    }
  }
  return { runs };
}

/** (e) The label placer alone, on the real layout, at desktop and phone sizes. */
async function placer(ctx) {
  const { send, dpr } = ctx;
  const out = [];
  for (const [w, h, name] of [
    [1600, 1000, "desktop"],
    [390, 844, "phone"],
  ]) {
    await setSize(send, w, h, dpr);
    await evaluate(send, "window.__perf.sharp()");
    const times = [];
    for (let i = 0; i < 5; i++) {
      // A tiny size change gives a new layout, so the placer runs again.
      await setSize(send, w - 1 - (i % 2), h, dpr);
      await evaluate(send, "new Promise((r) => setTimeout(r, 400)).then(() => window.__perf.sharp())");
      const spans = await evaluate(send, "performance.getEntriesByName('maior:place').map((m) => m.duration)");
      if (spans.length) times.push(spans[spans.length - 1]);
    }
    const labels = await evaluate(send, "document.getElementById('status-map')?.textContent ?? ''");
    out.push({ name, size: `${w}×${h}`, ...summary(times), labels: /(\d[\d,]*) labels/.exec(labels)?.[1] ?? "?" });
  }
  await setSize(send, 1600, 1000, dpr);
  return { sizes: out };
}

// ---- Run ----

async function run() {
  const url = new URL(args.url);
  url.searchParams.set("debug", "1");
  const lines = [];
  const say = (s = "") => {
    lines.push(s);
    console.log(s);
  };
  const { send, on, close } = await launch();
  try {
    const net = { treemaps: 0, server: [] };
    const requests = new Map();
    on((m) => {
      if (m.method === "Network.requestWillBeSent" && m.params.request.url.includes("/api/v1/treemap")) {
        net.treemaps++;
        requests.set(m.params.requestId, true);
      }
      if (m.method === "Network.responseReceived" && requests.has(m.params.requestId)) {
        const t = m.params.response.timing;
        if (t) net.server.push(t.receiveHeadersStart > 0 ? t.receiveHeadersStart - t.sendEnd : t.receiveHeadersEnd - t.sendEnd);
      }
    });
    await send("Network.enable");
    await send("Page.enable");
    say(`# Atlas Maior map performance`);
    say();
    say(`- page: ${url.origin}${url.pathname}, ${new Date().toISOString()}`);
    let gpuShown = false;
    say(`- Chrome ${args.headed ? "with a window" : "headless"}; frame target ${FRAME.toFixed(1)} ms`);
    for (const dpr of DPRS) {
      for (const labels of LABELS) {
        await setSize(send, 1600, 1000, dpr);
        await send("Page.navigate", { url: url.toString() });
        await sleep(800);
        await evaluate(send, RECORDER);
        const first = await evaluate(send, "window.__perf.sharp(30000)");
        if (first === null) throw new Error("the map did not appear; check the address and the token");
        const labelState = "document.getElementById('names')?.getAttribute('aria-pressed')";
        const on = await evaluate(send, labelState);
        if ((on === "true") !== (labels === "on")) {
          // The setting stays in localStorage: switch it, then load again so the first draw has it.
          await send("Input.dispatchKeyEvent", { type: "keyDown", key: "l", code: "KeyL", text: "l", windowsVirtualKeyCode: 76 });
          await send("Input.dispatchKeyEvent", { type: "keyUp", key: "l", code: "KeyL", windowsVirtualKeyCode: 76 });
          await sleep(200);
          await send("Page.reload");
          await sleep(800);
          await evaluate(send, RECORDER);
          await evaluate(send, "window.__perf.sharp(30000)");
        }
        if (await evaluate(send, labelState) !== String(labels === "on")) throw new Error("The Names switch does not match the requested run");
        if (!gpuShown) {
          gpuShown = true;
          const gpu = await evaluate(
            send,
            "(() => { const g = document.createElement('canvas').getContext('webgl'); const x = g?.getExtension('WEBGL_debug_renderer_info'); return x ? g.getParameter(x.UNMASKED_RENDERER_WEBGL) : 'unknown'; })()",
          );
          say(`- GPU (WebGL renderer): ${gpu}`);
        }
        const status = await evaluate(send, "document.getElementById('status-map')?.textContent ?? ''");
        const ctx = { send, dpr, net };
        say();
        say(`## ${dpr}x, labels ${labels}`);
        say();
        say(`Map: ${status}`);
        say();
        say("| Scenario | Frames | Mean ms | p95 ms | Worst ms | Dropped | Long tasks > 50 ms | Other |");
        say("| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |");
        const row = (name, s, long, other = "") =>
          say(`| ${name} | ${s.n} | ${f1(s.mean)} | ${f1(s.p95)} | ${f1(s.worst)} | ${s.dropped} | ${long.length}${long.length ? ` (worst ${f1(Math.max(...long))})` : ""} | ${other} |`);
        if (ONLY.has("a")) {
          for (const back of [true, false]) {
            const a = await resize(ctx, back);
            row(
              back ? "a. resize 1600×1000 → 1000×700 → back" : "a. resize 1600×1000 → 1000×700",
              a.frames,
              a.long,
              `${a.drawCount} stretch draws (mean ${f1(a.draws.mean)}, worst ${f1(a.draws.worst)} ms); sharp ${f1(a.toSharp)} ms after the last step; ${a.requests} treemap requests`,
            );
          }
        }
        if (ONLY.has("b")) {
          const b = await panelDrag(ctx);
          if (b.skipped) say(`| b. panel edge drag | – | | | | | | ${b.skipped} |`);
          else row("b. panel edge drag", b.frames, b.long);
        }
        if (ONLY.has("c")) {
          const c = await sweep(ctx);
          row("c. pointer sweep", c.frames, c.long, c.path ? `locator follows` : "locator did not follow");
        }
        if (ONLY.has("d")) {
          const d = await enterUp(ctx);
          for (const step of ["enter", "up"]) {
            const runs = d.runs.filter((r) => r.step === step);
            if (!runs.length) continue;
            const anim = runs.flatMap((r) => (r.anim.n ? [r.anim] : []));
            const merged = {
              n: anim.reduce((s, x) => s + x.n, 0),
              mean: anim.reduce((s, x) => s + x.mean * x.n, 0) / Math.max(1, anim.reduce((s, x) => s + x.n, 0)),
              p95: Math.max(...anim.map((x) => x.p95)),
              worst: Math.max(...anim.map((x) => x.worst)),
              dropped: anim.reduce((s, x) => s + x.dropped, 0),
            };
            const m = (k) => f1(summary(runs.map((r) => r[k]).filter(Number.isFinite)).mean);
            const p = (k) => f1(summary(runs.map((r) => r[k]).filter(Number.isFinite)).p95);
            row(
              `d. ${step} ×${runs.length}, animation frames`,
              merged,
              runs.flatMap((r) => r.long),
              `input→first frame ${m("firstFrame")}; input→sharp ${m("toSharp")} (p95 ${p("toSharp")}): server ${m("server")}, fetch ${m("fetch")}, parse ${m("parse")}, build ${m("build")}, place ${m("place")}, draw ${m("draw")}`,
            );
          }
        }
        if (ONLY.has("e") && labels === "on") {
          const e = await placer(ctx);
          for (const s of e.sizes) say(`| e. placer, ${s.name} ${s.size} | ${s.labels} labels | ${f1(s.mean)} | ${f1(s.p95)} | ${f1(s.worst)} | | | runs of the placer alone |`);
        }
      }
    }
  } finally {
    await close();
  }
  if (args.out) writeFileSync(args.out, `${lines.join("\n")}\n`);
}

run().catch((e) => {
  console.error(e.message ?? e);
  process.exit(1);
});
