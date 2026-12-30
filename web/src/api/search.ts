import type { Kind } from "./types.ts";

/** One item of a search answer. */
export interface SearchItem {
  id: number;
  name: string;
  kind: Kind;
  parentId: number;
  /** Absolute path of the folder that holds the item. */
  parentPath: string;
  allocated: number;
  modified: number | null;
}

export interface SearchPage {
  scanId: number;
  /** All matches on the server; items has at most the limit. */
  total: number;
  truncated: boolean;
  items: SearchItem[];
}

export interface WireSearch {
  scan_id: number;
  total: number;
  truncated: boolean;
  items: {
    id: number;
    name: string;
    kind: Kind;
    parent_id: number;
    parent_path: string;
    allocated: number;
    modified?: number | null;
  }[];
}

export function toSearchPage(body: WireSearch): SearchPage {
  return {
    scanId: body.scan_id,
    total: body.total,
    truncated: body.truncated,
    items: body.items.map((i) => ({
      id: i.id,
      name: i.name,
      kind: i.kind,
      parentId: i.parent_id,
      parentPath: i.parent_path,
      allocated: i.allocated,
      modified: i.modified ?? null,
    })),
  };
}

/** The path of an item from its folder and its name. */
export function itemPath(item: Pick<SearchItem, "parentPath" | "name">): string {
  return item.parentPath.endsWith("/") ? `${item.parentPath}${item.name}` : `${item.parentPath}/${item.name}`;
}
