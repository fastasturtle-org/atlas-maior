import { TREE_ID } from "../api/hosts.ts";
import type { Sheet } from "./app-state.ts";
import type { TabStorage } from "./location.ts";

const POSITION = "maior.position";
const REMOTE = "maior.remoteSessions";

// Keep the local keys used by older pages. The whole SSH namespace can be
// discarded at logout even when some connections have already disappeared.
type Sessions = Record<string, Record<string, string>>;

function sessions(tab: TabStorage): Sessions {
  try {
    const raw = tab.getItem(REMOTE);
    if (raw && raw.length < 32768) {
      const data = JSON.parse(raw);
      if (data && typeof data === "object" && !Array.isArray(data)) return data;
    }
  } catch {
    // A disabled or corrupt store gives a fresh view.
  }
  return {};
}

function save(tab: TabStorage, all: Sessions): void {
  if (Object.keys(all).length) tab.setItem(REMOTE, JSON.stringify(all));
  else tab.removeItem(REMOTE);
}

/** Scope folder coordinates and deletion recovery to one tree in this tab. */
export function sourceSession(tab: TabStorage | undefined, tree: string | null): TabStorage | undefined {
  if (!tab || tree === null) return tab;
  if (!TREE_ID.test(tree)) return undefined;
  return {
    getItem(key) {
      const value = sessions(tab)[tree]?.[key];
      return typeof value === "string" ? value : null;
    },
    setItem(key, value) {
      const all = sessions(tab);
      all[tree] = { ...all[tree], [key]: value };
      save(tab, all);
    },
    removeItem(key) {
      const all = sessions(tab);
      const entry = all[tree];
      if (!entry || !Object.hasOwn(entry, key)) return;
      delete entry[key];
      if (!Object.keys(entry).length) delete all[tree];
      save(tab, all);
    },
  };
}

export function forgetHost(tab: TabStorage | undefined, tree: string): void {
  if (!tab || !TREE_ID.test(tree)) return;
  try {
    const all = sessions(tab);
    delete all[tree];
    save(tab, all);
  } catch {
    // A blocked tab cannot remember a close.
  }
}

export function forgetPositions(tab: TabStorage): void {
  tab.removeItem(POSITION);
  tab.removeItem(REMOTE);
}

export interface SourcePosition {
  sheet: Sheet;
  folder?: { instance: string; scanId: number; id: number };
}

function validInstance(value: unknown): value is string {
  return typeof value === "string" && /^[A-Za-z0-9_-]{1,128}$/.test(value);
}

/** Only a displayed folder can be remembered. Paths and selections stay out of storage. */
export function savePosition(session: TabStorage | undefined, sheet: Sheet, instance: string | null, scanId: number, id: number): void {
  const folder = id > 0 && validInstance(instance) ? { instance, scanId, id } : undefined;
  try {
    session?.setItem(POSITION, JSON.stringify({ sheet, folder }));
  } catch {
    // The URL remains usable even with no storage.
  }
}

export function readPosition(session?: TabStorage): SourcePosition {
  try {
    const raw = session?.getItem(POSITION);
    if (raw && raw.length < 512) {
      const { sheet, folder } = JSON.parse(raw);
      if (sheet === "disk" || sheet === "set") {
        if (validInstance(folder?.instance) && Number.isSafeInteger(folder.scanId) && folder.scanId > 0 &&
            Number.isSafeInteger(folder.id) && folder.id > 0) return { sheet, folder };
        return { sheet };
      }
    }
  } catch {
    // Missing or malformed coordinates cannot select a folder.
  }
  return { sheet: "disk" };
}
