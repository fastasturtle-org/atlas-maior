import { Kind } from "../src/api/types.ts";
import type { MockNode } from "./tree.ts";

const fold = (text: string) => text.replace(/[A-Z]/g, (c) => c.toLowerCase());

/** The words of a query as the server splits and folds them; null when it would refuse the query. */
export function searchWords(q: string): string[] | null {
  const words = q.split(" ").filter(Boolean).map(fold);
  const characters = [...words.join(" ")].length;
  return characters < 2 || new TextEncoder().encode(q).length > 256 ? null : words;
}

/** The search of the server over a mock subtree: same matching, order and fields. */
export function searchBody(scanId: number, under: MockNode, words: readonly string[], limit: number): unknown {
  const joined = words.join(" ");
  const group = (name: string) => (fold(name) === joined ? 0 : fold(name).startsWith(words[0]!) ? 1 : 2);
  const hits: { node: MockNode; group: number }[] = [];
  const visit = (node: MockNode) => {
    for (const child of node.children) {
      const name = fold(child.name);
      if (words.every((w) => name.includes(w))) hits.push({ node: child, group: group(child.name) });
      visit(child);
    }
  };
  visit(under);
  hits.sort((a, b) => a.group - b.group || b.node.allocated - a.node.allocated || a.node.id - b.node.id);
  return {
    scan_id: scanId,
    total: hits.length,
    truncated: hits.length > limit,
    items: hits.slice(0, limit).map(({ node }) => ({
      id: node.id,
      name: node.name,
      kind: node.kind === Kind.Dir ? 1 : 0,
      parent_id: node.parent!.id,
      parent_path: node.parent!.path,
      allocated: node.allocated,
      modified: null,
    })),
  };
}
