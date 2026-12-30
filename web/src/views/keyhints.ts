import { formatFigure } from "../format/format.ts";
import { cutHash } from "../format/names.ts";
import { keyTarget } from "../model/keytarget.ts";
import { widenTarget } from "../model/trail.ts";
import { anyDeleteRuns, type AppState } from "../state/app-state.ts";
import { shortcutLabel } from "./keys.ts";
import { setToggleModel } from "./setmodel.ts";
import type { KeyHint } from "./tooltip.ts";

const MARK_WORDS = { add: "mark", remove: "unmark", keep: "exclude", unkeep: "mark", "under-kept": null } as const;

/**
 * The keys that act on the item under the pointer, for the tooltip: M with
 * what it does to the item, Delete now where the server may delete it, and Up
 * with the folder it selects and its size. Only with no selection (else the
 * keys act on the selection), and only what the item allows.
 */
export function hoverKeyHints(state: AppState, mac: boolean, sizeOf: (id: number) => number | null): KeyHint[] {
  if (state.selection !== null) return [];
  const target = keyTarget(state);
  const info = target?.from === "pointer" ? target.info : null;
  const out: KeyHint[] = [];
  const runs = anyDeleteRuns(state);
  if (info && !runs) {
    const toggle = setToggleModel(state, info);
    const word = toggle.show ? MARK_WORDS[toggle.move] : null;
    if (word) out.push({ key: shortcutLabel("set", mac), word, fig: "" });
    if (state.status?.deleteEnabled && info.deletable && info.ancestors.length > 0) out.push({ key: shortcutLabel("delete", mac), word: "delete", fig: "" });
  }
  const up = widenTarget(state);
  const folder = up?.trail?.ancestors.find((a) => a.id === up.id) ?? (up?.trail?.id === up?.id ? up?.trail : null);
  if (up && folder) {
    const bytes = sizeOf(up.id);
    out.push({ key: shortcutLabel("widen", mac), word: `${cutHash(folder.name)}/`, fig: bytes === null ? "" : formatFigure(bytes) });
  }
  return out;
}
