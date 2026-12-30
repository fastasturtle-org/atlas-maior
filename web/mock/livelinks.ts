/** Ready links of the live map of the mock (add-live-scan-map): the three cases, each in 40 s and in 8 s. */
export interface LiveLink {
  name: string;
  what: string;
  /** Path and query of the page. */
  page: string;
  /** It has a form of 8 s (token "-fast"). */
  fast?: boolean;
}

export const LIVE_CASES: LiveLink[] = [
  { name: "First run", what: "a tree of /, no saved shape: territories from the entry counts of the quick pass, cells split by their listings, ink as the walk counts", page: "/?token=first-scan-live-new", fast: true },
  { name: "Start with a shape", what: "a tree of /, a saved shape of an older tree: cells by size down the chain, ink as the walk counts", page: "/?token=first-scan-live", fast: true },
  { name: "Rescan", what: "a tree of /: press Rescan in the top row: the map before fades to the fog in 600 ms, then develops again", page: "/?token=rescan-live", fast: true },
  { name: "First run, wide", what: "a wide home of 40 near-equal top folders, no shape", page: "/?token=first-scan-live-new-wide" },
  { name: "Shape, wide", what: "a wide home with a saved shape", page: "/?token=first-scan-live-wide" },
  { name: "Rescan, wide", what: "a wide home: press Rescan in the top row", page: "/?token=rescan-live-wide" },
];

const fast = (l: LiveLink): string => l.page.replace(/token=([\w-]+)/, "token=$1-fast");

function escape(text: string): string {
  return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");
}

const restart = (page: string) => `/__mock/restart?to=${encodeURIComponent(page)}`;

/** The index page: each link starts its scenario again, then opens the page. */
export function liveIndexPage(): string {
  const cases = LIVE_CASES.map((l) => `<li><a href="${restart(l.page)}">${escape(l.name)}</a> ${l.fast ? `<a class="fast" href="${restart(fast(l))}">8 s</a>` : `<span class="fast"></span>`} <span>${escape(l.what)}</span></li>`).join("\n");
  return `<!doctype html>
<html lang="en"><head><meta charset="utf-8"><title>Live map</title>
<style>
body { font: 15px/1.5 system-ui, sans-serif; margin: 40px; color: #222; background: #fbfaf7; max-width: 980px; }
h1 { font: 400 26px "Iowan Old Style", Palatino, Georgia, serif; margin: 0 0 4px; }
p { margin: 0 0 16px; color: #666; }
ul { list-style: none; padding: 0; margin: 0; }
li { margin: 6px 0; }
a { color: #222; display: inline-block; min-width: 170px; font-size: 17px; }
a.fast { min-width: 40px; font-size: 15px; }
span.fast { display: inline-block; min-width: 40px; }
span { color: #555; }
</style></head><body>
<h1>Live map</h1>
<p>While the scan runs, the map comes up as fog: pale blocks in place, with no names and no hover. When the scan is done,
the map of the scan develops in its place within 1 s. Each link starts its scan again (40 s, or 8 s). Reduced motion follows the system setting.</p>
<ul>
${cases}
</ul>
</body></html>`;
}
