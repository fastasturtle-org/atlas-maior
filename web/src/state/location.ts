import type { ColourMode } from "../api/types.ts";
import { rootLength } from "../format/paths.ts";
import type { InterruptedRemoval, Sheet } from "./app-state.ts";

/** The colour mode named in the page address: `?colour=age`; anything else (also the old `rules`) is type. */
export function colourFromUrl(url: URL): ColourMode {
  return url.searchParams.get("colour") === "age" ? "age" : "place";
}

/** The page address with the colour mode: `colour=age`, or no parameter for type. */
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

/** A replacement helper has no history for our last request. Carry only a warning across the reload. */
export function rememberInterruption(storage: TabStorage | undefined, outcome: InterruptedRemoval): void {
  try {
    storage?.setItem(INTERRUPTED_KEY, outcome);
    storage?.removeItem(ITEM_ATTEMPT_KEY);
  } catch {
    // The tab may have disabled storage.
  }
}

export function takeInterruption(storage?: TabStorage): InterruptedRemoval | null {
  try {
    const outcome = storage?.getItem(INTERRUPTED_KEY);
    if (outcome !== "declined" && outcome !== "unknown") return null;
    storage?.removeItem(INTERRUPTED_KEY);
    return outcome;
  } catch {
    return null;
  }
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
      storage.setItem(TOKEN_KEY, fromUrl);
    }
    return fromUrl ?? storage.getItem(TOKEN_KEY);
  } catch {
    return fromUrl;
  }
}

export function forgetToken(storage: TabStorage): void {
  try {
    storage.removeItem(TOKEN_KEY);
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
