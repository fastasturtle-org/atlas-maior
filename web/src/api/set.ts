import { toCauses, type DeleteState, type ErrorCounts, type WireCauses } from "./types.ts";

/** An item inside a place of the set that the delete leaves; null id: not in the current tree. */
export interface SetKept {
  entry: number;
  path: string;
  id: number | null;
  allocated: number;
  files: number;
  /** Why the disk check of the item fails now (only from a view asked with check); its place is skipped then. */
  changed: string | null;
  /** Why the delete cannot tell which item this path names; its place is skipped then. */
  unsure: string | null;
}

/** A place of the set. Sizes leave out the kept items; a place that is gone has id null and no size. */
export interface SetMember {
  entry: number;
  path: string;
  id: number | null;
  /** The current item can be opened on Disk but is outside the active marks. */
  pausedId?: number;
  isDir: boolean;
  allocated: number;
  files: number;
  keptAllocated: number;
  /** Why this mark is paused or, with check, why the disk check failed. */
  changed: string | null;
  kept: SetKept[];
  ownerReviewed?: boolean;
  /** The rule of the place at its path, from the rules result of the tree; null without one. */
  rule?: MemberRule | null;
}

export interface MemberRule {
  id: string;
  title: string;
  untitled?: boolean;
}

/** The delete set of the scan root, largest place first, gone places last. */
export interface SetView {
  scanId: number | null;
  revision: number;
  places: number;
  present: number;
  allocated: number;
  files: number;
  kept: number;
  hardLinks?: boolean;
  members: SetMember[];
  /** Places of the saved set that the server left out at its start, and why; until the set changes. */
  warnings: string[];
}

export interface SetSummary {
  revision: number;
  places: number;
}

/** added, kept: the set changed; present: it was there; inside: a place of the set holds it already. */
export type SetResult = "added" | "kept" | "present" | "inside";

export interface SetEdit {
  result: SetResult;
  /** Places of the set that the added folder holds; they left the set. */
  absorbed: number;
  revision: number;
}

export type MemberState = "waiting" | "removing" | "removed" | "skipped" | "failed" | "not_reached";

export interface MemberProgress {
  path: string;
  state: MemberState;
  /** Why a place was skipped (it changed since the scan). */
  reason: string | null;
  estimate: { files: number; bytes: number };
  removed: { files: number; bytes: number };
  /** Entries (files and folders) that could not be removed. */
  errors: number;
  causes?: ErrorCounts | null;
  messages: string[];
}

export interface SetDeleteProgress {
  state: DeleteState;
  attempt?: number;
  busy?: boolean;
  scanId: number | null;
  total: { places: number; files: number; bytes: number };
  removed: { files: number; bytes: number };
  /** Index in members of the place that is being removed. */
  current: number | null;
  members: MemberProgress[];
  errors: number;
  causes?: ErrorCounts | null;
  /** Why the job failed as a whole: the server failed before or after the removal started. */
  problem: string | null;
  /** A separate failure to record the result. The diagnostic can contain private paths. */
  logError?: string | null;
  /** After a delete without errors: the new tree. */
  result: { scanId: number } | null;
  rescan: boolean;
  elapsedMs: number;
}

export interface WireSetView {
  scan_id: number | null;
  revision: number;
  places: number;
  present: number;
  allocated: number;
  files: number;
  kept: number;
  hard_links?: boolean;
  members: {
    entry: number;
    path: string;
    id: number | null;
    paused_id?: number;
    kind: number | null;
    allocated: number;
    files: number;
    kept_allocated: number;
    changed: string | null;
    owner_reviewed?: boolean;
    kept: { entry: number; path: string; id: number | null; allocated: number; files: number; changed?: string | null; unsure?: string | null }[];
    rule?: { id: string; title: string; untitled?: boolean } | null;
  }[];
  warnings?: string[];
}

export interface WireSetDeleteProgress {
  state: DeleteState;
  attempt?: number;
  busy?: boolean;
  scan_id: number | null;
  total: { places: number; files: number; bytes: number };
  removed: { files: number; bytes: number };
  current: number | null;
  members: {
    path: string;
    state: MemberState;
    reason: string | null;
    estimate: { files: number; bytes: number };
    removed: { files: number; bytes: number };
    errors: number;
    causes?: WireCauses | null;
    messages: string[];
  }[];
  errors: number;
  causes?: WireCauses | null;
  problem?: string | null;
  log_error?: string | null;
  result: { scan_id: number } | null;
  rescan: boolean;
  elapsed_ms: number;
}

export function toSetView(w: WireSetView): SetView {
  return {
    scanId: w.scan_id,
    revision: w.revision,
    places: w.places,
    present: w.present,
    allocated: w.allocated,
    files: w.files,
    kept: w.kept,
    ...(w.hard_links === true ? { hardLinks: true } : {}),
    members: w.members.map((m) => ({
      entry: m.entry,
      path: m.path,
      id: m.id,
      ...(m.paused_id != null ? { pausedId: m.paused_id } : {}),
      isDir: m.kind === 1,
      allocated: m.allocated,
      files: m.files,
      keptAllocated: m.kept_allocated,
      changed: m.changed,
      ...(m.owner_reviewed === true ? { ownerReviewed: true } : {}),
      kept: m.kept.map((k) => ({ entry: k.entry, path: k.path, id: k.id, allocated: k.allocated, files: k.files, changed: k.changed ?? null, unsure: k.unsure ?? null })),
      rule: m.rule ? { id: m.rule.id, title: m.rule.title, ...(m.rule.untitled ? { untitled: true } : {}) } : null,
    })),
    warnings: [...(w.warnings ?? [])],
  };
}

export function toSetDeleteProgress(w: WireSetDeleteProgress): SetDeleteProgress {
  return {
    state: w.state,
    attempt: w.attempt,
    busy: w.busy,
    scanId: w.scan_id,
    total: { ...w.total },
    removed: { ...w.removed },
    current: w.current,
    members: w.members.map((m) => ({
      path: m.path,
      state: m.state,
      reason: m.reason,
      estimate: { ...m.estimate },
      removed: { ...m.removed },
      errors: m.errors,
      causes: toCauses(m.causes),
      messages: [...m.messages],
    })),
    errors: w.errors,
    causes: toCauses(w.causes),
    problem: w.problem ?? null,
    logError: w.log_error ?? null,
    result: w.result && { scanId: w.result.scan_id },
    rescan: w.rescan,
    elapsedMs: w.elapsed_ms,
  };
}
