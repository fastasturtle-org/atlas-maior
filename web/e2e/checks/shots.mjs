// Screenshots for review, no assertions: both themes, four widths, the main states at device
// pixel ratio 2 (3 on the phone), and with the mock each scenario state. Opens nothing else.
import { join } from "node:path";
import { launch } from "../cdp.mjs";
import { SCENARIO_STATES, SIZES, THEMES, walkStates } from "../states.mjs";

export default async function shots(ctx) {
  let count = 0;
  for (const theme of THEMES) {
    for (const size of SIZES) {
      const p = await launch({ ...size, dpr: size.mobile ? 3 : 2, headed: ctx.headed });
      p.step = `${theme} ${size.name}`;
      try {
        await walkStates(p, ctx.with({ theme }), size, async (state) => {
          await p.shot(join(ctx.out, `${theme}-${size.name}-${state}.png`));
          count++;
        });
      } finally {
        await p.close();
      }
    }
    for (const state of SCENARIO_STATES) {
      const url = await ctx.scenario(state.scenario);
      if (!url) continue;
      const p = await launch({ ...SIZES[0], dpr: 2, headed: ctx.headed });
      p.step = `${theme} scenario ${state.name}`;
      try {
        await p.nav(ctx.with({ theme }, url));
        await state.open(p);
        await p.styled();
        await p.shot(join(ctx.out, `${theme}-scenario-${state.name}.png`));
        count++;
      } finally {
        await p.close();
      }
    }
  }
  return { failures: [], notes: [`${count} screenshots in ${ctx.out}`] };
}
