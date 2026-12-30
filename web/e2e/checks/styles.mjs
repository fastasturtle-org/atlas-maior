// Computed styles and boxes of every element in a few states, both themes and three layouts, in
// styles.json. Run it on two builds, then: node e2e/stylediff.mjs <before>/styles/styles.json <after>/styles/styles.json
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { launch } from "../cdp.mjs";
import { SIZES, THEMES, walkStates } from "../states.mjs";

const DUMP = `(() => {
  const out = {};
  const key = (e) => {
    const parts = [];
    for (let n = e; n && n.nodeType === 1; n = n.parentElement) {
      let i = 0;
      for (let s = n.previousElementSibling; s; s = s.previousElementSibling) if (s.tagName === n.tagName && s.className === n.className) i++;
      const cls = typeof n.className === 'string' && n.className ? '.' + n.className.trim().split(/\\s+/).sort().join('.') : '';
      parts.unshift(n.tagName.toLowerCase() + (n.id ? '#' + n.id : '') + cls + (i ? ':' + i : ''));
    }
    return parts.join('>');
  };
  for (const e of document.querySelectorAll('*')) {
    if (e.closest('svg') && e.tagName !== 'svg') continue;
    for (const pseudo of ['', '::before', '::after']) {
      const cs = getComputedStyle(e, pseudo || null);
      if (pseudo && (cs.content === 'none' || cs.content === 'normal')) continue;
      const o = {};
      for (let i = 0; i < cs.length; i++) o[cs[i]] = cs.getPropertyValue(cs[i]);
      if (!pseudo) { const r = e.getBoundingClientRect(); o.__box = [r.x, r.y, r.width, r.height].map((v) => Math.round(v * 10) / 10).join(','); }
      out[key(e) + pseudo] = o;
    }
  }
  return out;
})()`;

export default async function styles(ctx) {
  const result = {};
  for (const theme of THEMES) {
    for (const size of [SIZES[0], SIZES[2], SIZES[3]]) {
      const p = await launch({ ...size, dpr: 1, headed: ctx.headed });
      p.step = `${theme} ${size.name}`;
      try {
        await walkStates(p, ctx.with({ theme }), size, async (state) => {
          result[`${theme}-${size.name}-${state}`] = await p.js(DUMP);
        });
      } finally {
        await p.close();
      }
    }
  }
  const file = join(ctx.out, "styles.json");
  writeFileSync(file, JSON.stringify(result));
  return { failures: [], notes: [`${Object.keys(result).length} states in ${file}`] };
}
