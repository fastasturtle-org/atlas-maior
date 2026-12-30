import type { SearchItem } from "../api/search.ts";
import { formatCount, formatFigure } from "../format/format.ts";
import { graphemes, safeText } from "../format/names.ts";
import type { SearchView } from "../app/search.ts";

export const SHOWN_RESULTS = 50;

export interface NamePart {
  text: string;
  match: boolean;
}

export interface SearchRow {
  key: string;
  item: SearchItem;
  name: NamePart[];
  /** The folder that holds the item, whole; the view elides it to its width. */
  path: string;
  size: string;
}

export interface SearchSection {
  rows: SearchRow[];
  /** A quiet line in place of rows ("Searching…", "Nothing found"), or null. */
  note: string | null;
  /** A quiet line after the rows ("and 12 more"), or null. */
  more: string | null;
}

/** What the server compares: lower case, and a composed letter as letter plus combining mark. */
function foldText(text: string): string {
  return text.normalize("NFD").toLowerCase().replace(/ς/g, "σ").replace(/µ/g, "μ");
}

const MARK = /[\u0300-\u036f]/;

/**
 * The name cut into parts, where every place that a word of the query matches
 * is one part. Case and composed or decomposed letters make no difference, a
 * word does not end inside a letter (before a combining mark), as on the server.
 */
export function nameParts(name: string, query: string): NamePart[] {
  // For each unit of the folded name: where its letter starts and ends in `name`.
  let folded = "";
  const from: number[] = [];
  const to: number[] = [];
  let at = 0;
  // A highlight boundary within an emoji would separate a joiner from its neighbours.
  const letters = name.includes("\u200d") ? graphemes(name) : name;
  for (const letter of letters) {
    const text = foldText(letter);
    for (let i = 0; i < text.length; i++) {
      from.push(at);
      to.push(at + letter.length);
    }
    folded += text;
    at += letter.length;
  }
  const marked = new Array<boolean>(name.length).fill(false);
  for (const word of foldText(query).split(" ").filter(Boolean)) {
    for (let found = folded.indexOf(word); found >= 0; found = folded.indexOf(word, found + 1)) {
      const end = found + word.length;
      if (MARK.test(folded.charAt(end))) continue;
      marked.fill(true, from[found]!, to[end - 1]!);
    }
  }
  const parts: NamePart[] = [];
  for (let i = 0; i < name.length; i++) {
    const last = parts.at(-1);
    if (last && last.match === marked[i]) last.text += name[i];
    else parts.push({ text: name[i]!, match: marked[i]! });
  }
  return parts;
}

/**
 * The folder of a row as the owner reads it: relative to the scan root when it
 * is inside ("." for the root itself), else absolute.
 */
export function shownFolder(path: string, root: string | null): string {
  if (root === null) return path;
  const base = root.endsWith("/") ? root.slice(0, -1) : root;
  if (path === root || path === base) return ".";
  return path.startsWith(`${base}/`) ? path.slice(base.length + 1) : path;
}

function segmentsOf(path: string): string[] {
  return path.split("/").filter(Boolean);
}

/** The path with its last `count` folders; "…/" stands for the cut start, on whole folders. */
function tail(path: string, segments: readonly string[], count: number): string {
  return count >= segments.length ? path : `…/${segments.slice(segments.length - count).join("/")}`;
}

/** The most last folders of the path whose text still fits; at least one. */
function fitCount(path: string, segments: readonly string[], fits: (text: string) => boolean): number {
  for (let count = segments.length; count > 1; count--) {
    if (fits(tail(path, segments, count))) return count;
  }
  return Math.min(1, segments.length);
}

export interface PathLabel {
  text: string;
  /** The text is longer than the room: the row lets it wrap. */
  wrap: boolean;
}

/**
 * The folder text of each row, cut at the start to what `fits`. Rows with the
 * same name and different folders get different texts: the text of such rows
 * grows by one folder at a time, from the cut part, until they differ; then it
 * may be longer than the room (`wrap`).
 */
export function pathLabels(rows: readonly { name: string; folder: string }[], fits: (text: string) => boolean): PathLabel[] {
  const segments = rows.map((row) => segmentsOf(row.folder));
  const counts = rows.map((row, i) => fitCount(row.folder, segments[i]!, fits));
  const text = (i: number) => tail(rows[i]!.folder, segments[i]!, counts[i]!);
  for (let changed = true; changed; ) {
    changed = false;
    const folders = new Map<string, Set<string>>();
    rows.forEach((row, i) => {
      const key = `${row.name}\0${text(i)}`;
      folders.set(key, (folders.get(key) ?? new Set()).add(row.folder));
    });
    rows.forEach((row, i) => {
      if (folders.get(`${row.name}\0${text(i)}`)!.size > 1 && counts[i]! < segments[i]!.length) {
        counts[i] = counts[i]! + 1;
        changed = true;
      }
    });
  }
  return rows.map((_, i) => ({ text: text(i), wrap: !fits(text(i)) }));
}

/** The rows and lines of the section "On this disk" for a state of the search. */
export function searchSection(view: SearchView, shown: number = SHOWN_RESULTS): SearchSection {
  if (view.phase === "off" || view.phase === "failed") return { rows: [], note: null, more: null };
  if (view.phase === "slow") return { rows: [], note: "Searching…", more: null };
  if (view.phase === "done" && view.items.length === 0) return { rows: [], note: "Nothing found", more: null };
  const items = view.items.slice(0, shown);
  const rows = items.map(
    (item): SearchRow => ({
      key: `found:${view.scanId}:${item.id}`,
      item,
      name: nameParts(item.name, view.query).map((part) => ({ ...part, text: safeText(part.text) })),
      path: item.parentPath,
      size: formatFigure(item.allocated),
    }),
  );
  const rest = view.total - rows.length;
  return { rows, note: null, more: rest > 0 ? `and ${formatCount(rest)} more` : null };
}
