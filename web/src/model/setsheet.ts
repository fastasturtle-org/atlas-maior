import type { SetView } from "../api/set.ts";
import { canReview, type ScanStatus } from "../api/types.ts";
import type { AppState, SetMapView, Sheet } from "../state/app-state.ts";
import type { TreemapLayout } from "./layout.ts";

/** The node id of the scan root. */
export const ROOT_ID = 0;

interface SetMapState {
  setView: SetMapView;
  status: Pick<ScanStatus, "deleteEnabled" | "reviewEnabled"> | null;
  reviewError?: string | null;
}

/** Fall back to the scan root until the review file can be read again. */
export function setMapView(state: SetMapState): SetMapView {
  return state.setView === "only" && canReview(state.status) && !state.reviewError ? "only" : "disk";
}

/** The newest revision known from a list or a status. Either reply can overtake the other. */
export function knownSetRevision(state: { deleteSet: SetView | null; status: Pick<ScanStatus, "set"> | null }): number | null {
  const list = state.deleteSet?.revision;
  const status = state.status?.set?.revision;
  return list !== undefined && status !== undefined ? Math.max(list, status) : list ?? status ?? null;
}

/** The rectangles of Only the marked must describe exactly the list shown beside them. */
export function staleSetMap(state: AppState): boolean {
  if (state.sheet !== "set" || !state.current) return false;
  const { layout, deleteSet } = state;
  if (setMapView(state) !== "only") return !!layout?.set;
  return !layout?.set || !deleteSet || layout.scanId !== deleteSet.scanId ||
    layout.set.revision !== deleteSet.revision || layout.set.revision !== knownSetRevision(state);
}

/**
 * The layout is a map of sheet II for the view: the scan root of the scan
 * `scanId`; for only the set, of the known revision of the set or a newer one.
 */
export function isSetMapFor(
  layout: TreemapLayout | null,
  view: SetMapView,
  scanId: number | null,
  revision: number | null,
): layout is TreemapLayout {
  if (!layout || layout.scanId !== scanId || layout.rootId !== ROOT_ID) return false;
  if (view === "disk") return layout.set === null;
  return layout.set !== null && revision !== null && layout.set.revision >= revision;
}

/**
 * How the map draws its layout: "disk" veils all but the set on the scan
 * root, "only" draws a map of only the set, null is the plain map of sheet I.
 * A map of the root on sheet II keeps the veil it had while the map of only
 * the set is on its way, so a change of view fades once.
 */
export type SetLook = "disk" | "only" | null;

export function setLook(
  state: SetMapState & { sheet: Sheet; layout: TreemapLayout | null },
  last: SetLook,
): SetLook {
  const layout = state.layout;
  if (state.sheet !== "set" || state.reviewError || !layout || layout.rootId !== ROOT_ID) return null;
  if (layout.set) return "only";
  return setMapView(state) === "disk" || last === "disk" ? "disk" : null;
}
