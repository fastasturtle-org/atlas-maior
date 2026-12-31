import type { MemberProgress, SetDeleteProgress, SetMember } from "../api/set.ts";
import { canReview, Kind, type ErrorCounts, type NodeInfo, type ScanStatus } from "../api/types.ts";
import { scannerSystem } from "../model/platform.ts";
import { formatCount, formatFigure, plural } from "../format/format.ts";
import { safeText } from "../format/names.ts";
import { capital, hasPausedMarks, moveWords, placeState, setMove, stateWords, type PlaceState, type SetMove, type SetSign } from "../model/setstate.ts";
import { canDeleteSet, hostName, removalPending, type AppState, type SetDeletion } from "../state/app-state.ts";
import { confirmText } from "../model/hosts.ts";
import { shownPlace } from "./placemodel.ts";

export const REVIEW_ONLY_TEXT = "Review only. File deletion is off for this session.";
export const PAUSED_MARKS_TEXT = "Review or unmark paused items before deleting.";
export const DELETE_OFF_TEXT = "Delete is off. Start the server with --allow-delete to mark and delete.";

export function reviewUnavailable(status: ScanStatus | null): string {
  return status?.remote ? "View only. Marking and deletion are off for this host." : DELETE_OFF_TEXT;
}

/** The one notice of every try to change the marks while a delete runs. */
export const WAIT_TEXT = "Wait for the delete to finish to mark items.";
/** The notice of a try to start a delete while one runs. */
export const WAIT_DELETE_TEXT = "Wait for the delete to finish.";
/** The second column of a command that waits for a running delete. */
export const AFTER_DELETE = "after the delete";
export const EMPTY_SET_TEXT = "Nothing is marked to delete. Press M on a file or folder, or Shift-click it on the map.";

/** A place this large, or with this many files, gets a warning in the review. */
export const LARGE_BYTES = 10e9;
export const MANY_FILES = 100_000;

export type { SetSign };

/** Nodes have a reason. A refused mark can include the server's full sentence. */
export function markReason(message: string): string {
  const reason = safeText(message)
    .replace(/ cannot be deleted\.?$/, "")
    .replace(/^(a|an|the) /, "")
    .replace(/^folder owned by /, "owned by ")
    .replace(/ at the root of the drive$/, " at the drive root");
  return capital(reason);
}

export function markRefusal(path: string, reason: string): string {
  return `Cannot mark ${safeText(path)} · ${markReason(reason)}`;
}

/** The toggle "In the delete set" of the place block. */
export interface SetToggle {
  /** The place may be marked, or is marked already. */
  show: boolean;
  sign: SetSign;
  /** A folder outside the set that holds places of the set. */
  inside: boolean;
  /** What a press does now, by the state of the place. */
  move: SetMove["kind"];
  /** A delete runs: the toggle shows, but is off. */
  off: boolean;
  pressed: boolean;
  label: string;
  title: string;
}

/** The state of a node in the delete set, from its path. */
export function nodeState(state: AppState, info: NodeInfo | null): PlaceState {
  return placeState(canReview(state.status) ? state.deleteSet : null, info?.path ?? "");
}

export function setToggleModel(state: AppState, info: NodeInfo | null = shownPlace(state)): SetToggle {
  const place = nodeState(state, info);
  const move = setMove(place);
  const reviewOnly = !state.status?.deleteEnabled && !!info && info.ancestors.length > 0 && !info.protected;
  const show = canReview(state.status) && !!state.deleteSet && !!info && (info.deletable || reviewOnly || place.sign !== "none");
  const name = info ? safeText(info.name) : "";
  const words = capital(stateWords(place));
  const does = moveWords(move, name);
  const off = removalPending(state);
  const pressed = place.sign === "in" || place.sign === "through";
  const folder = move.kind === "unkeep" && info?.kind === Kind.Dir;
  const label = move.kind === "under-kept" ? "Folder excluded" : folder ? "Include folder" : pressed ? "Marked to delete" : "Mark to delete";
  const title = off ? `${words}. ${WAIT_TEXT}` : move.kind === "under-kept" ? "Show which folder is excluded (M)"
    : folder ? `Include the entire ${name} folder in To delete (M)` : `${words}. ${does} (M)`;
  return { show, sign: place.sign, inside: place.inside !== null, move: move.kind, off, pressed, label, title };
}

/** The node the set keys and buttons act on: the selection, or the shown folder when nothing is selected. */
export function setTarget(state: AppState): number | null {
  return state.aggregate ? null : state.selection ?? state.current?.id ?? null;
}

/** The words of the set toggle for a node, as the menus offer it; null when there is none. */
export function setMoveWords(state: AppState, info: NodeInfo | null): string | null {
  const toggle = setToggleModel(state, info);
  if (!toggle.show || !info) return null;
  return moveWords(setMove(nodeState(state, info)), safeText(info.name));
}

/** One row of the review. */
export interface ReviewRow {
  entry: number;
  /** The folder that holds the place, and its name. */
  folder: string;
  name: string;
  size: string;
  /** "80,110 files"; empty for a gone place. */
  files: string;
  gone: boolean;
  warnings: string[];
  kept: { entry: number; path: string; size: string; gone: boolean; warning: string | null }[];
}

export interface ReviewModel {
  /** Review is off. The sheet has no actions. */
  off: boolean;
  heading: string;
  rows: ReviewRow[];
  /** "Deletes 12.4 GB, 3,456 files. 1 kept item stays." */
  summary: string;
  /** Places of the saved set that the server left out, and why. */
  warnings: string[];
  canDelete: boolean;
  canEdit: boolean;
  /** The state of the delete of the set, when one was started from this review. */
  phase: ReviewPhase | null;
}

export interface ReviewPhase {
  tone: "quiet" | "error";
  text: string;
  /** Places of the result: removed, skipped with the reason, failed with the first messages. */
  lines: { path: string; text: string; tone: "quiet" | "error" }[];
}

export function reviewModel(state: AppState): ReviewModel {
  const set = state.deleteSet;
  const paused = hasPausedMarks(set);
  const runs = removalPending(state);
  const root = state.status?.rootPath ?? "";
  const rows = (set?.members ?? []).map((m) => reviewRow(m, root));
  const present = set?.present ?? 0;
  // A kept item that left the tree keeps nothing.
  const kept = (set?.members ?? []).reduce((sum, m) => sum + (m.id === null ? 0 : m.kept.filter((k) => k.id !== null).length), 0);
  const off = state.status !== null && !canReview(state.status);
  const summary = off
    ? reviewUnavailable(state.status)
    : state.status?.deleteEnabled === false
      ? REVIEW_ONLY_TEXT
      : present === 0
        ? set && set.places > 0
          ? "No marked item is in the last scan."
          : EMPTY_SET_TEXT
        : `Deletes ${formatFigure(set!.allocated)}, ${plural(set!.files, "file", "files")}, in ${plural(present, "item", "items")}.` +
          (kept > 0 ? ` ${plural(kept, "excluded item stays", "excluded items stay")}.` : "");
  return {
    off,
    heading: root ? `To delete in ${safeText(root)}` : "To delete",
    rows,
    summary: paused ? PAUSED_MARKS_TEXT : summary,
    warnings: (set?.warnings ?? []).map(safeText),
    canDelete: canDeleteSet(state),
    canEdit: !off && !runs,
    phase: state.setDeletion ? reviewPhase(state.setDeletion, root, hostName(state)) : null,
  };
}

/** The server already supplies the affected name, reason and next action. */
export function changeWarning(reason: string): string {
  const text = safeText(reason).trimEnd();
  return /[.!?]$/.test(text) ? text : text + ".";
}

/** Paths in the rows start below the scan root, which the heading names. */
function reviewRow(m: SetMember, root: string): ReviewRow {
  const paused = m.pausedId !== undefined;
  const gone = m.id === null && !paused;
  const warnings: string[] = [];
  const keptChanged = m.kept.some((k) => k.changed);
  const keptUnsure = !gone && m.kept.some((k) => k.unsure);
  if (gone) warnings.push("Gone: not in the last scan, so it is skipped.");
  if (paused) warnings.push(safeText(m.changed ?? PAUSED_MARKS_TEXT));
  else if (keptUnsure) warnings.push("An excluded item here cannot be checked safely, so this folder is skipped. To delete it whole, use Mark to delete on that item.");
  else if (keptChanged) warnings.push("An excluded item below changed on disk, so this folder is skipped. Use Mark to delete on that item, or rescan.");
  else if (m.changed) warnings.push(changeWarning(m.changed));
  if (!paused && !gone && m.kept.some((k) => k.id === null)) {
    warnings.push("An excluded item is not in the last scan: all the rest of this folder will be deleted.");
  }
  if (!gone && m.allocated >= LARGE_BYTES) warnings.push("Very large.");
  if (!gone && m.files >= MANY_FILES) warnings.push(`Many files: ${formatCount(m.files)}.`);
  const cut = m.path.lastIndexOf("/");
  return {
    entry: m.entry,
    folder: belowRoot(cut > 0 ? m.path.slice(0, cut + 1) : "/", root),
    name: safeText(m.path.slice(cut + 1)) + (m.isDir ? "/" : ""),
    size: paused ? "Paused" : gone ? "–" : formatFigure(m.allocated),
    files: gone || paused ? "" : plural(m.files, "file", "files"),
    gone,
    warnings,
    kept: m.kept.map((k) => ({
      entry: k.entry,
      path: belowRoot(k.path, m.path),
      size: k.id === null ? "–" : formatFigure(k.allocated),
      gone: k.id === null,
      warning:
        !gone && k.unsure
          ? `${sentence(safeText(k.unsure))}.`
          : k.changed
            ? `${sentence(safeText(k.changed))}.`
            : k.id === null && !gone && !paused
              ? "Not in the last scan: nothing to exclude."
              : null,
    })),
  };
}

function sentence(text: string): string {
  return text.charAt(0).toUpperCase() + text.slice(1);
}

/** Below the scan root, as the rows of the review name places. */
function belowRoot(path: string, root: string): string {
  const prefix = root.endsWith("/") ? root : `${root}/`;
  return safeText(root && path.startsWith(prefix) ? path.slice(prefix.length) : path);
}

export function reviewPhase(d: SetDeletion, root = "", host: string | null = null): ReviewPhase {
  const p = d.progress;
  const quiet = (text: string): ReviewPhase => ({ tone: "quiet", text, lines: [] });
  switch (d.phase) {
    case "asking":
    case "confirming":
      return quiet(confirmText(host));
    case "checking":
      return quiet("Checking deletion status…");
    case "unknown":
      return { tone: "error", text: "Deletion status unknown. Rescan and review the list before trying again.", lines: [] };
    case "removing": {
      if (!p) return quiet("Deleting…");
      const done = p.members.filter((m) => m.state === "removed" || m.state === "skipped" || m.state === "failed").length;
      const now = p.current !== null ? p.members[p.current]?.path : undefined;
      return quiet(
        `Deleting item ${Math.min(done + 1, p.total.places)} of ${p.total.places}: ` +
          `${formatCount(p.removed.files)} of ${plural(p.total.files, "file", "files")}, ` +
          `${formatFigure(p.removed.bytes)} of ${formatFigure(p.total.bytes)}` +
          (now ? ` · now ${belowRoot(now, root)}` : ""),
      );
    }
    case "cancelled":
      return quiet("Cancelled. Nothing was deleted.");
    case "refused":
      return { tone: "error", text: `Not deleted: ${safeText(d.message ?? "the server refused.")}`, lines: [] };
    case "done":
    case "failed":
      return resultPhase(d, root);
  }
}

function resultPhase(d: SetDeletion, root: string): ReviewPhase {
  const o = deleteOutcome(d, root);
  if (!o) return { tone: "error", text: safeText(d.message ?? "Deleting ended."), lines: [] };
  return { tone: o.tone, text: outcomeText(o), lines: [] };
}

/** The whole result in one text, for the status line and the title of tab II. */
export function outcomeText(o: DeleteOutcome): string {
  const part = o.part && o.counts.length > 0 ? `${o.part} ${o.counts.join(", ")}.` : o.part;
  return [o.head, part, ...o.notes].filter((t) => t !== null).join(" ");
}

/** A cause in one sentence: the words, the words of the system, and how many errors say it. */
export function causeLine(c: ErrorCause, sampled: number, errors: number, only: boolean): string {
  const named = c.words.toLowerCase().includes(c.system.toLowerCase()) ? c.words : `${c.words} (“${c.system}”)`;
  if (sampled >= errors) return only ? `Why: ${named}.` : `${named}: ${formatCount(c.count)}.`;
  const share = c.count === sampled ? `each of the first ${formatCount(sampled)} errors` : `${formatCount(c.count)} of the first ${formatCount(sampled)} errors`;
  return only ? `Why: ${named}, in ${share}.` : `${named}: ${share}.`;
}

/** One cause of the errors of a delete, in plain words, from the messages of the server. */
export interface ErrorCause {
  /** "read-only folders or files" */
  words: string;
  /** The words of the system, as in the messages: "Permission denied". */
  system: string;
  /** How many of the messages name it. */
  count: number;
  /** Up to three paths of the messages, below the scan root. */
  examples: string[];
}

/** What a finished delete did, for the top of the list of sheet II. */
export interface DeleteOutcome {
  tone: "quiet" | "error";
  /** "Deleted 13 items, 303 GB." */
  head: string;
  /** "1 item was deleted in part. 202,272 files or folders are left:"; the counts follow it. */
  part: string | null;
  /** The errors by cause from the server, one line each: "202,260 locked". Empty with one cause (it ends the part line) or without counts. */
  counts: string[];
  /** What to do: "Delete tries again." and, for locked files, how to unlock them. */
  todo: string | null;
  /** The rest of what is left, and what comes next, one sentence each. */
  notes: string[];
  /** With the counts of the server: up to three messages as "path · cause", behind one "Examples". */
  examples: string[];
  /** Without the counts (an older server): the causes from the messages, each with its examples. */
  causes: ErrorCause[];
  /** The causes come from this many messages (the server keeps the first 20 of each item); all of them when equal to errors. */
  sampled: number;
  errors: number;
  /** The tag of each item that is left, by its path: "left from the last delete · 40.9 GB". */
  left: Map<string, string>;
  /** The short sum of tab II: "1 left", or "deleted". */
  sum: string;
}

/** The causes the server names, most specific first, in plain words. */
const CAUSES: readonly [RegExp, string][] = [
  [/^permission denied: its folder belongs to another user/i, "files in folders of another user"],
  [/^its folder is locked/i, "files in locked folders"],
  [/^locked\b/i, "locked files or folders"],
  [/^permission denied, also with write permission/i, "files that macOS protects"],
  [/^operation not permitted/i, "files that macOS protects"],
  [/^permission denied/i, "files without permission to delete them"],
  [/^read-only file system/i, "a disk that is read-only"],
  [/^(resource|text file) busy/i, "files in use by a program"],
  [/^directory not empty/i, "folders that got new files meanwhile"],
  [/^no such file or directory/i, "items that were gone already"],
  [/^a mount point or another volume/i, "another disk inside a folder"],
  [/^changed while it was removed/i, "items that changed meanwhile"],
];

/** A message "path: why" split at the first ": " that starts a known cause (a path or a cause may hold ": " too), else at the last one. */
function splitMessage(m: string): { path: string; why: string } {
  for (let at = m.indexOf(": "); at > 0; at = m.indexOf(": ", at + 2)) {
    const why = m.slice(at + 2);
    if (CAUSES.some(([re]) => re.test(why))) return { path: m.slice(0, at), why };
  }
  const cut = m.lastIndexOf(": ");
  return cut > 0 ? { path: m.slice(0, cut), why: m.slice(cut + 2) } : { path: "", why: m };
}

/** The messages "path: why" grouped by cause, the most common first. */
export function errorCauses(messages: readonly string[], root = ""): ErrorCause[] {
  const by = new Map<string, ErrorCause>();
  for (const m of messages) {
    const split = splitMessage(m);
    const path = split.path;
    // "; left as it is" says what the server did, not why.
    const system = split.why.replace(/; left as it is$/, "").trim();
    const known = CAUSES.find(([re]) => re.test(system));
    const key = known ? known[1] : system.toLowerCase();
    let c = by.get(key);
    if (!c) {
      c = { words: known ? known[1] : safeText(system), system: safeText(system), count: 0, examples: [] };
      by.set(key, c);
    }
    c.count++;
    if (path && c.examples.length < 3) c.examples.push(belowRoot(path, root));
  }
  return [...by.values()].sort((a, b) => b.count - a.count);
}

function itemCount(n: number, verb: string): string {
  return `${plural(n, "item", "items")} ${n === 1 ? "was" : "were"} ${verb}`;
}

/** The plain words of the causes that the server counts; denied gets the detail of its messages when they all agree. */
function countLines(c: ErrorCounts, messages: readonly string[]): { words: string; count: number }[] {
  const denied = new Set(
    messages
      .map((m) => splitMessage(m).why.replace(/; left as it is$/, ""))
      .filter((why) => /^permission denied/i.test(why))
      .map((why) => (/another user/i.test(why) ? " (folders of another user)" : /also with write permission/i.test(why) ? " (protected by macOS)" : "")),
  );
  const detail = denied.size === 1 ? [...denied][0]! : "";
  return [
    { words: "locked", count: c.locked },
    { words: `without permission${detail}`, count: c.denied },
    { words: "for other reasons", count: c.other },
  ].filter((l) => l.count > 0);
}

/**
 * What a finished delete did and what is left, or null while none ended (or
 * without its progress). `scanning`: the scan that the delete started runs
 * now, so the page says why the map changes.
 */
export function deleteOutcome(d: SetDeletion | null, root = "", scanning = false, status?: ScanStatus | null): DeleteOutcome | null {
  if (!d || (d.phase !== "done" && d.phase !== "failed") || !d.progress) return null;
  const p = d.progress;
  const by = (state: string) => p.members.filter((m) => m.state === state);
  const removed = by("removed");
  const failed = by("failed");
  const skipped = by("skipped");
  const missed = by("not_reached");
  const bytes = removed.reduce((sum, m) => sum + m.removed.bytes, 0);
  const head = removed.length > 0 ? `Deleted ${plural(removed.length, "item", "items")}, ${formatFigure(bytes)}.` : failed.length > 0 ? "No item was deleted whole." : "Nothing was deleted.";
  const notes: string[] = [];
  const leftFiles = (m: MemberProgress) => Math.max(0, m.estimate.files - m.removed.files);
  const leftBytes = (m: MemberProgress) => Math.max(0, m.estimate.bytes - m.removed.bytes);
  const messages = failed.flatMap((m) => m.messages);
  const errors = failed.reduce((sum, m) => sum + m.errors, 0);
  // The counts of the server, when every item deleted in part has them.
  const known = failed.length > 0 && failed.every((m) => m.causes);
  const total: ErrorCounts = { denied: 0, locked: 0, other: 0 };
  for (const m of failed) {
    total.denied += m.causes?.denied ?? 0;
    total.locked += m.causes?.locked ?? 0;
    total.other += m.causes?.other ?? 0;
  }
  let part: string | null = null;
  let counts: string[] = [];
  if (failed.length > 0 && known && errors > 0) {
    const lines = countLines(total, messages);
    const what = `${itemCount(failed.length, "deleted in part")}. ${formatCount(errors)} ${errors === 1 ? "file or folder is" : "files or folders are"} left`;
    if (lines.length === 1 && lines[0]!.words !== "for other reasons") part = `${what}: ${lines[0]!.words}.`;
    else {
      part = `${what}:`;
      counts = lines.map((l) => `${formatCount(l.count)} ${l.words}`);
    }
  } else if (failed.length > 0) {
    const files = failed.reduce((sum, m) => sum + leftFiles(m), 0);
    part = `${itemCount(failed.length, "deleted in part")}: ${plural(files, "file", "files")} could not be deleted.`;
  }
  if (skipped.length === 1) notes.push(`1 item was skipped: ${safeText(skipped[0]!.reason ?? "it changed since the scan")}.`.replace(/\.\.$/, "."));
  else if (skipped.length > 1) notes.push(`${itemCount(skipped.length, "skipped")}: they changed since the scan.`);
  if (missed.length > 0) notes.push(`${itemCount(missed.length, "not reached")}.`);
  if (p.problem) notes.push(`Deleting stopped: ${safeText(p.problem)}.`);
  const anyLeft = failed.length + skipped.length + missed.length > 0;
  const locked = known ? total.locked > 0 : messages.some((m) => /^(its folder is )?locked\b/i.test(splitMessage(m).why));
  const mac = scannerSystem(status, root) === "macOS" && !status?.remote;
  const lockedHint = mac ? " Locked files: unlock them first (Finder, Get Info, Locked)." : " Check whether another app is using the locked files.";
  const todo = anyLeft ? `Delete tries again.${locked ? lockedHint : ""}` : null;
  if (p.rescan && scanning) notes.push("A new scan runs to show what is left.");
  // One example of each cause first, then more of the common ones.
  const groups = known ? errorCauses(messages, root) : [];
  const examples = [0, 1, 2]
    .flatMap((k) => groups.flatMap((c) => (c.examples[k] ? [`${c.examples[k]} · ${c.words}`] : [])))
    .slice(0, 3);
  const left = new Map<string, string>();
  for (const m of failed) left.set(m.path, `left from the last delete · ${formatFigure(leftBytes(m))}`);
  for (const m of skipped) left.set(m.path, "skipped by the last delete");
  for (const m of missed) left.set(m.path, "not reached by the last delete");
  return {
    tone: anyLeft || p.problem ? "error" : "quiet",
    head,
    part,
    counts,
    todo,
    notes,
    examples,
    causes: known ? [] : errorCauses(messages, root),
    sampled: messages.length,
    errors,
    left,
    sum: anyLeft ? `${left.size} left` : "deleted",
  };
}

/** A finished delete as a short key, so that a result that was put away stays away after a reload. */
export function outcomeKey(p: SetDeleteProgress): string {
  return `${p.scanId}/${p.elapsedMs}/${p.total.files}/${p.removed.files}`;
}
