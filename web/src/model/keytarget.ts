import { Kind, type NodeInfo } from "../api/types.ts";
import type { AppState } from "../state/app-state.ts";

/**
 * What M, Mod+Backspace and Up act on: the selection when there is one (a
 * pointer never takes the key from it); else the item under the pointer
 * (the block the tooltip names, or a row of the index or the path line); else
 * the shown folder. A block of small items is not one item: no target. A block whose details are not here yet (a new folder under a
 * still pointer) has none either, so a key never acts on a stale item.
 */
export interface KeyTarget {
  id: number;
  /** The details, when the page has them. */
  info: NodeInfo | null;
  from: "selection" | "pointer" | "shown";
}

export function keyTarget(state: Pick<AppState, "selection" | "selectionInfo" | "hover" | "hoverInfo" | "layout" | "current"> & Partial<Pick<AppState, "aggregate">>): KeyTarget | null {
  if (state.aggregate) return null;
  const { selection, hover, layout } = state;
  if (selection !== null) return { id: selection, info: state.selectionInfo?.id === selection ? state.selectionInfo : null, from: "selection" };
  if (hover?.source === "list" && hover.id >= 0) return { id: hover.id, info: state.hoverInfo?.id === hover.id ? state.hoverInfo : null, from: "pointer" };
  if (hover?.source === "map" && layout && hover.slot > 0 && hover.slot < layout.count) {
    if (layout.kind[hover.slot] === Kind.Other) return null;
    return state.hoverInfo?.id === hover.id ? { id: hover.id, info: state.hoverInfo, from: "pointer" } : null;
  }
  return state.current ? { id: state.current.id, info: state.current, from: "shown" } : null;
}
