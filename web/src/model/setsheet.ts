import type { SetView } from "../api/set.ts";
import { canReview, type ScanStatus } from "../api/types.ts";
import type { SetMapView, Sheet } from "../state/app-state.ts";
import type { TreemapLayout } from "./layout.ts";

/** The node id of the scan root. */
export const ROOT_ID = 0;

/** The map sheet II shows: only the set needs review enabled; else the scan root. */
export function setMapView(state: { setView: SetMapView; status: Pick<ScanStatus, "deleteEnabled" | "reviewEnabled"> | null }): SetMapView {
  return state.setView === "only" && canReview(state.status) ? "only" : "disk";
}

/** The revision of the set the page knows: of the set view, else of the status. */
export function knownSetRevision(state: { deleteSet: SetView | null; status: Pick<ScanStatus, "set"> | null }): number | null {
  return state.deleteSet?.revision ?? state.status?.set?.revision ?? null;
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
  state: { sheet: Sheet; layout: TreemapLayout | null; setView: SetMapView; status: Pick<ScanStatus, "deleteEnabled" | "reviewEnabled"> | null },
  last: SetLook,
): SetLook {
  const layout = state.layout;
  if (state.sheet !== "set" || !layout || layout.rootId !== ROOT_ID) return null;
  if (layout.set) return "only";
  return setMapView(state) === "disk" || last === "disk" ? "disk" : null;
}
