import type { ColourMode } from "../api/types.ts";
import { rootLength } from "../format/paths.ts";
import type { DeletionReport, Sheet } from "./app-state.ts";
import { forgetPositions } from "./source-memory.ts";

/** Only `?colour=age` opts out of the default Place mode. */
export function colourFromUrl(url: URL): ColourMode {
  return url.searchParams.get("colour") === "age" ? "age" : "place";
}

/** Keep the default Place mode out of the URL. */
export function withColour(url: URL, colour: ColourMode): string {
  const copy = new URL(url.href);
  if (colour !== "place") copy.searchParams.set("colour", colour);
  else copy.searchParams.delete("colour");
  return copy.pathname + copy.search + copy.hash;
}

/** The access token from the page address, or null. */
export function readToken(url: URL): string | null {
  if (url.hash.startsWith("#token=")) {
    const value = url.hash.slice(7);
    return /^[A-Za-z0-9_-]{32,256}$/.test(value) ? value : null;
  }
  // Development scenarios may use a query while reserving the hash for a host or folder.
  return import.meta.env.DEV ? url.searchParams.get("token") || null : null;
}

const TOKEN_KEY = "maior.token";
export const ITEM_ATTEMPT_KEY = "maior.itemAttempt";
const INTERRUPTED_KEY = "maior.interrupted";

export type TabStorage = Pick<Storage, "getItem" | "setItem" | "removeItem">;

function count(n: unknown): n is number {
  return typeof n === "number" && Number.isSafeInteger(n) && n >= 0;
}

/** Rebuild the allowlisted fields on both sides of storage. Never serialize a progress object. */
function safeReport(value: unknown): DeletionReport | null {
  if (!value || typeof value !== "object") return null;
  const { kind, logFailed, bytes, files, errors, removed, total } = value as Record<string, unknown>;
  if (typeof logFailed !== "boolean") return null;
  if (kind === "declined" || kind === "unknown") return logFailed ? null : { kind, logFailed };
  if (kind === "item" || kind === "skipped") return { kind, logFailed };
  // Byte totals can exceed the exact integer range of a JavaScript number.
  if (typeof bytes !== "number" || !Number.isInteger(bytes) || bytes < 0 || bytes > 2 ** 64) return null;
  if (kind === "failed" && count(files) && count(errors)) return { kind, logFailed, files, errors, bytes };
  if (kind === "set" && count(removed) && count(total) && removed <= total && total > 0) {
    return { kind, logFailed, removed, total, bytes };
  }
  return null;
}

/** A replacement helper has no history for the old request. Carry only its outcome. */
export function rememberDeletionReport(storage: TabStorage | undefined, report: DeletionReport): void {
  try {
    storage?.removeItem(ITEM_ATTEMPT_KEY);
    const safe = safeReport(report);
    if (safe) storage?.setItem(INTERRUPTED_KEY, JSON.stringify(safe));
  } catch {
    // The tab may have disabled storage.
  }
}

export function readDeletionReport(storage?: TabStorage): DeletionReport | null {
  try {
    const saved = storage?.getItem(INTERRUPTED_KEY);
    if (!saved) return null;
    if (saved === "declined" || saved === "unknown") return { kind: saved, logFailed: false };
    return saved.length <= 256 ? safeReport(JSON.parse(saved)) : null;
  } catch {
    return null;
  }
}

export function takeDeletionReport(storage?: TabStorage): DeletionReport | null {
  const report = readDeletionReport(storage);
  try {
    storage?.removeItem(INTERRUPTED_KEY);
  } catch {
    // A private tab may block writes.
  }
  return report;
}

/**
 * The token of this tab: from the address if it has one (it replaces the
 * stored one), else from session storage, so that a reload keeps working.
 * Session storage belongs to the origin and ends with the tab.
 */
export function loadToken(url: URL, storage: TabStorage): string | null {
  const fromUrl = readToken(url);
  try {
    if (fromUrl && fromUrl !== storage.getItem(TOKEN_KEY)) {
      storage.removeItem(ITEM_ATTEMPT_KEY);
      storage.removeItem(INTERRUPTED_KEY);
      forgetPositions(storage);
      storage.setItem(TOKEN_KEY, fromUrl);
    }
    return fromUrl ?? storage.getItem(TOKEN_KEY);
  } catch {
    return fromUrl;
  }
}

/** A new page can keep this map only if this tab still has its exact credential. */
export function canReload(token: string | null, storage: TabStorage): boolean {
  try {
    return !!token && storage.getItem(TOKEN_KEY) === token;
  } catch {
    return false;
  }
}

export function forgetToken(storage: TabStorage): void {
  try {
    storage.removeItem(TOKEN_KEY);
    forgetPositions(storage);
    storage.removeItem(ITEM_ATTEMPT_KEY);
    storage.removeItem(INTERRUPTED_KEY);
  } catch {
    // Storage that is not available holds no token.
  }
}

/** The page address without the token, for history.replaceState. */
export function withoutToken(url: URL): string {
  const copy = new URL(url.href);
  if (copy.hash.startsWith("#token=")) copy.hash = "";
  if (copy.searchParams.has("token")) copy.searchParams.delete("token");
  return copy.pathname + copy.search + copy.hash;
}

/**
 * The shown directory lives in the hash as its path: node ids change with
 * each scan, paths do not. The root is the empty hash.
 */
export function hashForPath(path: string, rootPath: string): string {
  if (path === rootPath) return "";
  return "#" + encodeURIComponent(path).replace(/%2F/g, "/");
}

/** The sheets in the order of their numbers: the address and the keys name a sheet by its number. */
export const SHEET_ORDER: readonly Sheet[] = ["disk", "set"];

/**
 * The address of a folder of sheet I and the open sheet: `#/abs/path;2`.
 * Sheet I has no mark. A `;` in a path is encoded, so the last `;` is the mark.
 */
export function hashFor(path: string, rootPath: string, sheet: Sheet): string {
  return withSheet(hashForPath(path, rootPath), sheet);
}

/** The open sheet named in the address; sheet I when it names none or an unknown one. */
export function sheetFromHash(hash: string): Sheet {
  const mark = /;(\d+)$/.exec(hash);
  return (mark && SHEET_ORDER[Number(mark[1]) - 1]) || "disk";
}

function withoutSheet(hash: string): string {
  return hash.replace(/;\d*$/, "");
}

/** The address with another open sheet and the same folder. */
export function withSheet(hash: string, sheet: Sheet): string {
  const folder = withoutSheet(hash);
  const bare = folder === "#" ? "" : folder;
  if (sheet === "disk") return bare;
  return `${bare || "#"};${SHEET_ORDER.indexOf(sheet) + 1}`;
}

export function pathFromHash(hash: string): string | null {
  const bare = withoutSheet(hash);
  const raw = bare.startsWith("#") ? bare.slice(1) : bare;
  let path: string;
  try {
    path = decodeURIComponent(raw);
  } catch {
    return null;
  }
  return rootLength(path) > 0 ? path : null;
}

/** Parent path of an absolute path, or null for a root ("/", or "C:/" on Windows). */
export function parentPath(path: string): string | null {
  const root = rootLength(path);
  const trimmed = path.length > Math.max(root, 1) && path.endsWith("/") ? path.slice(0, -1) : path;
  const cut = trimmed.lastIndexOf("/");
  if (cut < 0 || trimmed.length <= root) return null;
  return cut < root ? trimmed.slice(0, root) : trimmed.slice(0, cut);
}

/**
 * The tree of the page address: `#@h-0123456789/<path>` is a host tree, any
 * malformed host address stays remote. `rest` is the hash of the folder and the sheet as
 * on the local tree (`#/home/u/src;2`, `""` for the root).
 */
export function splitTreeHash(hash: string): { tree: string | null; rest: string } {
  const m = /^#@(h-[0-9a-f]{10})(?=[/;]|$)(.*)$/.exec(hash);
  if (!m) return hash.startsWith("#@") ? { tree: "invalid", rest: "" } : { tree: null, rest: hash };
  let body = m[2]!;
  if (body === "/") body = "";
  else if (body.startsWith("/;")) body = body.slice(1);
  return { tree: m[1]!, rest: body ? `#${body}` : "" };
}

/** The page address of a folder hash in a tree: the root of a host tree is `#@<id>/`. */
export function joinTreeHash(tree: string | null, rest: string): string {
  if (tree === null) return rest;
  const body = rest.startsWith("#") ? rest.slice(1) : rest;
  return `#@${tree}${body.startsWith("/") ? body : `/${body}`}`;
}
