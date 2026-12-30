// The differences of two style dumps of `pnpm e2e styles`: changed properties, and moved or
// resized boxes. Usage: node e2e/stylediff.mjs <before.json> <after.json> [--limit N]
import { readFileSync } from "node:fs";

const args = process.argv.slice(2);
const limitAt = args.indexOf("--limit");
const limit = limitAt >= 0 ? Number(args.splice(limitAt, 2)[1]) : 400;
if (args.length !== 2) {
  console.error("usage: node e2e/stylediff.mjs <before.json> <after.json> [--limit N]");
  process.exit(2);
}
const [before, after] = args.map((f) => JSON.parse(readFileSync(f, "utf8")));
let styles = 0;
let boxes = 0;
const say = (n, line) => n <= limit && console.log(line);
for (const state of Object.keys(before)) {
  const A = before[state];
  const B = after[state];
  if (!B) {
    console.log(`missing state ${state}`);
    continue;
  }
  for (const el of Object.keys(A)) {
    if (!B[el]) {
      say(++styles, `${state}: only before: ${el}`);
      continue;
    }
    for (const k of Object.keys(A[el])) {
      if (A[el][k] === B[el][k]) continue;
      if (k === "__box") say(++boxes, `${state}: box ${el} ${A[el][k]} -> ${B[el][k]}`);
      else say(++styles, `${state}: ${el} ${k}: ${A[el][k]} -> ${B[el][k]}`);
    }
  }
  for (const el of Object.keys(B)) if (!A[el]) say(++styles, `${state}: only after: ${el}`);
}
console.log(`style differences ${styles}, box differences ${boxes}`);
process.exit(styles || boxes ? 1 : 0);
