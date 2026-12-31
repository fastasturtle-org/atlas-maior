import { span } from "../app/spans.ts";
import { buildLayout, type TreemapLayout, type WireRect } from "../model/layout.ts";
import { ApiError, isForbidden, MapReplacedError, NotReadyError, StaleScanError } from "./errors.ts";
import {
  toNodeRules,
  toPlaceRule,
  toPlacesPage,
  toRulesView,
  type EntityRef,
  type PlaceRule,
  type PlacesPage,
  type RulesView,
  type WireNodeRules,
  type WirePlaceRule,
  type WirePlaces,
  type WireRules,
} from "./rules.ts";
import { routePath, TREE_ID, toOpenHosts, toRemote, type HostWait, type OpenHost, type WireRemote, type WireSource } from "./hosts.ts";
import { toSearchPage, type SearchPage, type WireSearch } from "./search.ts";
import { toSetDeleteProgress, toSetView, type SetDeleteProgress, type SetEdit, type SetView, type WireSetDeleteProgress, type WireSetView } from "./set.ts";
import type {
  Breakdown,
  ChildItem,
  ChildrenPage,
  DeleteProgress,
  DeleteState,
  Group,
  Kind,
  LiveFolderMap,
  LiveSizes,
  NodeInfo,
  RescanResult,
  RulesStamp,
  ScanStatus,
  TreemapRequest,
  WireCauses,
} from "./types.ts";
import { readErrorSample, toCauses } from "./types.ts";

export const TOKEN_HEADER = "X-Maior-Token";

/** One bit per top-level mark in entry-ID order. Display order can change on a rescan. */
function memberSelection(ids: readonly number[], revision: number, view?: SetView | null): string {
  const stale = () => new ApiError(409, "stale_revision", "The review list changed.");
  if (!view || view.revision !== revision || view.places !== view.members.length) throw stale();
  const order = view.members.map((m) => m.entry).sort((a, b) => a - b);
  const selected = new Set(ids);
  const digits = new Uint8Array(Math.ceil(order.length / 4));
  order.forEach((id, i) => {
    if (selected.delete(id)) digits[i >> 2]! |= 1 << (i % 4);
  });
  if (selected.size) throw stale();
  return order.length + "-" + Array.from(digits, (digit) => digit.toString(16)).join("");
}

type FetchFn = (input: string, init?: RequestInit) => Promise<Response>;

export interface ApiClientOptions {
  token: string;
  baseUrl?: string;
  /** The id of a host tree: its routes go under `trees/<id>/`. Null or absent: the local tree. */
  tree?: string | null;
  fetch?: FetchFn;
}

type Query = Record<string, string | number | undefined>;

/**
 * Typed client of the server API. The only module that knows HTTP, the token
 * header and the scan pin. Data requests carry the pinned scan id, so an
 * answer never mixes two trees: a newer scan gives a StaleScanError.
 */
export class ApiClient {
  private token: string;
  private readonly lifetime = new AbortController();
  private readonly baseUrl: string;
  private readonly tree: string | null;
  private readonly fetchFn: FetchFn;
  private pinnedScan: number | null = null;
  private scanReads = new AbortController();
  // Undefined before the first full status. Null identifies a legacy helper.
  private instance: string | null | undefined;

  constructor(options: ApiClientOptions) {
    this.token = options.token;
    this.baseUrl = options.baseUrl ?? "";
    this.tree = options.tree ?? null;
    this.fetchFn = options.fetch ?? ((input, init) => fetch(input, init));
  }

  get scanId(): number | null {
    return this.pinnedScan;
  }

  get session(): AbortSignal {
    return this.lifetime.signal;
  }

  expire(reason?: ApiError): void {
    this.token = "";
    this.pinnedScan = null;
    this.lifetime.abort(reason);
  }

  get replaced(): boolean {
    return this.session.aborted && this.session.reason?.code === "map_replaced";
  }

  pinScan(scanId: number | null): void {
    if (this.session.aborted || this.pinnedScan === scanId) return;
    const old = this.scanReads;
    this.scanReads = new AbortController();
    this.pinnedScan = scanId;
    old.abort();
  }

  /** The status of a tree that has one (the local tree, a ready host). */
  async status(): Promise<ScanStatus> {
    const answer = await this.treeStatus();
    if ("wait" in answer) throw new NotReadyError(`${answer.remote.host} is not connected.`);
    return answer;
  }

  /** The status of the tree; of a host tree that is not ready yet, only its connection. */
  async treeStatus(): Promise<ScanStatus | HostWait> {
    const s = await this.request<WireStatus>("GET", "status");
    const build = typeof s.build === "string" && s.build !== "" ? s.build : null;
    if (s.remote && s.remote.state !== "ready") return { wait: true, remote: toRemote(s.remote), build };
    // A restarted helper can serve the same root, token, build and scan number.
    // Never let an old page use its node IDs on that helper.
    const instance = s.map_instance ?? null;
    if (this.instance !== undefined && this.instance !== instance) {
      const error = new MapReplacedError();
      this.expire(error);
      throw error;
    }
    this.instance = instance;
    const readErrors = s.ready && readErrorSample(s.ready.read_errors, s.ready.errors);
    return {
      state: s.state,
      rootPath: s.root_path,
      ...(s.system === "macOS" || s.system === "Windows" || s.system === "Linux" ? { system: s.system } : {}),
      scanId: s.scan_id,
      scanning: s.scanning && {
        files: s.scanning.files,
        dirs: s.scanning.dirs,
        allocated: s.scanning.allocated,
        elapsedMs: s.scanning.elapsed_ms,
        expected: s.scanning.expected ? { items: s.scanning.expected.items, source: s.scanning.expected.source } : null,
        ...(s.scanning.map ? { map: { revision: s.scanning.map.revision, final: s.scanning.map.final === true } } : {}),
      },
      ready: s.ready && {
        files: s.ready.files,
        dirs: s.ready.dirs,
        allocated: s.ready.allocated,
        logical: s.ready.logical,
        errors: s.ready.errors,
        ...(typeof s.ready.access_denied === "number" && Number.isSafeInteger(s.ready.access_denied)
          && s.ready.access_denied >= 0 && s.ready.access_denied <= s.ready.errors ? { denied: s.ready.access_denied } : {}),
        ...(s.ready.shared_clones === true ? { sharedClones: true } : {}),
        elapsedMs: s.ready.elapsed_ms,
        finishedUnixMs: s.ready.finished_unix_ms,
        ...(s.ready.reader ? { reader: s.ready.reader, fallback: s.ready.fallback ?? null } : {}),
        ...(s.ready.not_entered
          ? { notEntered: { count: s.ready.not_entered.count, items: s.ready.not_entered.items.map((i) => ({ id: i.id, path: i.path })) } }
          : {}),
        ...(readErrors ? { readErrors } : {}),
      },
      error: s.error,
      cancelled: s.cancelled ?? false,
      volume: s.volume ? { total: s.volume.total, free: s.volume.free } : null,
      revealEnabled: s.reveal_enabled ?? true,
      deleteEnabled: s.delete_enabled ?? false,
      reviewEnabled: s.review_enabled ?? s.delete_enabled ?? false,
      deleteState: s.delete_state ?? "idle",
      set: s.set ? { revision: s.set.revision, places: s.set.places } : null,
      setDeleteState: s.set_delete_state ?? "idle",
      build,
      rules: s.rules ? { revision: s.rules.revision, state: s.rules.state, errors: s.rules.errors } : null,
      shape: s.shape ? { finishedUnixMs: s.shape.finished_unix_ms, named: s.shape.named } : null,
      lastScanSaved: s.last_scan_saved ?? false,
      sshSources: s.ssh_sources ?? false,
      ...(this.tree === null && s.ssh_bundle_missing === true ? { sshBundleMissing: true } : {}),
      remote: s.remote ? toRemote(s.remote) : null,
    };
  }

  /** The open hosts of this computer's server (the local tree is left out). */
  async sources(): Promise<OpenHost[]> {
    return toOpenHosts((await this.request<{ sources: WireSource[] }>("GET", "sources")).sources);
  }

  /** Opens an SSH host (or finds it open) and gives the id of its tree. */
  async openHost(host: string, path: string): Promise<{ id: string; created: boolean }> {
    const opened = await this.request<{ id: string; created: boolean }>("POST", "sources/open", { kind: "ssh", host, path });
    if (!TREE_ID.test(opened?.id)) throw new ApiError(502, "remote_bad_answer", "Could not open this host. Try again.");
    return opened;
  }

  async closeHost(id: string): Promise<void> {
    await this.request("POST", "sources/close", { source: id });
  }

  /** The host names of the SSH config of this computer. */
  async sshHosts(): Promise<string[]> {
    return (await this.request<{ hosts: { name: string }[] }>("GET", "ssh/hosts")).hosts.map((h) => h.name);
  }

  /** Connects a failed host tree again. */
  async reconnect(): Promise<void> {
    await this.request("POST", "reconnect");
  }

  /** Removes the shape of the last scan on the server. */
  async forgetLastScan(): Promise<void> {
    await this.request("POST", "cache/forget");
  }

  /**
   * The shape of the last scan laid out by the server: a picture only. Its ids are blocks of the
   * shape, not nodes, so it never goes into the requests of the tree.
   */
  async shape(w: number, h: number, labelW: number, labelH: number): Promise<TreemapLayout | null> {
    let body: WireShape;
    try {
      body = await this.request<WireShape>("GET", "shape", { w: Math.round(w), h: Math.round(h), label_w: labelW, label_h: labelH });
    } catch (e) {
      if (e instanceof ApiError && e.status === 404) return null;
      throw e;
    }
    return buildLayout({ scanId: -1, rootId: 0, width: body.w, height: body.h, truncated: false, rects: body.rects, labels: body.labels });
  }

  /** The sizes of the live map of the running scan; null when the scan has no live map (404). */
  async scanMap(): Promise<LiveSizes | null> {
    try {
      return await this.request<LiveSizes>("GET", "scan/map");
    } catch (e) {
      if (e instanceof ApiError && e.status === 404) return null;
      throw e;
    }
  }

  /**
   * The inner map of a folder of the running scan that the walk has read all of; null when there is
   * none (404: not read; 413: too many entries, the cell stays flat); "busy" when the server lays out
   * as many inner maps as it allows (503 busy): ask again later.
   */
  async scanFolder(id: number, w: number, h: number): Promise<LiveFolderMap | null | "busy"> {
    try {
      return await this.request<LiveFolderMap>("GET", "scan/folder", { id, w: Math.max(1, Math.round(w)), h: Math.max(1, Math.round(h)) });
    } catch (e) {
      if (e instanceof ApiError && (e.status === 404 || e.status === 413)) return null;
      if (e instanceof ApiError && e.status === 503 && e.code === "busy") return "busy";
      throw e;
    }
  }

  async rescan(): Promise<RescanResult> {
    try {
      await this.request("POST", "rescan");
      return "started";
    } catch (e) {
      if (e instanceof ApiError && e.status === 409) return "already_running";
      throw e;
    }
  }

  /** Asks the running scan to stop; false when no scan runs. */
  async cancelScan(): Promise<boolean> {
    try {
      await this.request("POST", "scan/cancel");
      return true;
    } catch (e) {
      if (e instanceof ApiError && e.status === 409) return false;
      throw e;
    }
  }

  async groups(): Promise<Group[]> {
    const body = await this.request<{ groups: Group[] }>("GET", "groups");
    return body.groups.map((g) => ({ id: g.id, name: g.name }));
  }

  async node(id: number, signal?: AbortSignal): Promise<NodeInfo> {
    return toNode(await this.request<WireNode>("GET", "node", this.data({ id }), signal));
  }

  async resolve(path: string, signal?: AbortSignal): Promise<NodeInfo> {
    return toNode(await this.request<WireNode>("GET", "resolve", this.data({ path }), signal));
  }

  async children(id: number, offset: number, limit: number, signal?: AbortSignal): Promise<ChildrenPage> {
    const body = await this.request<WireChildren>("GET", "children", this.data({ id, offset, limit }), signal);
    return {
      scanId: body.scan_id,
      id: body.id,
      total: body.total,
      offset: body.offset,
      items: body.items.map(
        (c): ChildItem => ({
          id: c.id,
          name: c.name,
          kind: c.kind,
          allocated: c.allocated,
          logical: c.logical,
          files: c.files,
          group: c.group,
          created: c.created ?? null,
          modified: c.modified ?? null,
          ...(c.not_entered === true ? { notEntered: true } : {}),
          ...(c.deletable !== undefined ? { deletable: c.deletable, protected: c.protected ?? null } : {}),
        }),
      ),
    };
  }

  async treemap(req: TreemapRequest, signal?: AbortSignal): Promise<TreemapLayout> {
    const query = this.data({
      id: req.id,
      w: Math.round(req.w),
      h: Math.round(req.h),
      min_px: req.minPx,
      max_rects: req.maxRects,
      metric: req.metric,
      collapse: req.collapse === undefined ? undefined : req.collapse ? 1 : 0,
      label_w: req.labelW,
      label_h: req.labelH,
      places: req.places ? 1 : undefined,
      entities: req.places && req.entities ? 1 : undefined,
      set: req.set ? 1 : undefined,
    });
    const body = await this.request<WireTreemap>("GET", "treemap", query, signal);
    const start = performance.now();
    const placesStamp = req.places ? body.rules ?? null : null;
    const places = new Map<number, PlaceRule>();
    if (placesStamp) {
      // The wire format shares a rule across nodes. Keep the same object for each reference.
      const rules = (body.place_rules ?? []).map(toPlaceRule);
      for (const [key, index] of Object.entries(body.places ?? {})) {
        const id = Number(key);
        if (!Number.isSafeInteger(id) || id < 0 || String(id) !== key) continue;
        if (Number.isInteger(index) && index >= 0 && index < rules.length) places.set(id, rules[index]!);
      }
    }
    const layout = buildLayout({
      scanId: body.scan_id,
      rootId: body.id,
      width: body.w,
      height: body.h,
      truncated: body.truncated,
      rects: body.rects,
      labels: body.labels,
      chains: body.chains ?? {},
      values: body.values ?? {},
      places,
      placesStamp,
      entities: body.entities ?? null,
      set: req.set && body.set ? { revision: body.set.revision, hidden: body.set.hidden, hiddenAllocated: body.set.hidden_allocated } : null,
    });
    span("treemap:build", start);
    return layout;
  }

  async breakdown(id: number, signal?: AbortSignal): Promise<Breakdown> {
    const body = await this.request<WireBreakdown>("GET", "breakdown", this.data({ id }), signal);
    return {
      scanId: body.scan_id,
      id: body.id,
      groups: body.groups.map((g) => ({ group: g.group, allocated: g.allocated, logical: g.logical, files: g.files })),
      ages: (body.ages ?? []).map((a) => ({ age: a.age, allocated: a.allocated, logical: a.logical, files: a.files })),
    };
  }

  /** Items whose name has every word of the query, best first; under a node, or the whole scan. */
  async search(q: string, limit: number, signal?: AbortSignal, under?: number): Promise<SearchPage> {
    return toSearchPage(await this.request<WireSearch>("GET", "search", this.data({ q, limit, under }), signal));
  }

  async reveal(id: number): Promise<void> {
    await this.request("POST", "reveal", this.data({ id }));
  }

  /** Asks the server to delete a node of the pinned scan. The server confirms in a system dialog; follow it with deleteProgress. */
  async deleteItem(id: number, attempt?: number): Promise<void> {
    await this.request("POST", "delete", this.pinned({ id, attempt }));
  }

  async deleteProgress(): Promise<DeleteProgress> {
    const p = await this.request<WireDeleteProgress>("GET", "delete");
    return {
      state: p.state,
      attempt: p.attempt,
      busy: p.busy,
      id: p.id,
      scanId: p.scan_id,
      path: p.path,
      total: { files: p.total.files, bytes: p.total.bytes },
      removed: { files: p.removed.files, bytes: p.removed.bytes },
      current: p.current,
      errors: p.errors,
      causes: toCauses(p.causes),
      messages: [...p.messages],
      problem: p.problem,
      logError: p.log_error ?? null,
      result: p.result && { scanId: p.result.scan_id, parentId: p.result.parent_id },
      rescan: p.rescan,
      elapsedMs: p.elapsed_ms,
    };
  }

  /** The delete set; with check the server also looks at each place on disk (slower). */
  async deleteSet(check = false): Promise<SetView> {
    return toSetView(await this.request<WireSetView>("GET", "set", check ? { check: 1 } : {}));
  }

  /** Adds a node of the pinned scan to the delete set. */
  async addToSet(id: number, revision: number): Promise<SetEdit> {
    return this.request<SetEdit>("POST", "set/add", this.pinned({ id, revision }));
  }

  async markDriveFolder(id: number, scan: number, revision: number): Promise<SetEdit> {
    if (this.tree !== null) throw new ApiError(403, "not_supported", "Only local folders can be reviewed.");
    if (scan !== this.pinnedScan) throw new StaleScanError(this.pinnedScan);
    return this.request<SetEdit>("POST", "set/mark-drive-folder", { id, scan, revision });
  }

  /** Marks a node of the pinned scan, inside a place of the set, as kept. */
  async keepInSet(id: number, revision: number): Promise<SetEdit> {
    return this.request<SetEdit>("POST", "set/keep", this.pinned({ id, revision }));
  }

  /** One request, one revision and one Undo even when a group exceeds the URL budget. */
  async removeFromSet(entries: number | readonly number[], revision: number, view?: SetView | null): Promise<number> {
    const ids = typeof entries === "number" ? [entries] : entries;
    const entry = ids.join(",");
    // URLSearchParams escapes each comma as %2C. Leave room for the remote route and revision.
    const query: Query = ids.length <= 1000 && entry.length + 2 * (ids.length - 1) <= 7000
      ? { entry, revision }
      : { selection: memberSelection(ids, revision, view), revision };
    return (await this.request<{ revision: number }>("POST", "set/remove", query)).revision;
  }

  /** Puts back the set as before its newest change, when `revision` is still the current one. */
  async undoSet(revision: number): Promise<number> {
    return (await this.request<{ revision: number }>("POST", "set/undo", { revision })).revision;
  }

  async unkeepInSet(entry: number, revision: number): Promise<number> {
    return (await this.request<{ revision: number }>("POST", "set/unkeep", { entry, revision })).revision;
  }

  async clearSet(revision: number): Promise<number> {
    return (await this.request<{ revision: number }>("POST", "set/clear", { revision })).revision;
  }

  /** Starts the delete of the whole set; the server confirms in one system dialog. */
  async deleteTheSet(scan: number, revision: number, attempt?: number): Promise<void> {
    await this.request("POST", "set/delete", { scan, revision, attempt });
  }

  async setDeleteProgress(): Promise<SetDeleteProgress> {
    return toSetDeleteProgress(await this.request<WireSetDeleteProgress>("GET", "set/delete"));
  }

  /** The rule groups, the errors of rule files, and the counts of a folder of the pinned scan (null: the root of the newest scan). */
  async rules(folder: number | null = null): Promise<RulesView> {
    return toRulesView(await this.request<WireRules>("GET", "rules", folder === null ? {} : this.pinned({ id: folder })));
  }

  /** Recognized items at or inside a folder of the pinned scan, largest first. */
  async rulePlaces(query: { folder: number; group?: string; offset?: number; limit?: number }, signal?: AbortSignal): Promise<PlacesPage> {
    const q = this.data({ id: query.folder, group: query.group, offset: query.offset, limit: query.limit });
    return toPlacesPage(await this.request<WirePlaces>("GET", "rules/places", q, signal));
  }

  async reloadRules(): Promise<number> {
    return (await this.request<{ revision: number }>("POST", "rules/reload")).revision;
  }

  async setRuleOff(rule: string, off: boolean): Promise<number> {
    return (await this.request<{ revision: number }>("POST", "rules/rule", { rule, off: off ? 1 : 0 })).revision;
  }

  private pinned(query: Query): Query {
    this.session.throwIfAborted();
    if (this.pinnedScan === null) throw new ApiError(503, "not_ready", "The first scan is not done yet.");
    return { ...query, scan: this.pinnedScan };
  }

  private data(query: Query): Query {
    return this.pinnedScan === null ? query : { ...query, scan: this.pinnedScan };
  }

  private async request<T>(method: string, endpoint: string, query: Query = {}, signal?: AbortSignal): Promise<T> {
    this.session.throwIfAborted();
    // This deadline covers one HTTP exchange, never the native dialog or removal.
    const signals = [this.session];
    if (signal) signals.push(signal);
    if (method === "GET" && query.scan !== undefined) signals.push(this.scanReads.signal);
    const removal = endpoint === "delete" || endpoint === "set/delete";
    if (removal) signals.push(AbortSignal.timeout(15_000));
    else if (method === "GET") signals.push(AbortSignal.timeout(30_000));
    const params = new URLSearchParams();
    for (const [key, value] of Object.entries(query)) {
      if (value !== undefined) params.set(key, String(value));
    }
    const route = routePath(endpoint, this.tree);
    // Whole-server commands on a remote page address the local broker.
    if (this.instance && endpoint !== "status" && (!this.tree || route !== endpoint)) {
      params.set("map_instance", this.instance);
    }
    const qs = params.toString();
    const url = `${this.baseUrl}/api/v1/${route}${qs ? `?${qs}` : ""}`;
    const init: RequestInit = {
      method, headers: { [TOKEN_HEADER]: this.token }, cache: "no-store",
      signal: signals.length === 1 ? this.session : AbortSignal.any(signals),
    };
    const start = performance.now();
    const response = await this.fetchFn(url, init);
    init.signal?.throwIfAborted();
    if (response.ok) {
      if (response.status === 204) return undefined as T;
      const text = await response.text();
      init.signal?.throwIfAborted();
      const got = performance.now();
      const body = (text ? JSON.parse(text) : undefined) as T;
      if (endpoint === "treemap") {
        span("treemap:fetch", start, got);
        span("treemap:parse", got);
      }
      return body;
    }
    const error = await toError(response);
    init.signal?.throwIfAborted();
    // Some views intentionally ignore a failed background request.
    if (isForbidden(error)) this.expire();
    else if (error.status === 409 && error.code === "map_replaced")
      this.expire(new MapReplacedError(removal && method === "POST"));
    throw error;
  }
}

async function toError(response: Response): Promise<ApiError> {
  let body: { error?: string; message?: string; scan_id?: number | null } = {};
  try {
    body = ((await response.json()) ?? {}) as typeof body;
  } catch {
    // A body that is not JSON still gives a usable error from the status.
  }
  const code = body.error ?? `http_${response.status}`;
  if (response.status === 409 && code === "stale_scan") return new StaleScanError(body.scan_id ?? null);
  if (response.status === 503 && code === "not_ready") return new NotReadyError(body.message ?? "");
  return new ApiError(response.status, code, body.message ?? "");
}

function toNode(n: WireNode): NodeInfo {
  return {
    scanId: n.scan_id,
    id: n.id,
    name: n.name,
    path: n.path,
    kind: n.kind,
    allocated: n.allocated,
    logical: n.logical,
    files: n.files,
    dirs: n.dirs,
    created: n.created ?? null,
    modified: n.modified ?? null,
    deletable: n.deletable ?? false,
    protected: n.protected ?? null,
    ...(n.can_review_owner === true ? { canReviewOwner: true } : {}),
    ancestors: n.ancestors.map((a) => ({ id: a.id, name: a.name })),
    rules: toNodeRules(n),
    ...(n.not_entered === true ? { notEntered: true } : {}),
  };
}

interface WireShape {
  finished_unix_ms: number;
  w: number;
  h: number;
  rects: WireRect[];
  labels: Record<string, string>;
}

interface WireStatus {
  map_instance?: string;
  state: ScanStatus["state"];
  root_path: string;
  system?: ScanStatus["system"];
  scan_id: number | null;
  scanning: {
    files: number;
    dirs: number;
    allocated: number;
    elapsed_ms: number;
    expected?: { items: number; source: "last_scan" | "volume" } | null;
    map?: { revision: number; final?: boolean } | null;
  } | null;
  ready: {
    files: number;
    dirs: number;
    allocated: number;
    logical: number;
    errors: number;
    elapsed_ms: number;
    finished_unix_ms: number;
    reader?: "walk" | "mft";
    fallback?: string | null;
    not_entered?: { count: number; items: { id: number; path: string }[] };
    access_denied?: number;
    shared_clones?: boolean;
    read_errors?: NonNullable<ScanStatus["ready"]>["readErrors"];
  } | null;
  error: string | null;
  cancelled?: boolean;
  volume?: { total: number; free: number } | null;
  reveal_enabled?: boolean;
  delete_enabled?: boolean;
  review_enabled?: boolean;
  delete_state?: DeleteState;
  set?: { revision: number; places: number } | null;
  set_delete_state?: DeleteState;
  build?: string;
  rules?: { revision: number; state: "ready" | "matching"; errors: number } | null;
  shape?: { finished_unix_ms: number; named: boolean } | null;
  last_scan_saved?: boolean;
  ssh_sources?: boolean;
  ssh_bundle_missing?: boolean;
  remote?: WireRemote;
}

interface WireDeleteProgress {
  state: DeleteState;
  attempt?: number;
  busy?: boolean;
  id: number | null;
  scan_id: number | null;
  path: string | null;
  total: { files: number; bytes: number };
  removed: { files: number; bytes: number };
  current: string | null;
  errors: number;
  causes?: WireCauses | null;
  messages: string[];
  problem: string | null;
  log_error?: string | null;
  result: { scan_id: number; parent_id: number } | null;
  rescan: boolean;
  elapsed_ms: number;
}

interface WireNode extends WireNodeRules {
  scan_id: number;
  id: number;
  name: string;
  path: string;
  kind: Kind;
  allocated: number;
  logical: number;
  files: number;
  dirs: number;
  created?: number | null;
  modified?: number | null;
  deletable?: boolean;
  protected?: string | null;
  can_review_owner?: boolean;
  ancestors: { id: number; name: string }[];
  not_entered?: boolean;
}

interface WireChildren {
  scan_id: number;
  id: number;
  total: number;
  offset: number;
  items: {
    id: number;
    name: string;
    kind: Kind;
    allocated: number;
    logical: number;
    files: number;
    group: number;
    created?: number | null;
    modified?: number | null;
    not_entered?: boolean;
    deletable?: boolean;
    protected?: string;
  }[];
}

interface WireTreemap {
  scan_id: number;
  id: number;
  w: number;
  h: number;
  truncated: boolean;
  rects: WireRect[];
  labels: Record<string, string>;
  chains?: Record<string, number[]>;
  values?: Record<string, number>;
  rules?: RulesStamp;
  places?: Record<string, number>;
  place_rules?: WirePlaceRule[];
  entities?: Record<string, EntityRef>;
  set?: { revision: number; hidden: number; hidden_allocated: number };
}

interface WireBreakdown {
  scan_id: number;
  id: number;
  groups: { group: number; allocated: number; logical: number; files: number }[];
  ages?: { age: number; allocated: number; logical: number; files: number }[];
}
