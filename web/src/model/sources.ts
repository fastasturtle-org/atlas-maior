import type { RemoteState } from "../api/hosts.ts";
import { safeText } from "../format/names.ts";
import type { AppState } from "../state/app-state.ts";
import { nativePath } from "./platform.ts";

/** Each source owns both sheets. Only the active source has a current scan and mark counts. */
export interface MapSource {
  tree: string | null;
  name: string;
  root: string;
  state: RemoteState | "gone";
}

export function sourceLabel(source: MapSource): string {
  return [source.name, source.root].filter(Boolean).join(" · ");
}

/** The local server's root differs from the open SSH tree's root. The same host can serve several folders. */
export function mapSources(state: AppState): MapSource[] {
  const local = state.tree === null ? state.status?.rootPath : state.localRoot;
  const sources: MapSource[] = [
    { tree: null, name: "This computer", root: local ? safeText(nativePath(local)) : "", state: "ready" },
  ];
  for (const host of state.hosts) {
    const active = host.id === state.tree ? state.remote : null;
    sources.push({
      tree: host.id,
      name: safeText(host.host),
      root: safeText(host.path),
      state: active?.state ?? host.state,
    });
  }
  // An SSH address can open before /sources arrives or after another tab closed it.
  if (state.tree !== null && !sources.some((s) => s.tree === state.tree)) {
    const remote = state.remote;
    sources.push({
      tree: state.tree,
      name: safeText(remote?.host || "SSH"),
      root: safeText(remote?.path ?? ""),
      state: remote?.state ?? "connecting",
    });
  }
  return sources;
}
