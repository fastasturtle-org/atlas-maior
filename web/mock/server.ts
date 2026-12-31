import { Kind, type Metric, type ReadError, type ScanSystem } from "../src/api/types.ts";
import { systemMount } from "../src/model/cross.ts";
import { layoutTreemap, type MockTreemap } from "./layout.ts";
import { LiveScan, olderTree } from "./livescan.ts";
import { cutsOf, filesOf, MockSet } from "./deleteset.ts";
import type { MockHosts } from "./hosts.ts";
import { MockRules } from "./rules.ts";
import { searchBody, searchWords } from "./search.ts";
import { ancestorsOf, includeMounts, MOCK_GROUPS, type MockNode, type MockTree } from "./tree.ts";

export interface MockRequest {
  method: string;
  /** Path and query, e.g. "/api/v1/node?id=3". */
  url: string;
  headers: Record<string, string | undefined>;
}

export interface MockResponse {
  /** 0: no answer at all, as from a server that is not running. */
  status: number;
  body?: unknown;
}

export interface MockServerOptions {
  token: string;
  rootPath: string;
  /** Builds the tree of scan number n (1, 2, ...), without the paths deleted so far. */
  makeTree: (scanNumber: number, deleted: readonly string[]) => MockTree;
  /** How long a scan takes. */
  scanMs: number;
  now?: () => number;
  /** Scan numbers that fail instead of giving a tree. */
  failingScans?: readonly number[];
  system?: ScanSystem;
  sshBundleMissing?: boolean;
  firstReadErrors?: { count: number; denied?: number; items: ReadError[] };
  onReveal?: (path: string) => void;
  /** As a server on Linux: no Reveal. */
  noReveal?: boolean;
  /** As `maior serve --allow-delete`. The answer of the system dialog is simulated. */
  delete?: MockDeleteOptions;
  review?: boolean;
  reviewableDriveFolder?: string;
  /** After each scan and each change of the rules, the rules match this long (state "matching"). */
  rulesMatchMs?: number;
  /** The server is gone for a while (no answer at all), then answers with a new build id. */
  outage?: { afterMs: number; forMs: number };
  /** A scan without a tree before it estimates this many items from the volume; without it, no estimate. */
  firstEstimate?: number;
  /** A shape of the last scan, that long ago, for the pale map of the first scan; its names come after namesMs. */
  shape?: { agoMs: number; namesMs: number };
  /**
   * The live map of each scan (add-live-scan-map): the first scan starts from the shape
   * of an older state of its tree, or from nothing on a first run; a rescan from the tree before.
   */
  live?: { firstRun: boolean };
}

export interface MockDeleteOptions {
  answer: "confirm" | "cancel";
  /** How long the dialog waits for its answer, and how long the removal takes. */
  confirmMs: number;
  removeMs: number;
  /** Items that cannot be removed: the delete fails in part and starts a rescan. */
  errors?: number;
  /** Places of the set that the set delete skips, as changed since the scan. */
  skip?: (path: string) => boolean;
  /** The job fails as a whole with this problem (the server failed); nothing is removed. */
  problem?: string;
  /** Why the delete log could not be written, given when a job ends. */
  logError?: string;
  /** The share of the set that is gone when the removal starts (0 to 1), to show a delete in the middle. */
  startShare?: number;
  /** File counts of the set delete progress times this, as from a large real tree. */
  countScale?: number;
  /** The largest item of a set delete is deleted in part, with these counts and one cause for every error. */
  part?: { files: number; removed: number; errors: number; causes: { denied: number; locked: number }; why: readonly string[] };
}

interface SetMemberJob {
  path: string;
  cuts: string[];
  files: number;
  bytes: number;
  skipped: boolean;
}

interface SetJob {
  state: DeleteJob["state"];
  attempt?: number;
  problem: string | null;
  scanId: number;
  startedAt: number;
  removingAt: number;
  members: SetMemberJob[];
  result: { scan_id: number } | null;
}

interface DeleteJob {
  state: "confirming" | "removing" | "done" | "cancelled" | "failed";
  attempt?: number;
  node: MockNode;
  scanId: number;
  startedAt: number;
  removingAt: number;
  result: { scan_id: number; parent_id: number } | null;
  problem: string | null;
}

interface RunningScan {
  number: number;
  startedAt: number;
  mount?: { id: number; path: string; tree: MockTree };
}

interface ReadyScan {
  scanId: number;
  tree: MockTree;
  errors?: MockServerOptions["firstReadErrors"];
  elapsedMs: number;
  finishedAt: number;
}

const TOKEN_HEADER = "x-maior-token";
const MAX_LIMIT = 1000;
const MAX_RECTS = 100000;
const MAX_SIDE = 16384;

/** The errors by cause as the server gives them; the rest of the errors are "other". */
function wireCauses(errors: number, denied: number, locked: number): { permission_denied: number; locked: number; other: number } {
  return { permission_denied: denied, locked, other: Math.max(0, errors - denied - locked) };
}

class HttpError extends Error {
  constructor(
    readonly status: number,
    readonly body: Record<string, unknown>,
  ) {
    super(String(body.error));
  }
}

/** An in-memory model of the server API, close to the contract in shapes and errors. */
export class MockServer {
  private instance = crypto.randomUUID().replaceAll("-", "");
  private readonly now: () => number;
  private running: RunningScan | null;
  private ready: ReadyScan | null = null;
  private scanCount = 1;
  /** The id of the page files, as the status gives it; a test changes it to pretend a restart. */
  build = "mock";
  private failure: "mount" | "scan" | null = null;
  /** The shape of the last scan until the first tree, and whether a shape file is saved. */
  private shape: MockTree | null = null;
  private shapeSaved = false;
  /** The last scan was stopped. */
  private cancelled = false;
  private readonly deleted: string[] = [];
  private job: DeleteJob | null = null;
  private setJob: SetJob | null = null;
  private readonly startedAt: number;
  private rulesFrom = 0;
  private liveScan: LiveScan | null = null;
  /** The delete set; a test reads it. */
  readonly set = new MockSet();
  /** The rules and their settings; a test reads and changes them. */
  readonly rules = new MockRules();
  /** False for a server without a rule catalogue. */
  withRules = true;
  /** SSH hosts that this server can open (the status says `ssh_sources`); null: none, as every server before. */
  hosts: MockHosts | null = null;

  constructor(private readonly options: MockServerOptions) {
    this.now = options.now ?? Date.now;
    this.startedAt = this.now();
    this.running = { number: 1, startedAt: this.now() };
    if (options.shape) {
      this.shape = options.makeTree(1, []);
      this.shapeSaved = true;
    }
    this.startLive();
  }

  private get system(): ScanSystem {
    return this.options.system ?? (this.options.noReveal ? "Linux" : "macOS");
  }

  /** Replacing a displayed map locks edits. The older post-delete fixtures keep their review open. */
  private get readOnly(): boolean {
    return !!(this.ready && (this.liveScan || this.running?.mount));
  }

  private makeTree(scan: number): MockTree {
    const paths = this.ready?.tree.crossed?.map((node) => node.path) ?? [];
    return includeMounts(this.options.makeTree(scan, this.deleted), paths, scan);
  }

  /** The live map of the scan that just started. */
  private startLive(): void {
    const live = this.options.live;
    const run = this.running;
    if (!live || !run || run.mount) {
      this.liveScan = null;
      return;
    }
    const tree = this.makeTree(run.number);
    const before = this.ready?.tree ?? (live.firstRun ? null : olderTree(tree).tree);
    const scanMs = this.options.scanMs;
    // The time between the end of the walk and the tree ("Drawing the map"): at least 1.5 s, as for a large tree.
    this.liveScan = new LiveScan(before, tree, { scanMs, drawMs: Math.max(1500, Math.round(scanMs * 0.04)) });
    if (!live.firstRun) this.shapeSaved = true;
  }

  /** The live map at this moment of the running scan, or null. */
  private liveTick(): { scan: LiveScan; tick: number } | null {
    const run = this.running;
    if (!run || !this.liveScan) return null;
    return { scan: this.liveScan, tick: this.liveScan.tickAt(this.now() - run.startedAt) };
  }

  /** The rules match again from now on (a scan ended, a rule changed). */
  private rulesChanged(): void {
    this.rulesFrom = this.now();
  }

  private rulesMatching(): boolean {
    return this.options.rulesMatchMs !== undefined && this.now() - this.rulesFrom < this.options.rulesMatchMs;
  }

  /** In the outage window: no answer. After it: a new build id, as after a restart. */
  private down(): boolean {
    const outage = this.options.outage;
    if (!outage) return false;
    const since = this.now() - this.startedAt - outage.afterMs;
    if (since >= outage.forMs && !this.build.endsWith("-restarted")) {
      this.build += "-restarted";
      this.instance = crypto.randomUUID().replaceAll("-", "");
    }
    return since >= 0 && since < outage.forMs;
  }

  /** Scans take 1/factor of their time (a token with "+x4"); call it before the first request. */
  speedUp(factor: number): void {
    this.options.scanMs = Math.max(1, Math.round(this.options.scanMs / factor));
    this.startLive();
  }

  /** Ends a running scan at once (for tests). */
  finishScan(): void {
    if (this.running) this.running.startedAt = this.now() - this.options.scanMs;
    this.advance();
  }

  get currentTree(): MockTree | null {
    return this.ready?.tree ?? null;
  }

  handle(request: MockRequest): MockResponse {
    if (this.down()) return { status: 0 };
    try {
      return this.route(request);
    } catch (e) {
      if (e instanceof HttpError) return { status: e.status, body: e.body };
      return { status: 500, body: { error: "internal", message: String(e) } };
    }
  }

  private advance(): void {
    const run = this.running;
    if (!run) return;
    const elapsed = this.now() - run.startedAt;
    if (elapsed < this.options.scanMs) return;
    this.running = null;
    this.liveScan = null;
    this.cancelled = false;
    if (this.options.failingScans?.includes(run.number)) {
      this.failure = run.mount ? "mount" : "scan";
      return;
    }
    this.failure = null;
    this.ready = {
      scanId: run.number, tree: run.mount?.tree ?? this.makeTree(run.number),
      errors: run.mount ? this.ready?.errors : run.number === 1 ? this.options.firstReadErrors : undefined,
      elapsedMs: elapsed, finishedAt: this.now(),
    };
    this.shape = null;
    if (this.options.shape) this.shapeSaved = true;
    this.rulesChanged();
  }

  private advanceDelete(): void {
    const job = this.job;
    const options = this.options.delete;
    if (!job || !options) return;
    const now = this.now();
    if (job.state === "confirming" && now - job.startedAt >= options.confirmMs) {
      job.state = options.answer === "confirm" ? "removing" : "cancelled";
      job.removingAt = now;
    }
    if (job.state !== "removing" || now - job.removingAt < options.removeMs) return;
    if (options.errors || options.problem) {
      job.state = "failed";
      job.problem = options.problem ?? null;
      this.running = { number: ++this.scanCount, startedAt: now };
      return;
    }
    this.deleted.push(job.node.path);
    this.set.forget([job.node.path]);
    const scanId = ++this.scanCount;
    const tree = this.makeTree(scanId);
    this.ready = { scanId, tree, elapsedMs: 0, finishedAt: now };
    const parent = tree.byPath.get(job.node.parent!.path)!;
    job.state = "done";
    job.result = { scan_id: scanId, parent_id: parent.id };
  }

  private logError(state: DeleteJob["state"]): string | null {
    return state === "done" || state === "failed" ? (this.options.delete?.logError ?? null) : null;
  }

  private reviewing(): boolean {
    return !!this.options.delete || !!this.options.review;
  }

  private deleting(): boolean {
    const runs = (state: DeleteJob["state"] | undefined) => state === "confirming" || state === "removing";
    return runs(this.job?.state) || runs(this.setJob?.state);
  }

  private advanceSetDelete(): void {
    const job = this.setJob;
    const options = this.options.delete;
    if (!job || !options) return;
    const now = this.now();
    if (job.state === "confirming" && now - job.startedAt >= options.confirmMs) {
      job.state = options.answer === "confirm" ? "removing" : "cancelled";
      job.removingAt = now;
    }
    if (job.state !== "removing" || now - job.removingAt < options.removeMs) return;
    if (options.problem) {
      job.state = "failed";
      job.problem = options.problem;
      this.running = { number: ++this.scanCount, startedAt: now };
      return;
    }
    const errors = options.errors ?? options.part?.errors ?? 0;
    // As the server: an item with errors stays marked; what was removed is gone from the next tree.
    const removed = job.members.filter((m, i) => !m.skipped && !(errors > 0 && i === 0));
    this.set.forget(removed.map((m) => m.path));
    this.set.dropUndo();
    if (errors) {
      job.state = "failed";
      this.deleted.push(...removed.flatMap((m) => m.cuts));
      this.running = { number: ++this.scanCount, startedAt: now };
      return;
    }
    this.deleted.push(...removed.flatMap((m) => m.cuts));
    const scanId = ++this.scanCount;
    this.ready = { scanId, tree: this.makeTree(scanId), elapsedMs: 0, finishedAt: now };
    job.state = "done";
    job.result = { scan_id: scanId };
  }

  private startSetDelete(q: URLSearchParams): MockResponse {
    if (this.deleting()) throw new HttpError(409, { error: "delete_running", message: "another delete runs" });
    if (this.running) throw new HttpError(409, { error: "scan_running", message: "a scan runs" });
    if (q.get("scan") === null) throw badParam("scan");
    const scan = this.dataScan(q);
    const attempt = deleteAttempt(q);
    this.checkRevision(q);
    const members: SetMemberJob[] = [];
    for (const m of this.set.members) {
      const node = scan.tree.byPath.get(m.path);
      if (!node) continue;
      const kept = m.kept.map((k) => scan.tree.byPath.get(k.path)).filter((n) => n !== undefined);
      const keptBytes = kept.reduce((sum, n) => sum + n.allocated, 0);
      const keptFiles = kept.reduce((sum, n) => sum + filesOf(n), 0);
      members.push({
        path: m.path,
        cuts: cutsOf(node, kept.map((n) => n.path)),
        files: filesOf(node) - keptFiles,
        bytes: node.allocated - keptBytes,
        skipped: this.options.delete!.skip?.(m.path) ?? false,
      });
    }
    if (members.length === 0) throw new HttpError(409, { error: "set_empty", message: "no marked item is in the last scan" });
    members.sort((a, b) => b.bytes - a.bytes);
    this.setJob = { state: "confirming", attempt, problem: null, scanId: scan.scanId, startedAt: this.now(), removingAt: 0, members, result: null };
    return { status: 202, body: { started: true } };
  }

  private setDeleteProgress(): unknown {
    const job = this.setJob;
    const zero = { files: 0, bytes: 0 };
    if (!job) {
      return { state: "idle", busy: this.deleting() || undefined, scan_id: null, total: { places: 0, ...zero }, removed: zero, current: null, members: [], errors: 0, problem: null, log_error: null, result: null, rescan: false, elapsed_ms: 0 };
    }
    const options = this.options.delete!;
    const start = options.startShare ?? 0;
    const running = start + (1 - start) * Math.min(1, (this.now() - job.removingAt) / options.removeMs);
    const share = job.problem ? 0 : job.state === "removing" ? running : job.state === "done" || job.state === "failed" ? 1 : 0;
    const partFail = job.state === "failed" && !job.problem ? (options.part ?? null) : null;
    const errors = job.state === "failed" && !job.problem ? (options.errors ?? options.part?.errors ?? 0) : 0;
    const scale = options.countScale ?? 1;
    const totalBytes = job.members.reduce((sum, m) => sum + m.bytes, 0);
    let before = 0;
    let current: number | null = null;
    const members = job.members.map((m, i) => {
      const start = before / Math.max(1, totalBytes);
      before += m.bytes;
      const end = before / Math.max(1, totalBytes);
      const part = Math.min(1, Math.max(0, (share - start) / Math.max(1e-9, end - start)));
      let state = job.state === "confirming" || job.state === "cancelled" ? "waiting" : job.problem ? "not_reached" : part >= 1 ? "removed" : part > 0 ? "removing" : "waiting";
      if (m.skipped && state !== "waiting") state = "skipped";
      if (state === "removing") current = i;
      const failed = errors > 0 && i === 0;
      const done = state === "removed" || state === "removing" ? part : 0;
      if (failed && partFail) {
        const name = m.path.slice(m.path.lastIndexOf("/") + 1);
        return {
          path: m.path,
          state: "failed",
          reason: null,
          estimate: { files: partFail.files, bytes: m.bytes },
          removed: { files: partFail.removed, bytes: Math.round((m.bytes * partFail.removed) / partFail.files) },
          errors: partFail.errors,
          causes: wireCauses(partFail.errors, partFail.causes.denied, partFail.causes.locked),
          messages: Array.from({ length: 20 }, (_, k) => `${name}/bazel-out/darwin_arm64-fastbuild/bin/external/pkg${k}/lib.a: ${partFail.why[k % partFail.why.length]}`),
        };
      }
      return {
        path: m.path,
        state: failed ? "failed" : state,
        reason: state === "skipped" ? `${m.path} changed since the scan; rescan first` : null,
        estimate: { files: m.files * scale, bytes: m.bytes },
        removed: { files: Math.round(m.files * scale * done), bytes: Math.round(m.bytes * done) },
        errors: failed ? errors : 0,
        causes: wireCauses(failed ? errors : 0, failed ? errors : 0, 0),
        messages: failed ? Array.from({ length: Math.min(errors, 20) }, (_, k) => `${m.path}/locked-${k}: Permission denied`) : [],
      };
    });
    const sum = (key: "files" | "bytes", part: "estimate" | "removed") => members.reduce((total, m) => total + m[part][key], 0);
    return {
      state: job.state,
      attempt: job.attempt,
      busy: this.deleting() || undefined,
      scan_id: job.scanId,
      total: { places: members.length, files: sum("files", "estimate"), bytes: sum("bytes", "estimate") },
      removed: { files: sum("files", "removed"), bytes: sum("bytes", "removed") },
      current,
      members,
      errors,
      causes: wireCauses(errors, partFail ? partFail.causes.denied : errors, partFail ? partFail.causes.locked : 0),
      problem: job.problem,
      log_error: this.logError(job.state),
      result: job.result,
      rescan: errors > 0 || job.problem !== null,
      elapsed_ms: this.now() - job.startedAt,
    };
  }

  private editSet(q: URLSearchParams, keep: boolean): MockResponse {
    if (this.deleting()) throw new HttpError(409, { error: "delete_running", message: "a delete runs" });
    if (q.get("scan") === null) throw badParam("scan");
    const scan = this.dataScan(q);
    const node = this.nodeById(scan, q);
    const reason = refusalOf(node);
    if (reason && (!keep || !node.parent)) throw new HttpError(409, { error: "protected", message: `${reason} cannot be deleted` });
    const edit = keep ? this.set.keep(node.path) : this.set.add(node.path);
    if (edit === "not_in_set") throw new HttpError(409, { error: "not_in_set", message: "the item is not inside a marked item" });
    return ok({ ...edit, revision: this.set.revision });
  }

  /** Members at or inside the node of a map of the set without a rect of their own or a place in a chain. */
  private hiddenMembers(tree: MockTree, node: MockNode, map: MockTreemap) {
    const shown = new Set<number>([...map.rects.map((r) => r[0]), ...Object.values(map.chains).flat()]);
    let hidden = 0;
    let hiddenAllocated = 0;
    for (const m of this.set.members) {
      const member = tree.byPath.get(m.path);
      if (!member || shown.has(member.id)) continue;
      if (member !== node && !member.path.startsWith(node.path.endsWith("/") ? node.path : `${node.path}/`)) continue;
      hidden++;
      hiddenAllocated += member.allocated - m.kept.reduce((sum, k) => sum + (tree.byPath.get(k.path)?.allocated ?? 0), 0);
    }
    return { hidden, hidden_allocated: hiddenAllocated };
  }

  private changeSet(change: () => boolean): MockResponse {
    if (this.deleting()) throw new HttpError(409, { error: "delete_running", message: "a delete runs" });
    if (!change()) throw new HttpError(404, { error: "not_found", message: "no such item in the list" });
    return ok({ revision: this.set.revision });
  }

  private rulesRoute(endpoint: string, q: URLSearchParams): MockResponse {
    const requireRules = () => {
      if (!this.withRules) throw new HttpError(404, { error: "no_rules", message: "this server has no rules" });
    };
    const changed = () => {
      this.rules.changed();
      this.rulesChanged();
      return ok({ revision: this.rules.revision });
    };
    switch (endpoint) {
      case "GET /api/v1/rules":
      case "GET /api/v1/rules/groups": {
        requireRules();
        if (!q.has("id") && !q.has("scan")) {
          return ok(this.rules.listing(this.ready?.tree ?? null, this.ready?.scanId ?? null, this.rulesMatching()));
        }
        const scan = this.dataScan(q);
        return ok(this.rules.listing(scan.tree, scan.scanId, this.rulesMatching(), this.folderOf(scan, q)));
      }
      case "GET /api/v1/rules/places": {
        requireRules();
        const scan = this.dataScan(q);
        for (const key of q.keys()) {
          if (!["scan", "id", "offset", "limit", "group"].includes(key)) throw badParam(key);
        }
        const offset = intParam(q, "offset", 0, 0, 0xffff_ffff);
        const limit = intParam(q, "limit", 100, 1, MAX_LIMIT);
        const folder = this.folderOf(scan, q);
        if (this.rulesMatching()) throw new HttpError(409, { error: "rules_pending", message: "Atlas Maior is still checking the rules. Try again soon." });
        return ok(this.rules.placesBody(scan.tree, scan.scanId, folder, q.get("group") ?? "", offset, limit));
      }
      case "POST /api/v1/rules/reload":
        requireRules();
        return changed();
      case "POST /api/v1/rules/rule": {
        requireRules();
        const rule = q.get("rule");
        if (rule === null) throw badParam("rule");
        const off = intParam(q, "off", undefined, 0, 1);
        if (!this.rules.ruleKnown(rule)) throw new HttpError(404, { error: "not_found", message: `no rule '${rule}'` });
        if (off) this.rules.off.add(rule);
        else this.rules.off.delete(rule);
        return changed();
      }
      default:
        throw new HttpError(404, { error: "not_found", message: "no such endpoint" });
    }
  }

  private checkRevision(q: URLSearchParams): void {
    const revision = intParam(q, "revision", undefined, 0, Number.MAX_SAFE_INTEGER);
    if (revision !== this.set.revision) throw new HttpError(409, { error: "stale_revision", message: "The marks changed." });
  }

  private canReviewOwner(node: MockNode): boolean {
    return this.reviewing() && this.options.system === "Windows" && /^[A-Za-z]:\/$/.test(this.options.rootPath) &&
      node.path === this.options.reviewableDriveFolder && node.parent === this.ready?.tree.root &&
      node.kind === Kind.Dir && !node.notEntered && node.protected === "a folder owned by another user or group";
  }

  private setRoute(endpoint: string, q: URLSearchParams): MockResponse | null {
    if (endpoint.startsWith("POST ") && !endpoint.endsWith("/delete")) {
      if (this.readOnly) throw new HttpError(409, { error: "scan_running", message: "a scan runs" });
      this.checkRevision(q);
    }
    const entry = () => intParam(q, "entry", undefined, 1, Number.MAX_SAFE_INTEGER);
    switch (endpoint) {
      case "GET /api/v1/set": {
        const tree = this.ready?.tree ?? null;
        const ruleOf = (node: MockNode) => (tree && this.withRules ? this.rules.memberRule(tree, node) : null);
        return ok(this.set.view(tree, this.ready?.scanId ?? null, ruleOf));
      }
      case "POST /api/v1/set/add":
        return this.editSet(q, false);
      case "POST /api/v1/set/mark-drive-folder": {
        for (const key of ["id", "scan", "revision"]) if (q.getAll(key).length !== 1) throw badParam(key);
        if (q.size !== 3) throw badParam("query");
        if (this.deleting()) throw new HttpError(409, { error: "delete_running", message: "a delete runs" });
        if (this.running) throw new HttpError(409, { error: "scan_running", message: "a scan runs" });
        const node = this.nodeById(this.dataScan(q), q);
        if (!this.canReviewOwner(node)) throw new HttpError(409, { error: "protected", message: "This folder cannot be reviewed." });
        return ok({ ...this.set.markDriveFolder(node.path), revision: this.set.revision });
      }
      case "POST /api/v1/set/keep":
        return this.editSet(q, true);
      case "POST /api/v1/set/remove": {
        const entries = entryList(q, this.set.members);
        if (this.deleting()) throw new HttpError(409, { error: "delete_running", message: "a delete runs" });
        const removed = this.set.removeEntries(entries);
        if (removed === 0) throw new HttpError(404, { error: "not_found", message: "no such marked item" });
        return ok({ removed, revision: this.set.revision });
      }
      case "POST /api/v1/set/undo": {
        const revision = intParam(q, "revision", undefined, 0, Number.MAX_SAFE_INTEGER);
        if (this.deleting()) throw new HttpError(409, { error: "delete_running", message: "a delete runs" });
        const done = this.set.undo(revision);
        if (done === "stale_revision") throw new HttpError(409, { error: done, message: "the list changed since; reload it" });
        if (done === "nothing_to_undo") throw new HttpError(409, { error: done, message: "no change of the list to undo" });
        return ok({ revision: done });
      }
      case "POST /api/v1/set/unkeep": {
        const e = entry();
        return this.changeSet(() => this.set.unkeep(e));
      }
      case "POST /api/v1/set/clear":
        return this.changeSet(() => (this.set.clear(), true));
      case "POST /api/v1/set/delete":
        return this.startSetDelete(q);
      case "GET /api/v1/set/delete":
        return ok(this.setDeleteProgress());
      default:
        return null;
    }
  }

  private startDelete(q: URLSearchParams): MockResponse {
    if (!this.options.delete) throw deleteOff();
    if (this.deleting()) {
      throw new HttpError(409, { error: "delete_running", message: "another delete runs" });
    }
    if (this.running) throw new HttpError(409, { error: "scan_running", message: "a scan runs" });
    const scan = this.dataScan(q);
    if (q.get("scan") === null) throw badParam("scan");
    const node = this.nodeById(scan, q);
    const reason = refusalOf(node);
    if (reason) throw new HttpError(409, { error: "protected", message: `${reason} cannot be deleted` });
    this.job = { state: "confirming", attempt: deleteAttempt(q), node, scanId: scan.scanId, startedAt: this.now(), removingAt: 0, result: null, problem: null };
    return { status: 202, body: { started: true } };
  }

  private deleteProgress(): unknown {
    const job = this.job;
    const empty = { files: 0, bytes: 0 };
    if (!job) {
      return { state: "idle", busy: this.deleting() || undefined, id: null, scan_id: null, path: null, total: empty, removed: empty, current: null, errors: 0, messages: [], problem: null, log_error: null, result: null, rescan: false, elapsed_ms: 0 };
    }
    const options = this.options.delete!;
    const total = { files: job.node.kind === Kind.File ? 1 : job.node.files, bytes: job.node.allocated };
    const share = job.problem ? 0 : job.state === "removing" ? Math.min(1, (this.now() - job.removingAt) / options.removeMs) : job.state === "confirming" || job.state === "cancelled" ? 0 : 1;
    const errors = job.state === "failed" && !job.problem ? (options.errors ?? 0) : 0;
    return {
      state: job.state,
      attempt: job.attempt,
      busy: this.deleting() || undefined,
      id: job.node.id,
      scan_id: job.scanId,
      path: job.node.path,
      total,
      removed: { files: Math.round(total.files * share), bytes: Math.round(total.bytes * share) },
      current: job.state === "removing" ? (job.node.children[0]?.name ?? null) : null,
      errors,
      causes: wireCauses(errors, errors, 0),
      messages: Array.from({ length: Math.min(errors, 20) }, (_, i) => `${job.node.path}/locked-${i}: Permission denied`),
      problem: job.problem,
      log_error: this.logError(job.state),
      result: job.result,
      rescan: errors > 0 || job.problem !== null,
      elapsed_ms: this.now() - job.startedAt,
    };
  }

  private startMount(q: URLSearchParams): MockResponse {
    if (q.size !== 2) throw badParam("query");
    // A scan is uint64. The last uint32 value is reserved for "no node".
    const scanId = q.get("scan") ?? "";
    const id = q.get("id") ?? "";
    if (!/^\d+$/.test(scanId) || BigInt(scanId) > 0xffff_ffff_ffff_ffffn) throw badParam("scan");
    if (!/^\d+$/.test(id) || Number(id) >= 0xffff_ffff) throw badParam("id");
    const scan = this.dataScan(q);
    if (this.running) throw new HttpError(409, { error: "scan_running", message: "a scan runs" });
    if (this.deleting()) throw new HttpError(409, { error: "delete_running", message: "a delete runs" });
    const node = this.nodeById(scan, q);
    if (!node.notEntered || !node.parent || node.kind !== Kind.Dir || node.children.length) {
      throw new HttpError(409, { error: "not_mount", message: "the item is not a skipped mount point" });
    }
    if (this.system === "Windows") throw new HttpError(501, { error: "not_supported", message: "additional mounts are not supported" });
    if (systemMount(node.path, this.system === "Linux")) {
      throw new HttpError(409, { error: "protected_mount", message: "this system mount cannot be scanned" });
    }
    const number = ++this.scanCount;
    // Keep serving the old tree until the new one can be published. Stop and failure just drop the copy.
    const tree = includeMounts(structuredClone(scan.tree), [node.path], number);
    this.running = { number, startedAt: this.now(), mount: { id: node.id, path: node.path, tree } };
    this.cancelled = false;
    this.failure = null;
    return { status: 202, body: { started: true } };
  }

  private route(request: MockRequest): MockResponse {
    const url = new URL(request.url, "http://127.0.0.1");
    if (!url.pathname.startsWith("/api/")) throw new HttpError(404, { error: "not_found", message: "no such path" });
    if (request.headers[TOKEN_HEADER] !== this.options.token) {
      throw new HttpError(403, { error: "forbidden", message: "bad token" });
    }
    const q = url.searchParams;
    // The local broker forwards the remote helper's guard untouched.
    if (!url.pathname.startsWith("/api/v1/trees/") && q.has("map_instance")) {
      if (q.get("map_instance") !== this.instance) throw new HttpError(409, { error: "map_replaced", message: "The map session changed." });
      if (q.getAll("map_instance").length !== 1) throw badParam("map_instance");
      q.delete("map_instance");
    }
    const hostAnswer = this.hosts?.handle(request, this.options.rootPath);
    if (hostAnswer) return hostAnswer;
    this.advance();
    this.advanceDelete();
    this.advanceSetDelete();
    const endpoint = `${request.method} ${url.pathname}`;
    if (url.pathname === "/api/v1/scan/mount") {
      if (request.method !== "POST") throw new HttpError(405, { error: "method_not_allowed", message: "use POST" });
      return this.startMount(q);
    }
    if (SET_ENDPOINTS.has(endpoint)) {
      if (!this.reviewing() || (endpoint.endsWith("/delete") && !this.options.delete)) throw deleteOff();
      return this.setRoute(endpoint, q)!;
    }
    if (endpoint.includes(" /api/v1/rules")) return this.rulesRoute(endpoint, q);
    switch (endpoint) {
      case "GET /api/v1/status":
        return ok(this.status());
      case "GET /api/v1/groups":
        return ok({ groups: MOCK_GROUPS });
      case "POST /api/v1/rescan":
        if (this.deleting()) throw new HttpError(409, { error: "delete_running", message: "a delete runs" });
        if (this.running) throw new HttpError(409, { error: "scan_running", message: "a scan runs" });
        this.running = { number: ++this.scanCount, startedAt: this.now() };
        this.cancelled = false;
        this.failure = null;
        this.startLive();
        return { status: 202, body: { started: true } };
      case "POST /api/v1/scan/cancel":
        if (!this.running) throw new HttpError(409, { error: "no_scan", message: "no scan is running" });
        this.running = null;
        this.liveScan = null;
        this.cancelled = true;
        this.failure = null;
        return { status: 202, body: { stopping: true } };
      case "GET /api/v1/node": {
        const scan = this.dataScan(q);
        const node = this.nodeById(scan, q);
        return this.nodeResponse(scan, node);
      }
      case "GET /api/v1/resolve": {
        const scan = this.dataScan(q);
        const path = q.get("path");
        if (!path) throw badParam("path");
        const node = scan.tree.byPath.get(path);
        if (!node) throw new HttpError(404, { error: "not_found", message: "the path is not in the last scan" });
        return this.nodeResponse(scan, node);
      }
      case "GET /api/v1/children": {
        const scan = this.dataScan(q);
        const node = this.nodeById(scan, q);
        const offset = intParam(q, "offset", 0, 0, Number.MAX_SAFE_INTEGER);
        const limit = intParam(q, "limit", 200, 0, MAX_LIMIT);
        const items = node.children.slice(offset, offset + limit).map((c) => ({
          id: c.id,
          name: c.name,
          kind: c.kind,
          allocated: c.allocated,
          logical: c.logical,
          files: c.kind === Kind.File ? 1 : c.files,
          group: c.kind === Kind.File ? c.group : -1,
          ...(c.notEntered ? { not_entered: true } : {}),
          deletable: this.options.delete !== undefined && refusalOf(c) === null,
          ...(refusalOf(c) !== null ? { protected: refusalOf(c) } : {}),
        }));
        return ok({ scan_id: scan.scanId, id: node.id, total: node.children.length, offset, items });
      }
      case "POST /api/v1/cache/forget":
        this.shape = null;
        this.shapeSaved = false;
        return { status: 204 };
      case "GET /api/v1/shape": {
        const shape = this.shape;
        if (!shape || !this.options.shape) throw new HttpError(404, { error: "no_shape", message: "no shape of the last scan" });
        const w = intParam(q, "w", undefined, 1, MAX_SIDE);
        const h = intParam(q, "h", undefined, 1, MAX_SIDE);
        const labelW = q.has("label_w") ? intParam(q, "label_w", undefined, 0, MAX_SIDE) : undefined;
        const labelH = q.has("label_h") ? intParam(q, "label_h", undefined, 0, MAX_SIDE) : undefined;
        const map = layoutTreemap(shape.root, w, h, {
          minPx: 2,
          maxRects: 50000,
          metric: "allocated",
          collapse: false,
          ...(labelW !== undefined && labelH !== undefined ? { labelW, labelH } : {}),
        });
        // As the server: no node ids, no types or ages, and names only of folders the guided pass found.
        const named = this.now() - this.startedAt >= this.options.shape.namesMs;
        const folders = new Set(map.rects.filter((r) => r[3] === Kind.Dir).map((r) => String(r[0])));
        const labels = named ? Object.fromEntries(Object.entries(map.labels).filter(([id]) => folders.has(id))) : {};
        return ok({
          finished_unix_ms: this.startedAt - this.options.shape.agoMs,
          w,
          h,
          rects: map.rects.filter((r) => r[3] !== Kind.Other).map((r) => [r[0], r[1], r[2], r[3], -1, r[5], r[6], r[7], r[8], -1]),
          labels,
        });
      }
      case "GET /api/v1/scan/map": {
        const live = this.liveTick();
        if (!live) throw new HttpError(404, { error: "no_scan_map", message: "no live map: no scan runs" });
        return ok(live.scan.sizes(live.tick));
      }
      case "GET /api/v1/scan/folder": {
        // The inner map of a folder that the walk has read all of (the fog of the live map).
        const live = this.liveTick();
        if (!live) throw new HttpError(404, { error: "no_scan_map", message: "no live map: no scan runs" });
        const w = intParam(q, "w", undefined, 1, MAX_SIDE);
        const h = intParam(q, "h", undefined, 1, MAX_SIDE);
        const map = live.scan.folderMap(Number(q.get("id")), live.tick, w, h);
        if (!map) throw new HttpError(404, { error: "not_done", message: "the folder is not read yet" });
        return ok({ id: Number(q.get("id")), w, h, rects: map.rects });
      }
      case "GET /api/v1/treemap": {
        const scan = this.dataScan(q);
        const node = this.nodeById(scan, q);
        const w = intParam(q, "w", undefined, 1, MAX_SIDE);
        const h = intParam(q, "h", undefined, 1, MAX_SIDE);
        const minPx = intParam(q, "min_px", 2, 1, MAX_SIDE);
        const maxRects = intParam(q, "max_rects", 50000, 1, MAX_RECTS);
        const metric = q.get("metric") ?? "allocated";
        if (metric !== "allocated" && metric !== "logical") throw badParam("metric");
        const collapse = intParam(q, "collapse", 0, 0, 1) === 1;
        const labelW = q.has("label_w") ? intParam(q, "label_w", undefined, 1, MAX_SIDE) : undefined;
        const labelH = q.has("label_h") ? intParam(q, "label_h", undefined, 1, MAX_SIDE) : undefined;

        const withPlaces = intParam(q, "places", 0, 0, 1) === 1;
        const withEntities = intParam(q, "entities", 0, 0, 1) === 1;
        const withSet = intParam(q, "set", 0, 0, 1) === 1;
        if (withSet && !this.reviewing()) throw deleteOff();
        if (withPlaces && !this.withRules) throw new HttpError(404, { error: "no_rules", message: "this server has no rules" });

        const plainSize = (n: MockNode) => (metric === "logical" ? n.logical : n.allocated);
        const sizeOf = withSet ? this.set.mapSize(scan.tree, plainSize) : undefined;
        const map = layoutTreemap(node, w, h, {
          minPx,
          maxRects,
          metric: metric as Metric,
          collapse,
          ...(sizeOf ? { sizeOf } : {}),
          ...(labelW !== undefined && labelH !== undefined ? { labelW, labelH } : {}),
        });
        const body: Record<string, unknown> = {
          scan_id: scan.scanId,
          id: node.id,
          w,
          h,
          truncated: map.truncated,
          rects: map.rects,
          labels: map.labels,
          chains: map.chains,
          values: map.values,
        };
        if (withSet) body.set = { revision: this.set.revision, ...this.hiddenMembers(scan.tree, node, map) };
        if (withPlaces) {
          const matching = this.rulesMatching();
          body.rules = { state: matching ? "matching" : "ready", revision: this.rules.revision };
          const ids = [...map.rects.filter((r) => r[0] >= 0 && r[3] !== Kind.Other).map((r) => r[0]), ...Object.values(map.chains).flat()];
          Object.assign(body, matching ? { places: {}, place_rules: [] } : this.rules.mapPlaces(scan.tree, ids));
          if (withEntities) body.entities = matching ? {} : this.rules.mapEntities(scan.tree, ids);
        }
        return ok(body);
      }
      case "GET /api/v1/breakdown": {
        const scan = this.dataScan(q);
        const node = this.nodeById(scan, q);
        return ok({ scan_id: scan.scanId, id: node.id, groups: breakdownOf(node), ages: agesOf(node) });
      }
      case "GET /api/v1/search": {
        const scan = this.dataScan(q);
        const words = searchWords(q.get("q") ?? "");
        if (!words) throw badParam("q");
        const under = q.has("under") ? this.nodeById(scan, new URLSearchParams({ id: q.get("under")! })) : scan.tree.root;
        return ok(searchBody(scan.scanId, under, words, intParam(q, "limit", 50, 1, 200)));
      }
      case "POST /api/v1/delete":
        return this.startDelete(q);
      case "GET /api/v1/delete":
        if (!this.options.delete) throw deleteOff();
        return ok(this.deleteProgress());
      case "POST /api/v1/reveal": {
        const scan = this.dataScan(q);
        const node = this.nodeById(scan, q);
        this.options.onReveal?.(node.path);
        return { status: 204 };
      }
      default:
        throw new HttpError(404, { error: "not_found", message: `no endpoint ${endpoint}` });
    }
  }

  private status(): unknown {
    const run = this.running;
    const ready = this.ready;
    const progress = run ? Math.min(1, (this.now() - run.startedAt) / this.options.scanMs) : 0;
    const mount = run?.mount;
    const expected = mount ? null : ready?.tree.root;
    const totals = mount ? mount.tree.byPath.get(mount.path) : expected;
    const live = this.liveTick();
    const errors = ready?.errors;
    const failed = this.failure === "mount" || (this.failure && !ready);
    const crossed = ready?.tree.crossed;
    return {
      state: run ? "scanning" : failed ? "failed" : ready ? "ready" : "cancelled",
      root_path: this.options.rootPath,
      system: this.system,
      scan_id: ready?.scanId ?? null,
      scanning: run
        ? {
            ...(mount ? { mount: { id: mount.id, path: mount.path } } : {}),
            files: Math.round((totals?.files ?? 40000) * progress),
            dirs: Math.round((totals?.dirs ?? 5000) * progress),
            allocated: Math.round((totals?.allocated ?? 80e9) * progress),
            elapsed_ms: this.now() - run.startedAt,
            expected: expected
              ? { items: expected.files + expected.dirs, source: "last_scan" }
              : !mount && this.options.firstEstimate
                ? { items: this.options.firstEstimate, source: "volume" }
                : null,
            map: live ? { revision: live.scan.revision(live.tick), final: live.tick >= live.scan.lastTick } : null,
          }
        : null,
      ready: ready
        ? {
            files: ready.tree.root.files,
            dirs: ready.tree.root.dirs,
            allocated: ready.tree.root.allocated,
            logical: ready.tree.root.logical,
            errors: errors?.count ?? 0,
            ...(errors?.items.length ? { read_errors: errors.items } : {}),
            ...(errors?.denied !== undefined ? { access_denied: errors.denied } : {}),
            elapsed_ms: ready.elapsedMs,
            finished_unix_ms: ready.finishedAt,
            not_entered: notEnteredOf(ready.tree),
            ...(crossed?.length ? { crossed_mounts: crossed.map(({ path, allocated }) => ({ path, allocated })) } : {}),
          }
        : null,
      error: this.failure ? "Permission denied: the scanned folder cannot be read." : null,
      cancelled: this.cancelled,
      volume: ready ? { total: 994_662_584_320, free: 112_000_000_000 } : null,
      reveal_enabled: this.options.noReveal !== true,
      delete_enabled: this.options.delete !== undefined && !this.readOnly,
      review_enabled: this.reviewing() && !this.readOnly,
      delete_state: this.job?.state ?? "idle",
      set: this.reviewing() ? { revision: this.set.revision, places: this.set.members.length } : null,
      set_delete_state: this.setJob?.state ?? "idle",
      build: this.build,
      map_instance: this.instance,
      rules: this.withRules
        ? { revision: this.rules.revision, state: this.rulesMatching() ? "matching" : "ready", errors: this.rules.errors.length }
        : null,
      shape:
        this.shape && this.options.shape
          ? { finished_unix_ms: this.startedAt - this.options.shape.agoMs, named: this.now() - this.startedAt >= this.options.shape.namesMs }
          : null,
      last_scan_saved: this.shapeSaved && !crossed?.length,
      ...(this.options.sshBundleMissing ? { ssh_sources: false, ssh_bundle_missing: true } : this.hosts ? { ssh_sources: true } : {}),
    };
  }

  private dataScan(q: URLSearchParams): ReadyScan {
    const ready = this.ready;
    if (!ready) throw new HttpError(503, { error: "not_ready", message: "the first scan is not done yet" });
    const pinned = q.get("scan");
    if (pinned !== null && Number(pinned) !== ready.scanId) {
      throw new HttpError(409, { error: "stale_scan", scan_id: ready.scanId });
    }
    return ready;
  }

  private nodeResponse(scan: ReadyScan, node: MockNode): MockResponse {
    const rules = this.withRules
      ? this.rules.nodeFields(scan.tree, node, this.rulesMatching())
      : { rules_state: "none", rule: null, inside: null, places: [] };
    return ok({ ...nodeBody(scan.scanId, node, this.options.delete !== undefined),
      ...(this.canReviewOwner(node) ? { can_review_owner: true } : {}), ...rules });
  }

  /** The folder of a rules route: `id`, the root without it. */
  private folderOf(scan: ReadyScan, q: URLSearchParams): MockNode {
    return q.get("id") === null ? scan.tree.root : this.nodeById(scan, q);
  }

  private nodeById(scan: ReadyScan, q: URLSearchParams): MockNode {
    const id = intParam(q, "id", undefined, 0, Number.MAX_SAFE_INTEGER);
    const node = scan.tree.byId.get(id);
    if (!node) throw new HttpError(404, { error: "not_found", message: `no node ${id}` });
    return node;
  }
}

const SET_ENDPOINTS = new Set([
  "GET /api/v1/set",
  "POST /api/v1/set/add",
  "POST /api/v1/set/mark-drive-folder",
  "POST /api/v1/set/keep",
  "POST /api/v1/set/remove",
  "POST /api/v1/set/unkeep",
  "POST /api/v1/set/clear",
  "POST /api/v1/set/undo",
  "POST /api/v1/set/delete",
  "GET /api/v1/set/delete",
]);

function deleteOff(): HttpError {
  return new HttpError(403, { error: "delete_off", message: "delete is off; start maior with --allow-delete" });
}

/** Why the server may never delete a node, as the server decides it by its path (a part of its rules). */
function refusalOf(n: MockNode): string | null {
  if (n.parent === null) return "the scanned folder";
  if (n.protected) return n.protected;
  if (n.notEntered) return "a mount point of another file system";
  if (n.parent.path === "/") return "a top-level folder of the disk";
  return null;
}

function nodeBody(scanId: number, n: MockNode, deleteOn: boolean) {
  return {
    scan_id: scanId,
    id: n.id,
    name: n.name,
    path: n.path,
    kind: n.kind,
    allocated: n.allocated,
    logical: n.logical,
    files: n.kind === Kind.File ? 1 : n.files,
    dirs: n.dirs,
    ...(n.notEntered ? { not_entered: true } : {}),
    ...mockTimes(n),
    deletable: deleteOn && refusalOf(n) === null,
    protected: refusalOf(n),
    ancestors: ancestorsOf(n),
  };
}

/** Times in seconds that fit the age class of a node, so the place block shows its two dates; none for an unknown age. */
function mockTimes(n: MockNode): { created?: number; modified?: number } {
  if (n.age < 0) return {};
  const day = 86_400;
  const modified = Math.floor(Date.now() / 1000 / day) * day - [1, 12, 60, 250, 700, 2000][n.age]! * day - (n.id % 9) * day;
  return { created: modified - (40 + (n.id % 200)) * day, modified };
}

/** As the server: the count, and id and path of the first 100 by path. */
function notEnteredOf(tree: MockTree): { count: number; items: { id: number; path: string }[] } {
  const all = [...tree.byPath.values()].filter((n) => n.notEntered).sort((a, b) => (a.path < b.path ? -1 : a.path > b.path ? 1 : 0));
  return { count: all.length, items: all.slice(0, 100).map((n) => ({ id: n.id, path: n.path })) };
}

/** Allocated and logical bytes and file count of a subtree, by file group; every group, by group id. */
function breakdownOf(node: MockNode): { group: number; allocated: number; logical: number; files: number }[] {
  const groups = MOCK_GROUPS.map((g) => ({ group: g.id, allocated: 0, logical: 0, files: 0 }));
  const stack = [node];
  while (stack.length > 0) {
    const n = stack.pop()!;
    if (n.kind === Kind.File) {
      const g = groups[n.group];
      if (g) {
        g.allocated += n.allocated;
        g.logical += n.logical;
        g.files += 1;
      }
    } else {
      stack.push(...n.children);
    }
  }
  return groups;
}

/** Bytes of a subtree by age class, 0 to 5 then -1; a folder has no size of its own here. */
function agesOf(node: MockNode): { age: number; allocated: number; logical: number; files: number }[] {
  const ages = [0, 1, 2, 3, 4, 5, -1].map((age) => ({ age, allocated: 0, logical: 0, files: 0 }));
  const stack = [node];
  while (stack.length > 0) {
    const n = stack.pop()!;
    if (n.kind === Kind.File) {
      const a = ages[n.age < 0 ? 6 : n.age]!;
      a.allocated += n.allocated;
      a.logical += n.logical;
      a.files += 1;
    } else {
      stack.push(...n.children);
    }
  }
  return ages;
}

function ok(body: unknown): MockResponse {
  return { status: 200, body };
}

function badParam(name: string): HttpError {
  return new HttpError(400, { error: "bad_parameter", message: `bad parameter ${name}` });
}

/** Small lists use entry IDs. A large group addresses a subset of one exact revision. */
function entryList(q: URLSearchParams, members: readonly { entry: number }[]): number[] {
  if (q.getAll("revision").length !== 1 || q.getAll("entry").length + q.getAll("selection").length !== 1)
    throw badParam("query");
  if (q.has("selection")) {
    const match = /^([1-9]\d{0,4})-([0-9a-f]{1,2500})$/.exec(q.get("selection")!);
    if (!match) throw badParam("selection");
    const count = Number(match[1]);
    const digits = match[2]!;
    if (count > 10_000 || digits.length !== Math.ceil(count / 4) || /^0+$/.test(digits) ||
        (count % 4 !== 0 && parseInt(digits.at(-1)!, 16) >= 1 << (count % 4))) throw badParam("selection");
    if (count !== members.length) throw new HttpError(409, { error: "stale_revision", message: "The marks changed." });
    return members.map((m) => m.entry).sort((a, b) => a - b)
      .filter((_, i) => parseInt(digits[i >> 2]!, 16) & (1 << (i % 4)));
  }
  const text = q.get("entry");
  if (text === null) throw badParam("entry");
  const parts = text.split(",");
  if (parts.length > 1000 || !parts.every((p) => /^[0-9]+$/.test(p) && Number(p) >= 1)) throw badParam("entry");
  return [...new Set(parts.map(Number))];
}

function deleteAttempt(q: URLSearchParams): number | undefined {
  if (q.size !== (q.has("attempt") ? 3 : 2)) throw badParam("query");
  return q.has("attempt") ? intParam(q, "attempt", undefined, 1, Number.MAX_SAFE_INTEGER) : undefined;
}

function intParam(q: URLSearchParams, name: string, fallback: number | undefined, min: number, max: number): number {
  const raw = q.get(name);
  if (raw === null) {
    if (fallback === undefined) throw badParam(name);
    return fallback;
  }
  if (!/^-?\d+$/.test(raw)) throw badParam(name);
  const value = Number(raw);
  if (value < min || value > max) throw badParam(name);
  return value;
}
