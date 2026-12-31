/**
 * A node ID is meaningful in one scan. Share an in-flight read for that ID,
 * forget failed reads and cancel outstanding requests when the scan changes.
 */
export class NodeCache<T extends { scanId: number; id: number }> {
  private scanId: number | null = null;
  private readonly entries = new Map<number, Promise<T>>();
  private abort = new AbortController();

  constructor(private readonly load: (id: number, signal: AbortSignal) => Promise<T>) {}

  setScan(scanId: number | null): void {
    if (scanId === this.scanId) return;
    this.scanId = scanId;
    this.entries.clear();
    this.abort.abort();
    this.abort = new AbortController();
  }

  get(id: number): Promise<T> {
    const cached = this.entries.get(id);
    if (cached) return cached;
    const loading = this.load(id, this.abort.signal);
    this.entries.set(id, loading);
    loading.catch(() => {
      if (this.entries.get(id) === loading) this.entries.delete(id);
    });
    return loading;
  }

  /** The rules changed: the rule fields of every node may differ now. */
  clear(): void {
    this.entries.clear();
  }

  put(node: T): void {
    if (node.scanId === this.scanId) this.entries.set(node.id, Promise.resolve(node));
  }
}
