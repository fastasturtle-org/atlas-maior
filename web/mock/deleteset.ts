import { Kind } from "../src/api/types.ts";
import type { MockNode, MockTree } from "./tree.ts";

interface Entry {
  entry: number;
  path: string;
}

interface Member extends Entry {
  kept: Entry[];
  ownerReviewed?: boolean;
}

export type MockEdit = { result: "added" | "kept" | "present" | "inside"; absorbed: number } | "not_in_set";

export type MockUndo = number | "stale_revision" | "nothing_to_undo";

/** How many states before a change the server keeps for undo. */
export const UNDO_STEPS = 20;

/** The delete set of the mock server: places by path, kept items under them, as the server keeps them. */
export class MockSet {
  members: Member[] = [];
  revision = 1;
  /** Lines of places that the server left out of the saved set at its start; until the set changes. */
  warnings: string[] = [];
  private next = 1;
  /** The members before each of the last changes, oldest first; in memory only, as on the server. */
  private steps: Member[][] = [];
  /** Inside batch(): the changes make one revision and one undo step. */
  private batching: { before: Member[]; changed: boolean } | null = null;

  holder(path: string): Member | undefined {
    return this.members.find((m) => isInside(path, m.path));
  }

  add(path: string): Exclude<MockEdit, "not_in_set"> {
    if (this.members.some((m) => m.path === path)) return { result: "present", absorbed: 0 };
    if (this.holder(path)) return { result: "inside", absorbed: 0 };
    const before = this.copy();
    const absorbed = this.members.filter((m) => isInside(m.path, path));
    const kept = absorbed.flatMap((m) => m.kept);
    this.members = this.members.filter((m) => !absorbed.includes(m));
    this.members.push({ entry: this.next++, path, kept });
    this.changed(true, before);
    return { result: "added", absorbed: absorbed.length };
  }

  markDriveFolder(path: string): Exclude<MockEdit, "not_in_set"> {
    const edit = this.add(path);
    if (edit.result === "added") this.members.find((m) => m.path === path)!.ownerReviewed = true;
    return edit;
  }

  keep(path: string): MockEdit {
    const member = this.holder(path);
    if (!member) return "not_in_set";
    if (member.kept.some((k) => k.path === path || isInside(path, k.path))) return { result: "present", absorbed: 0 };
    const before = this.copy();
    member.kept = member.kept.filter((k) => !isInside(k.path, path));
    member.kept.push({ entry: this.next++, path });
    this.changed(true, before);
    return { result: "kept", absorbed: 0 };
  }

  remove(entry: number): boolean {
    return this.removeEntries([entry]) > 0;
  }

  /** Takes out the members of these entries as one change; the number taken out. */
  removeEntries(entries: readonly number[]): number {
    const before = this.copy();
    const selected = new Set(entries);
    this.members = this.members.filter((m) => !selected.has(m.entry));
    const removed = before.length - this.members.length;
    this.changed(removed > 0, before);
    return removed;
  }

  unkeep(entry: number): boolean {
    const before = this.copy();
    const member = this.members.find((m) => m.kept.some((k) => k.entry === entry));
    if (member) member.kept = member.kept.filter((k) => k.entry !== entry);
    return this.changed(member !== undefined, before);
  }

  clear(): void {
    const before = this.copy();
    this.members = [];
    // Clearing an empty set moves the revision but leaves no undo step.
    this.changed(true, before.length > 0 ? before : undefined);
  }

  /** Record the explicit marks of a fixture in a single Undo step. */
  batch<T>(change: () => T): T {
    this.batching = { before: this.copy(), changed: false };
    try {
      return change();
    } finally {
      const { before, changed } = this.batching;
      this.batching = null;
      this.changed(changed, before);
    }
  }

  /** Puts back the members before the newest change when `revision` is the current one. */
  undo(revision: number): MockUndo {
    if (revision !== this.revision) return "stale_revision";
    const last = this.steps.pop();
    if (!last) return "nothing_to_undo";
    this.members = last;
    this.revision++;
    this.warnings = [];
    return this.revision;
  }

  /** A set delete that went past the dialog: no undo across it. */
  dropUndo(): void {
    this.steps = [];
  }

  get undoSteps(): number {
    return this.steps.length;
  }

  /** Drops the places at or inside these paths; a drop also drops the undo steps. */
  forget(paths: readonly string[]): void {
    const before = this.members.length;
    this.members = this.members.filter((m) => !paths.some((p) => m.path === p || isInside(m.path, p)));
    if (this.changed(before !== this.members.length)) this.steps = [];
  }

  /** The size of each node on the map of only the set: members without kept items, and the folders on the way. */
  mapSize(tree: MockTree, size: (n: MockNode) => number): (node: MockNode) => number {
    const keptSize = (m: Member, under: string) =>
      m.kept.reduce((sum, k) => {
        const n = tree.byPath.get(k.path);
        return n && (k.path === under || isInside(k.path, under)) ? sum + size(n) : sum;
      }, 0);
    return (node) => {
      let total = 0;
      for (const m of this.members) {
        const member = tree.byPath.get(m.path);
        if (!member) continue;
        if (m.path === node.path || isInside(node.path, m.path)) {
          if (m.kept.some((k) => k.path === node.path || isInside(node.path, k.path))) return 0;
          return size(node) - keptSize(m, node.path);
        }
        if (isInside(m.path, node.path)) total += size(member) - keptSize(m, m.path);
      }
      return total;
    };
  }

  view(tree: MockTree | null, scanId: number | null, ruleOf: (node: MockNode) => unknown = () => null): unknown {
    const rows = this.members.map((m) => {
      const node = tree?.byPath.get(m.path) ?? null;
      const kept = m.kept.map((k) => {
        const n = tree?.byPath.get(k.path) ?? null;
        return { entry: k.entry, path: k.path, id: n?.id ?? null, allocated: n?.allocated ?? 0, files: n ? filesOf(n) : 0, changed: null, unsure: null };
      });
      const keptBytes = node ? kept.reduce((sum, k) => sum + k.allocated, 0) : 0;
      const keptFiles = node ? kept.reduce((sum, k) => sum + k.files, 0) : 0;
      return {
        entry: m.entry,
        path: m.path,
        id: node?.id ?? null,
        kind: node?.kind ?? null,
        allocated: node ? node.allocated - keptBytes : 0,
        files: node ? filesOf(node) - keptFiles : 0,
        kept_allocated: keptBytes,
        ...(m.ownerReviewed ? { owner_reviewed: true } : {}),
        changed: null,
        rule: node ? ruleOf(node) : null,
        kept,
      };
    });
    rows.sort((a, b) => Number(a.id === null) - Number(b.id === null) || b.allocated - a.allocated || (a.path < b.path ? -1 : 1));
    const present = rows.filter((r) => r.id !== null);
    return {
      scan_id: scanId,
      revision: this.revision,
      places: rows.length,
      present: present.length,
      allocated: present.reduce((sum, r) => sum + r.allocated, 0),
      files: present.reduce((sum, r) => sum + r.files, 0),
      kept: rows.reduce((sum, r) => sum + r.kept.length, 0),
      members: rows,
      warnings: this.warnings,
    };
  }

  private copy(): Member[] {
    return this.members.map((m) => ({ ...m, kept: m.kept.map((k) => ({ ...k })) }));
  }

  private changed(yes: boolean, before?: Member[]): boolean {
    if (this.batching) {
      this.batching.changed ||= yes;
      return yes;
    }
    if (yes) {
      this.revision++;
      this.warnings = [];
      if (before) {
        this.steps.push(before);
        if (this.steps.length > UNDO_STEPS) this.steps.shift();
      }
    }
    return yes;
  }
}

/** The paths that a delete of a member removes: the member, or with kept items the parts beside the way to them. */
export function cutsOf(node: MockNode, kept: readonly string[]): string[] {
  if (kept.length === 0) return [node.path];
  const out: string[] = [];
  const walk = (n: MockNode) => {
    for (const child of n.children) {
      if (kept.includes(child.path)) continue;
      if (kept.some((k) => isInside(k, child.path))) walk(child);
      else out.push(child.path);
    }
  };
  walk(node);
  return out;
}

export function filesOf(node: MockNode): number {
  return node.kind === Kind.File ? 1 : node.files;
}

function isInside(path: string, folder: string): boolean {
  return path.startsWith(folder.endsWith("/") ? folder : `${folder}/`);
}
