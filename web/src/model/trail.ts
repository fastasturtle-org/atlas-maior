import { Kind, type NodeInfo } from "../api/types.ts";
import { safeText } from "../format/names.ts";
import type { TreemapLayout } from "./layout.ts";

/**
 * The trail: the folders from the shown folder down to the item that was
 * clicked first (or hovered when Up was pressed). Up widens the selection
 * along it, Down narrows it back toward that item. A new click on the map
 * starts a new trail.
 */
export interface TrailStep {
  id: number;
  name: string;
  isDir: boolean;
}

/** The steps below the shown folder, the outermost first and the leaf last; empty when the leaf is not inside the shown folder. */
export function trailSteps(current: NodeInfo | null, leaf: NodeInfo | null): TrailStep[] {
  if (!current || !leaf || leaf.scanId !== current.scanId || leaf.id === current.id) return [];
  const at = leaf.ancestors.findIndex((a) => a.id === current.id);
  if (at < 0) return [];
  return [
    ...leaf.ancestors.slice(at + 1).map((a) => ({ id: a.id, name: safeText(a.name), isDir: true })),
    { id: leaf.id, name: safeText(leaf.name), isDir: leaf.kind === Kind.Dir },
  ];
}

export function stepIndex(steps: readonly TrailStep[], id: number | null): number {
  return id === null ? -1 : steps.findIndex((s) => s.id === id);
}

export interface TrailState {
  aggregate?: { parent: NodeInfo | null } | null;
  current: NodeInfo | null;
  layout: TreemapLayout | null;
  selection: number | null;
  selectionInfo: NodeInfo | null;
  trail: NodeInfo | null;
  hover: { id: number; slot: number; source: "map" | "list" } | null;
  hoverInfo: NodeInfo | null;
}

/** What Up selects, and the trail to keep (null: keep the trail as it is). */
export interface Widen {
  id: number;
  trail: NodeInfo | null;
}

/**
 * Up: the folder above the selection on the trail. With no selection, the
 * folder that holds the block under the pointer, and that block starts the
 * trail. Null when the folder above is the shown folder itself.
 */
export function widenTarget(state: TrailState): Widen | null {
  const { current, selection, hover, hoverInfo, layout } = state;
  if (!current) return null;
  if (state.aggregate) {
    const parent = state.aggregate.parent;
    return parent && parent.id !== current.id ? { id: parent.id, trail: parent } : null;
  }
  if (selection !== null) {
    const steps = trailSteps(current, state.trail);
    const i = stepIndex(steps, selection);
    if (i > 0) return { id: steps[i - 1]!.id, trail: null };
    if (i === 0) return null;
    const info = state.selectionInfo?.id === selection ? state.selectionInfo : null;
    const up = trailSteps(current, info);
    return up.length > 1 ? { id: up[up.length - 2]!.id, trail: info } : null;
  }
  if (!hover || hover.source !== "map" || !layout || hover.slot <= 0 || hover.slot >= layout.count || !hoverInfo) return null;
  // A block of small items stands for its folder: Up selects that folder.
  if (layout.kind[hover.slot] === Kind.Other) {
    return hoverInfo.id === layout.id[layout.parent[hover.slot]!] && hoverInfo.id !== current.id ? { id: hoverInfo.id, trail: hoverInfo } : null;
  }
  if (hoverInfo.id !== hover.id) return null;
  const steps = trailSteps(current, hoverInfo);
  return steps.length > 1 ? { id: steps[steps.length - 2]!.id, trail: hoverInfo } : null;
}

/** Down: the next folder or item below the selection on the trail, toward the item clicked first. */
export function narrowTarget(state: Pick<TrailState, "current" | "selection" | "trail">): number | null {
  const steps = trailSteps(state.current, state.trail);
  const i = stepIndex(steps, state.selection);
  return i >= 0 && i + 1 < steps.length ? steps[i + 1]!.id : null;
}
