import { canReview, Kind, type NodeInfo } from "../api/types.ts";
import { removalPending, type AppState, type DriveReview } from "../state/app-state.ts";
import { placeState } from "./setstate.ts";

// A protection message alone never authorizes a review. Only the local server
// can verify the folder, its identity and its owner.
export function reviewableDriveFolder(state: AppState, node: NodeInfo): boolean {
  const { status, deleteSet } = state;
  return node.canReviewOwner === true && !node.deletable && !!node.protected && !node.notEntered &&
    state.tree === null && !state.remote && status?.system === "Windows" && !status.remote &&
    status.state === "ready" && state.phase === "ready" && canReview(status) &&
    node.scanId === status.scanId && node.scanId === deleteSet?.scanId &&
    (!status.set || status.set.revision <= deleteSet.revision) &&
    node.kind === Kind.Dir && node.ancestors.length === 1 && /^[A-Za-z]:\/$/.test(status.rootPath) &&
    node.path === status.rootPath + node.name && !!node.name && !/[\\/\0]/.test(node.name) &&
    node.name !== "." && node.name !== ".." && placeState(deleteSet, node.path).sign === "none";
}

/** Only the folder that opened the map menu can supply its labelled review action. */
export function chainReviewFolder(state: AppState): NodeInfo | null {
  const { menu } = state;
  if (menu?.kind !== "chain" || !menu.info || menu.info.id !== menu.itemId ||
      menu.info.ancestors[0]?.id !== state.current?.id || state.sheet !== "disk" ||
      state.homeOpen || state.switchingRoot || state.pendingMarks || state.error || removalPending(state)) return null;
  return reviewableDriveFolder(state, menu.info) ? menu.info : null;
}

export function driveReviewTarget(state: AppState): DriveReview | null {
  const { selectionInfo: node, deleteSet, status } = state;
  if (!node || !deleteSet || !status || state.selection !== node.id || state.aggregate ||
      state.sheet !== "disk" || !state.panelOpen || state.homeOpen || state.switchingRoot ||
      state.error || state.menu || state.commandsOpen || state.hostDialog || state.matchesOpen ||
      state.pendingMarks || removalPending(state) || !reviewableDriveFolder(state, node)) return null;
  return { id: node.id, path: node.path, scanId: node.scanId, revision: deleteSet.revision, deleteEnabled: status.deleteEnabled };
}

export function currentDriveReview(state: AppState, review: DriveReview): boolean {
  const target = driveReviewTarget(state);
  return !!target && target.id === review.id && target.path === review.path && target.scanId === review.scanId &&
    target.revision === review.revision && target.deleteEnabled === review.deleteEnabled;
}
