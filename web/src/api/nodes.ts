import type { NodeInfo } from "./types.ts";

type LoadNode = (id: number, signal: AbortSignal) => Promise<NodeInfo>;

/**
 * Node details by id, cached for one scan. Ids of another scan mean other
 * nodes, so a new scan clears it and drops the requests of the old one.
 */
export class NodeCache {
  private scanId: number | null = null;
  private readonly entries = new Map<number, Promise<NodeInfo>>();
  private abort = new AbortController();

  constructor(private readonly load: LoadNode) {}

  setScan(scanId: number | null): void {
    if (scanId === this.scanId) return;
    this.scanId = scanId;
    this.entries.clear();
    this.abort.abort();
    this.abort = new AbortController();
  }

  get(id: number): Promise<NodeInfo> {
    let entry = this.entries.get(id);
    if (!entry) {
      const loading = this.load(id, this.abort.signal);
      entry = loading;
      this.entries.set(id, loading);
      loading.catch(() => {
        if (this.entries.get(id) === loading) this.entries.delete(id);
      });
    }
    return entry;
  }

  /** The rules changed: the rule fields of every node may differ now. */
  clear(): void {
    this.entries.clear();
  }

  put(node: NodeInfo): void {
    if (node.scanId === this.scanId) this.entries.set(node.id, Promise.resolve(node));
  }

  peek(id: number): Promise<NodeInfo> | undefined {
    return this.entries.get(id);
  }
}
