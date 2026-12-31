import type { NodeInfo } from "../api/types.ts";
import type { AppState } from "../state/app-state.ts";

/**
 * Sizes of the folders on a trail for the plate, the chain and the path line:
 * from the map when it has them, else asked once per scan; `onChange` hears
 * each answer.
 */
export class NodeSizes {
  private scan = -1;
  private readonly sizes = new Map<number, number>();
  private readonly asked = new Set<number>();
  private readonly listeners = new Set<() => void>();

  constructor(private readonly fetch: (id: number) => Promise<NodeInfo>) {}

  size(state: Pick<AppState, "layout" | "current">, id: number): number | null {
    const scan = state.current?.scanId ?? -1;
    if (scan !== this.scan) {
      this.scan = scan;
      this.sizes.clear();
      this.asked.clear();
    }
    const known = this.sizes.get(id) ?? state.layout?.values.get(id);
    if (known !== undefined) return known;
    if (!this.asked.has(id)) {
      this.asked.add(id);
      this.fetch(id).then(
        (info) => {
          if (info.scanId !== this.scan) return;
          this.sizes.set(id, info.allocated);
          for (const f of this.listeners) f();
        },
        () => undefined,
      );
    }
    return null;
  }

  onChange(listener: () => void): void {
    this.listeners.add(listener);
  }
}
