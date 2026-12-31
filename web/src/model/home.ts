import { formatSize, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { hostName, removalPending, type AppState } from "../state/app-state.ts";
import { nativePath } from "./platform.ts";

export interface Place {
  name: string;
  path: string;
  kind: "home" | "drive" | "folder";
}

export interface Places {
  generation: number;
  places: Place[];
  recent: Place[];
  busy?: boolean;
  error?: "open" | "clear";
}

function isPlace(item: unknown): item is Place {
  if (!item || typeof item !== "object") return false;
  const p = item as Partial<Place>;
  return typeof p.name === "string" && typeof p.path === "string" && !!p.path &&
    (p.kind === "drive" || p.kind === "folder" || p.kind === "home");
}

/** Treat a malformed snapshot as a whole. Filtering entries could change the native index of a folder. */
export function isNewPlaces(value: unknown, generation: number): value is Places {
  if (!value || typeof value !== "object") return false;
  const s = value as Partial<Places>;
  return Number.isSafeInteger(s.generation) && s.generation! > generation &&
    Array.isArray(s.places) && s.places.every(isPlace) && Array.isArray(s.recent) && s.recent.every(isPlace) &&
    (s.busy === undefined || typeof s.busy === "boolean") &&
    (s.error === undefined || s.error === "open" || s.error === "clear");
}

/** A desktop focus request can arrive on the map as well as on Home. */
export function canLeaveMap(state: AppState): boolean {
  return state.phase !== "no-token" && !removalPending(state) && state.pendingMarks === 0 &&
    !state.driveReview && !state.hostDialog && !state.matchesOpen && !state.commandsOpen && !state.menu;
}

/** The shell also checks this flag before retiring the previous helper. A busy handover is still safe. */
export function switchSafe(state: AppState): boolean {
  return state.homeOpen && canLeaveMap(state);
}

/** The shell checks a replacement page before showing it. Initial launch
 * always shows the page, including its access error and Rescan action. */
export function homeState(status: AppState["status"]): "waiting" | "ready" | "failed" {
  if (!status) return "waiting";
  if (status.ready || status.state === "scanning" || status.state === "ready") return "ready";
  return "failed";
}

export function currentScan(state: AppState): { label: string; path: string; summary: string } {
  const { status } = state;
  const host = hostName(state);
  const path = status?.rootPath || state.remote?.path || "";
  const label = host ? `Current scan · ${safeText(host)}` : "Current scan";
  const progress = status?.scanning ?? status?.ready;
  const detail = [];
  if (status?.state === "scanning") detail.push("Scanning…");
  if (status?.state === "failed") detail.push("Scan failed");
  if (status?.state === "cancelled") detail.push("Scan stopped");
  if (progress) detail.push(formatSize(progress.allocated), plural(progress.files, "file", "files"));
  return { label, path: safeText(nativePath(path, status)) || "Atlas Maior", summary: detail.join(" · ") };
}

export function placesNotice(state: AppState, places: Places | null): string {
  if (removalPending(state)) return "Wait for deletion to finish before opening another folder.";
  if (state.pendingMarks) return "Saving marks…";
  if (places?.busy) return "Opening…";
  if (places?.error === "open") return "Couldn’t open that folder. Your current scan is still here.";
  if (places?.error === "clear") return "Couldn’t clear recent folders.";
  return "";
}
