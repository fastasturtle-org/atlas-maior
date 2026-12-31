import { ApiError } from "./errors.ts";

export type RemoteState = "connecting" | "installing" | "checking" | "ready" | "failed";

export function hostBusy(state: RemoteState | "gone"): boolean {
  return state === "connecting" || state === "installing" || state === "checking";
}

export type RemoteProblem = "client_missing" | "missing" | "version" | "auth" | "host_key" | "unreachable" | "timeout" | "dropped";

/** `remote` of the status of a host tree (spec ssh-source, "Remote state"). */
export interface RemoteStatus {
  host: string;
  /** The folder as it was given ("~", "~/work", "/srv"). */
  path: string;
  state: RemoteState;
  problem: RemoteProblem | null;
  message: string;
  /** The version of Atlas Maior on this computer, for a problem of the version. */
  localVersion: string | null;
}

/** An open host of `GET sources`. */
export interface OpenHost {
  id: string;
  host: string;
  path: string;
  state: RemoteState;
  problem: RemoteProblem | null;
}

/** The status of a host tree that is not ready: only `remote` and the build of this computer. */
export interface HostWait {
  wait: true;
  remote: RemoteStatus;
  build: string | null;
}

export interface WireRemote {
  host: string;
  path: string;
  state: RemoteState;
  problem?: RemoteProblem | null;
  message?: string | null;
  local_version?: string | null;
}

export interface WireSource {
  id: string;
  kind: "local" | "ssh";
  root_path: string;
  host?: string;
  state?: RemoteState;
  problem?: RemoteProblem | null;
}

export function toRemote(r: WireRemote): RemoteStatus {
  return {
    host: r.host,
    path: r.path,
    state: r.state,
    problem: r.problem ?? null,
    message: r.message ?? "",
    localVersion: r.local_version ?? null,
  };
}

export interface Sources {
  localRoot: string | null;
  hosts: OpenHost[];
}

export function toSources(sources: readonly WireSource[]): Sources {
  const local = sources.find((s) => s.kind === "local");
  const hosts = sources
    .filter((s) => s.kind === "ssh" && TREE_ID.test(s.id) && typeof s.host === "string")
    .map((s) => ({ id: s.id, host: s.host!, path: s.root_path, state: s.state ?? "connecting", problem: s.problem ?? null }));
  return { localRoot: local?.root_path ?? null, hosts };
}

/** The id of a host tree: `h-` and 10 hex digits. */
export const TREE_ID = /^h-[0-9a-f]{10}$/;

/** Routes of the whole server; every other route is of a tree. */
const SERVER_ROUTES = new Set(["groups", "sources", "sources/open", "sources/close", "ssh/hosts"]);

/** The path of a route under `/api/v1/`: a route of a host tree goes under `trees/<id>/`. */
export function routePath(endpoint: string, tree: string | null): string {
  if (tree === null || SERVER_ROUTES.has(endpoint)) return endpoint;
  if (!TREE_ID.test(tree)) throw new ApiError(404, "no_tree", "This host address is invalid.");
  return `trees/${tree}/${endpoint}`;
}
