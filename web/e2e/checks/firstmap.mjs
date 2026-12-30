import { join } from "node:path";
import { launch } from "../cdp.mjs";

export default async function firstmap(ctx) {
  const failures = [];
  if (!ctx.mock || process.env.MAIOR_API) throw new Error("The README map requires the local mock.");
  const url = await ctx.scenario("first-map");
  const p = await launch({ w: 1280, h: 740, dpr: 2, headed: ctx.headed });
  try {
    await p.nav(ctx.with({ theme: "light" }, url));
    if (!(await p.waitReady())) return { failures: ["the example did not load"] };
    const text = await p.js("document.body.innerText");
    for (const name of ["/Media", "Coast", "Music", "Downloads"]) {
      if (!text.includes(name)) failures.push(`Missing sample label: ${name}`);
    }
    if (/token=|\/Users\/|\/home\/|https?:|@/.test(text)) failures.push("unexpected private details");
    if (p.takeErrors().length) failures.push("browser errors");
    if (!failures.length) await p.shot(join(ctx.out, "map.png"));
  } finally {
    await p.close();
  }
  return { failures };
}
