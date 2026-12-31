import type { RemoteProblem, RemoteState } from "../src/api/hosts.ts";
import type { MockRequest, MockResponse, MockServer } from "./server.ts";

/**
 * SSH hosts of a local mock server (spec ssh-source and map-api): the routes
 * `sources`, `sources/open`, `sources/close`, `ssh/hosts`, and each host tree
 * under `trees/<id>/`, served by a mock server of its own with the same code.
 * The simulated connection can install a helper before checking the host.
 */
export interface MockHostPlan {
  connectMs: number;
  installMs?: number;
  checkMs: number;
  /** The connection fails: auth, host_key, unreachable and timeout after connecting; missing and version after the check. */
  problem?: Exclude<RemoteProblem, "dropped">;
  /** Ready, then the connection drops after this long, once; "Connect again" connects for good. */
  dropAfterMs?: number;
}

export interface MockHostsOptions {
  /** The names of `ssh/hosts`, as from ~/.ssh/config. */
  names: readonly string[];
  plan: MockHostPlan;
  /** Each connection starts a fresh remote helper, even for the same host and path. */
  makeServer: (host: string, path: string) => MockServer;
  now: () => number;
  token: string;
  /** The build of this computer's server, as every status gives it. */
  build: () => string;
}

const LOCAL_VERSION = "0.4.2";
const MAX_HOSTS = 4;
const TOKEN_HEADER = "x-maior-token";

/** `h-` and 10 hex digits of FNV-1a 64 over host, a NUL and path. */
export function hostTreeId(host: string, path: string): string {
  let hash = 0xcbf29ce484222325n;
  for (const byte of new TextEncoder().encode(`${host}\0${path}`)) {
    hash ^= BigInt(byte);
    hash = (hash * 0x100000001b3n) & 0xffffffffffffffffn;
  }
  return `h-${hash.toString(16).padStart(16, "0").slice(0, 10)}`;
}

/** The host check of the server: 1 to 255 bytes, no `-` first, `A-Z a-z 0-9 . _ : @ -`, at most one `@`. */
export function hostAccepted(host: string): boolean {
  return host.length >= 1 && host.length <= 255 && !host.startsWith("-") && /^[A-Za-z0-9._:@-]+$/.test(host) && host.split("@").length <= 2;
}

/** The path check of the server: at most 4096 bytes, no control character, `~`, `~/…` or `/…`. */
export function pathAccepted(path: string): boolean {
  return path.length <= 4096 && !/[\u0000-\u001f\u007f]/.test(path) && (path === "~" || path.startsWith("~/") || path.startsWith("/"));
}

function problemMessage(problem: RemoteProblem, host: string): string {
  switch (problem) {
    case "client_missing":
      return "OpenSSH Client is missing on this computer. In Windows Settings, search for Optional features, add OpenSSH Client and connect again.";
    case "missing":
      return `Atlas Maior is not installed on ${host}.`;
    case "version":
      return `${host} has Atlas Maior 0.3.9; this computer has ${LOCAL_VERSION}.`;
    case "auth":
      return `${host} asked for a password. It must accept a key or an agent without a prompt.`;
    case "host_key":
      return `The key of ${host} is not known. Connect once in a terminal: ssh ${host}`;
    case "unreachable":
      return `ssh: connect to host ${host} port 22: Connection refused`;
    case "timeout":
      return `${host} did not answer in 30 s.`;
    case "dropped":
      return `The connection to ${host} was lost.`;
  }
}

class MockHost {
  private startedAt: number;
  private dropped = false;
  private failedSince: number | null = null;
  server: MockServer | null = null;

  constructor(
    readonly id: string,
    readonly host: string,
    readonly path: string,
    private readonly hosts: MockHostsOptions,
  ) {
    this.startedAt = hosts.now();
  }

  /** The state at this moment; a ready host has its server. */
  state(): { state: RemoteState; problem: RemoteProblem | null } {
    const plan = this.hosts.plan;
    const t = this.hosts.now() - this.startedAt;
    if (this.failedSince !== null) return { state: "failed", problem: "dropped" };
    if (t < plan.connectMs) return { state: "connecting", problem: null };
    const early = plan.problem === "client_missing" || plan.problem === "auth" || plan.problem === "host_key" || plan.problem === "unreachable" || plan.problem === "timeout";
    if (plan.problem && early) return { state: "failed", problem: plan.problem };
    const installed = plan.connectMs + (plan.installMs ?? 0);
    if (t < installed) return { state: "installing", problem: null };
    if (t < installed + plan.checkMs) return { state: "checking", problem: null };
    if (plan.problem) return { state: "failed", problem: plan.problem };
    if (plan.dropAfterMs !== undefined && !this.dropped && t >= installed + plan.checkMs + plan.dropAfterMs) {
      this.dropped = true;
      this.failedSince = this.hosts.now();
      return { state: "failed", problem: "dropped" };
    }
    this.server ??= this.hosts.makeServer(this.host, this.path);
    return { state: "ready", problem: null };
  }

  reconnect(): void {
    this.server = null;
    this.startedAt = this.hosts.now();
    this.failedSince = null;
  }

  remote(): Record<string, unknown> {
    const { state, problem } = this.state();
    return {
      host: this.host,
      path: this.path,
      state,
      problem,
      message: problem ? problemMessage(problem, this.host) : "",
      local_version: LOCAL_VERSION,
      command: null,
    };
  }
}

function fail(status: number, error: string, message: string): MockResponse {
  return { status, body: { error, message } };
}

export class MockHosts {
  private readonly open = new Map<string, MockHost>();

  constructor(private readonly options: MockHostsOptions) {}

  /** Opens a host as `sources/open` would; gives its id. */
  openHost(host: string, path = "~"): string {
    const id = hostTreeId(host, path);
    if (!this.open.has(id)) this.open.set(id, new MockHost(id, host, path, this.options));
    return id;
  }

  /** The answer of a route of hosts, or null for a route of the local tree. */
  handle(request: MockRequest, localRoot: string): MockResponse | null {
    const url = new URL(request.url, "http://127.0.0.1");
    const path = url.pathname;
    const own = path === "/api/v1/sources" || path.startsWith("/api/v1/sources/") || path === "/api/v1/ssh/hosts" || path.startsWith("/api/v1/trees/");
    if (!own) return null;
    if (request.headers[TOKEN_HEADER] !== this.options.token) return fail(403, "forbidden", "bad token");
    const q = url.searchParams;
    const endpoint = `${request.method} ${path}`;
    switch (endpoint) {
      case "GET /api/v1/sources":
        return {
          status: 200,
          body: {
            sources: [
              { id: "local", kind: "local", root_path: localRoot },
              ...[...this.open.values()].map((h) => ({ id: h.id, kind: "ssh", host: h.host, root_path: h.path, ...h.state() })),
            ],
          },
        };
      case "GET /api/v1/ssh/hosts":
        return { status: 200, body: { hosts: this.options.names.map((name) => ({ name, from: "config" })) } };
      case "POST /api/v1/sources/open": {
        if (q.get("kind") !== "ssh") return fail(400, "bad_parameter", "bad parameter kind");
        const host = q.get("host") ?? "";
        const where = q.get("path") ?? "~";
        if (!hostAccepted(host)) return fail(400, "bad_host", "bad host");
        if (!pathAccepted(where)) return fail(400, "bad_parameter", "bad parameter path");
        const id = hostTreeId(host, where);
        if (this.open.has(id)) return { status: 200, body: { id, created: false } };
        if (this.open.size >= MAX_HOSTS) return fail(409, "too_many", "4 hosts are open");
        this.openHost(host, where);
        return { status: 200, body: { id, created: true } };
      }
      case "POST /api/v1/sources/close": {
        const id = q.get("source") ?? "";
        if (!this.open.delete(id)) return fail(404, "no_tree", "no such tree");
        return { status: 204 };
      }
    }
    const tree = /^\/api\/v1\/trees\/([^/]+)\/(.+)$/.exec(path);
    if (!tree) return fail(404, "not_found", `no endpoint ${endpoint}`);
    const host = this.open.get(tree[1]!);
    if (!host) return fail(404, "no_tree", "no such tree");
    return this.treeRoute(host, request.method, tree[2]!, url.search, request);
  }

  private treeRoute(host: MockHost, method: string, route: string, search: string, request: MockRequest): MockResponse {
    const { state } = host.state();
    if (method === "POST" && route === "reconnect") {
      if (state !== "failed") return fail(409, "connected", "the host is not failed");
      host.reconnect();
      return { status: 202, body: { started: true } };
    }
    if (method === "GET" && route === "status") {
      if (state !== "ready") return { status: 200, body: { remote: host.remote(), build: this.options.build() } };
      const answer = host.server!.handle({ ...request, url: `/api/v1/status${search}` });
      if (answer.status !== 200) return answer;
      return { status: 200, body: { ...(answer.body as object), remote: host.remote(), build: this.options.build() } };
    }
    if (route === "reveal") return fail(501, "not_supported", "no Reveal on a host");
    if (state !== "ready") return fail(502, "remote_down", `the connection to ${host.host} is closed`);
    return host.server!.handle({ ...request, url: `/api/v1/${route}${search}` });
  }
}
