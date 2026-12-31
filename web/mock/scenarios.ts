import { FIRST_MAP } from "./firstmap.ts";
import { Kind, type ScanSystem } from "../src/api/types.ts";
import { MockServer, type MockDeleteOptions, type MockServerOptions } from "./server.ts";
import { olderTree } from "./livescan.ts";
import { generateTree, type TreeOptions } from "./tree.ts";
import { MockHosts, type MockHostPlan } from "./hosts.ts";

/**
 * Named states of the server, so that each state of the page can be opened by hand and in tests.
 * In `pnpm dev` the token picks the scenario: `/?token=rescan`, `/?token=delete-partial+slow`;
 * `/?token=dev` is `MOCK_SCENARIO` or "default".
 */
export interface Scenario {
  description: string;
  options?: Partial<MockServerOptions>;
  tree?: Partial<TreeOptions>;
  /** Runs once on the new server (the clock is at its start). */
  setup?: (server: MockServer, token: string) => void;
  /** The first scan gives an older state of the tree (some folders smaller, one gone, one missing); later scans the tree. */
  olderFirst?: boolean;
  /** This computer can open SSH hosts (`build-host` and `nas` in the SSH config); see mock/hosts.ts. */
  ssh?: SshScenario;
}

interface SshScenario {
  plan: MockHostPlan;
  /** Open this folder on build-host at startup. */
  open?: "~" | "/" | false;
  /** Ready sources with a distinct folder already marked in each root. */
  sources?: { host: string; path: string; mark: string; seed: number }[];
  /** The first scan on a host takes this long; 0: its map is there at once. */
  scanMs: number;
  /** As `--allow-delete` on the host; without it, the delete of this computer's scenario. */
  delete?: MockDeleteOptions;
  viewOnly?: boolean;
}

/** The SSH config of the ssh scenarios. */
export const SSH_HOSTS = ["build-host", "nas"];
/** The folder of a host tree in the mock: a home on Linux. */
export const HOST_ROOT = "/home/demo";
const HOST_TOP = ["projects", "go", ".cache", ".local", "Downloads", "data", "builds", ".docker"];

// Keep every top-level entry a folder. Node 1 and mark 1 intentionally mean
// something different in each tree, even when both share the same SSH host.
function sourceTree(mark: string, seed: number): Pick<TreeOptions, "seed" | "topNames"> {
  return {
    seed,
    topNames: [mark, ...HOST_TOP, "tools", "packages", "reports", "images", "backups", "logs", "docs",
      "releases", "models", "drafts", "examples", "notes"],
  };
}

function readyWithMark(server: MockServer): void {
  server.finishScan();
  server.set.add(server.currentTree!.byId.get(1)!.path);
}

/** A local tree that can open hosts, with a host plan; `open` opens build-host at the start. */
function ssh(description: string, plan: MockHostPlan, more: Partial<SshScenario> = {}): Scenario {
  return { description, ssh: { plan, scanMs: 0, open: "~", ...more }, setup: (server) => server.finishScan() };
}

/** The tree of the live scenarios: in the shape of / (one chain holds 95 %), and the wide home of the first try. */
const SLASH_TREE: Partial<TreeOptions> = { rootPath: "/", slash: true, nodes: 30_000 };
const WIDE_TREE: Partial<TreeOptions> = { wide: true, nodes: 20000, chainShare: 0 };

/** The delay of each answer with "+slow". */
export const SLOW_MS = 700;

const DELETE: MockDeleteOptions = { answer: "confirm", confirmMs: 1500, removeMs: 2000 };

/** The owner's case of 2026-12-12: 1,794,633 of 1,996,895 files removed, 202,272 errors. */
const PART = { files: 1_996_895, removed: 1_794_633, errors: 202_272 };
const LOCKED = "locked; left as it is";
const OTHER_USER = "permission denied: its folder belongs to another user; left as it is";

export const HOSTILE_NAMES = [
  "Кириллица и пробелы",
  "emoji 📦🚀",
  "שלום עולם",
  "<b>bold</b> & <script>",
  "quote\"double'single",
  "back\\slash",
  "100% done #?",
  "café composed",
  "café decomposed",
  "zero​width",
  "‮right-to-left",
  "a".repeat(120),
];

const LONG_ROOT = "/Volumes/Archive of the photo library 2009-2024/Backups from the old laptop/Users/someone/Library/Application Support/A very long folder name that does not fit";

/** Ends the first scan and starts a rescan, as the page would. */
function rescan(server: MockServer, token: string): void {
  server.finishScan();
  server.handle({ method: "POST", url: "/api/v1/rescan", headers: { "x-maior-token": token } });
}

function stop(server: MockServer, token: string): void {
  server.handle({ method: "POST", url: "/api/v1/scan/cancel", headers: { "x-maior-token": token } });
}

/** A ready tree and the largest folders two levels down (three by default) in the delete set. */
function withSet(server: MockServer, count = 3): void {
  server.finishScan();
  const tree = server.currentTree!;
  const places = [...tree.byPath.values()]
    .filter((n) => n.kind === Kind.Dir && n.parent?.parent && !n.parent.parent.parent)
    .sort((a, b) => b.allocated - a.allocated)
    .slice(0, count);
  for (const place of places) server.set.add(place.path);
}

function partial(system: ScanSystem, rootPath: string): Scenario {
  return {
    description: `A partial ${system} map. Rescan succeeds without changing permissions.`,
    options: {
      rootPath, system, noReveal: system === "Linux", delete: undefined, review: true, scanMs: 180,
      firstReadErrors: {
        count: 3,
        items: [
          { path: rootPath + "/Archives/Private", kind: "read_dir", denied: true },
          { path: rootPath + "/Projects/Reports", kind: "read_dir", denied: true },
          { path: rootPath + "/Shared/notes.txt", kind: "entry", denied: false },
        ],
      },
    },
    tree: { rootPath, nodes: 1200, topNames: ["Archives", "Projects", "Shared", "Media", "Examples", "Library"] },
    setup: (server) => server.finishScan(),
  };
}

const DRIVE_MARKS: Scenario = {
  description: "Windows drive with a protected chain head, a markable child and a marked sibling",
  options: { rootPath: "C:/", system: "Windows", reviewableDriveFolder: "C:/ST", delete: { ...DELETE, answer: "cancel" } },
  tree: {
    rootPath: "C:/",
    sample: {
      ST: { STM32CubeIDE: { "tools.jar": 3.2e9, "plugins.zip": 1.7e9 } },
      Qt: { "libraries.zip": 2.8e9, "examples.zip": 1.4e9 },
      Windows: { "system.dll": 2.2e9, "data.bin": 1.8e9 },
      "pagefile.sys": 2e9,
      Archive: { "backup.zip": 1.2e9 },
    },
    protections: {
      "C:/ST": "a folder owned by another user or group",
      "C:/Windows": "a reserved system folder",
      "C:/pagefile.sys": "a file at the root of the drive",
      "C:/Archive": "an unverified item at the root of the drive",
    },
  },
  setup: (server) => {
    server.finishScan();
    server.set.add("C:/Qt");
  },
};

export const SCENARIOS: Record<string, Scenario> = {
  "partial-windows": partial("Windows", "C:/Studio"),
  "home-windows": {
    ...ssh("Local map with desktop locations", { connectMs: 200, checkMs: 200 }, { open: false }),
    options: { rootPath: "C:/Users/Atlas/Studio", system: "Windows", review: true },
    tree: { rootPath: "C:/Users/Atlas/Studio" },
  },
  "partial-linux": partial("Linux", "/home/demo/Studio"),
  "partial-mac": partial("macOS", "/Users/demo/Studio"),
  default: { description: "first scan of 4 s, then a ready tree; delete on" },
  "first-scan": {
    description: "the first scan runs for 10 minutes with an estimate from the volume: the title block in the map frame",
    options: { scanMs: 600_000, firstEstimate: 47_000 },
  },
  "first-scan-shape": {
    description: "the first scan runs for 10 minutes over the pale map of the last scan; its names come after 0.4 s",
    options: { scanMs: 600_000, firstEstimate: 47_000, shape: { agoMs: 26 * 3_600_000, namesMs: 400 } },
  },
  "first-scan-shape-short": {
    description: "the first scan runs for 9 s over the pale map of the last scan, then the map takes its place",
    options: { scanMs: 9000, firstEstimate: 47_000, shape: { agoMs: 26 * 3_600_000, namesMs: 400 } },
  },
  "first-scan-live": {
    description: "the live map on a tree of / (Users/demo holds 95 %): a first scan of 40 s that develops the map of an older state of the tree (some folders grew, one is gone, one is new)",
    tree: SLASH_TREE,
    options: { rootPath: "/", scanMs: 40_000, firstEstimate: 47_000, live: { firstRun: false } },
  },
  "first-scan-live-fast": {
    description: "the same in 8 s, for tests",
    tree: SLASH_TREE,
    options: { rootPath: "/", scanMs: 8000, firstEstimate: 47_000, live: { firstRun: false } },
  },
  "first-scan-live-new": {
    description: "the live map on a tree of /: a first run of 40 s with no shape; the map grows from what the scan finds",
    tree: SLASH_TREE,
    options: { rootPath: "/", scanMs: 40_000, firstEstimate: 47_000, live: { firstRun: true } },
  },
  "first-scan-live-new-fast": {
    description: "the same in 8 s, for tests",
    tree: SLASH_TREE,
    options: { rootPath: "/", scanMs: 8000, firstEstimate: 47_000, live: { firstRun: true } },
  },
  "rescan-live": {
    description: "the live map on a tree of /: a ready tree of an older state; Rescan (in the top row) runs 40 s with a live map over it",
    tree: SLASH_TREE,
    options: { rootPath: "/", scanMs: 40_000, live: { firstRun: false } },
    olderFirst: true,
    setup: (server) => server.finishScan(),
  },
  "rescan-live-fast": {
    description: "the same in 8 s, for tests",
    tree: SLASH_TREE,
    options: { rootPath: "/", scanMs: 8000, live: { firstRun: false } },
    olderFirst: true,
    setup: (server) => server.finishScan(),
  },
  "first-scan-live-wide": {
    description: "the live map on a wide home (40 near-equal top folders): a first scan of 40 s with a shape",
    tree: WIDE_TREE,
    options: { scanMs: 40_000, firstEstimate: 47_000, live: { firstRun: false } },
  },
  "first-scan-live-new-wide": {
    description: "the live map on a wide home: a first run of 40 s with no shape",
    tree: WIDE_TREE,
    options: { scanMs: 40_000, firstEstimate: 47_000, live: { firstRun: true } },
  },
  "rescan-live-wide": {
    description: "the live map on a wide home: Rescan runs 40 s over a ready tree of an older state",
    tree: WIDE_TREE,
    options: { scanMs: 40_000, live: { firstRun: false } },
    olderFirst: true,
    setup: (server) => server.finishScan(),
  },
  "first-scan-unknown": {
    description: "the first scan runs for 10 minutes without an estimate",
    options: { scanMs: 600_000 },
  },
  "first-scan-short": {
    description: "the first scan runs for 9 s with an estimate, then the map appears in the same frame",
    options: { scanMs: 9000, firstEstimate: 47_000 },
  },
  "first-scan-long-root": {
    description: "the first scan of a root with a very long path",
    options: { scanMs: 600_000, firstEstimate: 47_000, rootPath: LONG_ROOT },
    tree: { rootPath: LONG_ROOT },
  },
  rescan: {
    description: "a ready tree and a rescan that runs for 2 minutes",
    options: { scanMs: 120_000 },
    setup: rescan,
  },
  "scan-error": {
    description: "the first scan fails: the error screen",
    options: { scanMs: 1500, failingScans: [1] },
  },
  "rescan-error": {
    description: "a ready tree, then a rescan that fails after 3 s",
    options: { scanMs: 3000, failingScans: [2] },
    setup: rescan,
  },
  "scan-stopped": {
    description: "the first scan was stopped: no tree, state cancelled",
    setup: stop,
  },
  "rescan-stopped": {
    description: "a ready tree and a rescan that was stopped: the tree of the scan before",
    options: { scanMs: 120_000 },
    setup: (server, token) => {
      rescan(server, token);
      stop(server, token);
    },
  },
  "first-map": {
    description: "the README example, generated albums and media with removal off",
    options: { rootPath: "/Media", delete: undefined, review: true, noReveal: true },
    tree: { rootPath: "/Media", sample: FIRST_MAP },
    setup: (server) => server.finishScan(),
  },
  "review-only": {
    description: "an open review list with no permission to delete",
    options: { delete: undefined, review: true },
    setup: (server) => server.set.batch(() => withSet(server)),
  },
  "delete-off": {
    description: "a ready tree, delete off (as without --allow-delete)",
    options: { delete: undefined },
    setup: (server) => server.finishScan(),
  },
  "delete-partial": {
    description: "a set of 3 places; one is skipped as changed, a delete ends with 7 errors",
    options: { delete: { ...DELETE, errors: 7, skip: (path) => path.length % 2 === 0 } },
    setup: (server) => withSet(server),
  },
  "delete-long": {
    description: "a set of 14 places with large file counts; once started, the delete is a fifth done and runs for 90 s more",
    options: { delete: { ...DELETE, confirmMs: 300, removeMs: 90_000, startShare: 0.2, countScale: 400 } },
    setup: (server) => withSet(server, 14),
  },
  "delete-late": {
    description: "as delete-long, but the delete starts nine tenths done: small items in work, the status line in place of the plate",
    options: { delete: { ...DELETE, confirmMs: 300, removeMs: 300_000, startShare: 0.9, countScale: 400 } },
    setup: (server) => withSet(server, 14),
  },
  "delete-part": {
    description: "a set of 14 places; 13 are deleted, the largest only in part (202,272 errors: 202,260 locked, 12 in folders of another user), then a rescan",
    options: {
      delete: { ...DELETE, confirmMs: 300, removeMs: 3000, countScale: 400, part: { ...PART, causes: { denied: 12, locked: 202_260 }, why: [LOCKED, LOCKED, LOCKED, OTHER_USER] } },
    },
    setup: (server) => withSet(server, 14),
  },
  "delete-part-locked": {
    description: "as delete-part, but every error is a locked file",
    options: { delete: { ...DELETE, confirmMs: 300, removeMs: 3000, countScale: 400, part: { ...PART, causes: { denied: 0, locked: 202_272 }, why: [LOCKED] } } },
    setup: (server) => withSet(server, 14),
  },
  "delete-cancel": {
    description: "a set of 3 places; the system dialog answers Cancel",
    options: { delete: { ...DELETE, answer: "cancel" } },
    setup: (server) => withSet(server),
  },
  "delete-problem": {
    description: "a set of 3 places; the server fails during a delete as a whole",
    options: { delete: { ...DELETE, problem: "the server ran out of memory after the removal started" } },
    setup: (server) => withSet(server),
  },
  "delete-log-error": {
    description: "a set of 3 places; deletes work but the delete log cannot be written",
    options: { delete: { ...DELETE, logError: "cannot write ~/.local/state/maior/deletes.log: Permission denied" } },
    setup: (server) => withSet(server),
  },
  "set-warnings": {
    description: "a set of 3 places and warnings about places left out at the start",
    setup: (server) => {
      withSet(server);
      server.set.warnings = [
        "../private/etc was not marked to delete: not a plain path",
        "Library was not marked to delete: the Library folder of the home folder cannot be deleted",
      ];
    },
  },
  "rules-pending": {
    description: "after each scan and each rule change the rules match for 20 s",
    options: { rulesMatchMs: 20_000 },
    setup: (server) => server.finishScan(),
  },
  "user-rules": {
    description: "a local rule file (mine.toml) that names scratch and render folders",
    tree: { names: ["scratch", "renders"] },
    setup: (server) => {
      server.finishScan();
      server.rules.addUserGroup();
    },
  },
  "long-texts": {
    description: "a user rule with a long title and explanation, plus one explicit mark",
    setup: (server) => {
      server.finishScan();
      const tree = server.currentTree!;
      server.rules.addLongTexts();
      const place = [...tree.byPath.values()].filter((n) => n.name === "include" && n.parent).sort((a, b) => b.allocated - a.allocated)[0];
      if (place) server.set.add(place.path);
    },
  },
  restart: {
    description: "a ready tree; after 8 s the server is gone for 5 s and comes back with a new build",
    options: { outage: { afterMs: 8000, forMs: 5000 } },
    setup: (server) => server.finishScan(),
  },
  "hostile-names": {
    description: "a tree with Cyrillic, emoji, RTL, HTML, quotes, long and decomposed names",
    tree: { names: HOSTILE_NAMES },
    setup: (server) => server.finishScan(),
  },
  entities: {
    description: "a ready tree with places that the rules name: hash-named caches, git checkouts with packages and builds inside",
    tree: { entities: true },
    setup: (server) => server.finishScan(),
  },
  "named-places": {
    description: "a developer home with named places (mockup): Bazel caches in two places, IDE folders by version, dev builds, accio, ide-cli, Toolbox, the monorepo checkout",
    tree: { home: true, nodes: 2500, topNames: ["Documents", "Downloads", "Pictures", "Movies", "Music", "Desktop"] },
    setup: (server) => {
      server.rules.addEntityGroup();
      server.finishScan();
    },
  },
  "named-places-dense": {
    description: "the developer home of named-places with many more small files of mixed types, as a real disk (colour experiment)",
    tree: { home: true, nodes: 14000, topNames: ["Documents", "Downloads", "Pictures", "Movies", "Music", "Desktop"] },
    setup: (server) => {
      server.rules.addEntityGroup();
      server.finishScan();
    },
  },
  "named-corner": {
    description: "a tree of / where the named place accio fills most of /Users/demo/.cache, at its top-left corner: the tabs of both",
    options: { rootPath: "/" },
    tree: { rootPath: "/", namedCorner: true, topNames: ["Applications", "Users", "System", "Library", "private", "opt", "usr"] },
    setup: (server) => {
      server.rules.addEntityGroup();
      server.finishScan();
    },
  },
  "long-names": {
    description: "a ready tree with long names: a deep Java path, a long bundle, long folders with rules, a short folder with a long rule title, other scripts",
    tree: { longNames: true },
    setup: (server) => server.finishScan(),
  },
  "disk-root": {
    description: "a ready tree of / with the top-level folders that the server may never delete",
    options: { rootPath: "/" },
    tree: { rootPath: "/", topNames: ["Applications", "Users", "System", "Library", "private", "opt", "usr", "Volumes"] },
    setup: (server) => server.finishScan(),
  },
  "drive-marks": DRIVE_MARKS,
  "drive-protected": {
    ...DRIVE_MARKS,
    description: "A drive folder owned by another group without an offer to review it",
    options: { ...DRIVE_MARKS.options, reviewableDriveFolder: undefined },
  },
  "drive-review-only": {
    ...DRIVE_MARKS,
    description: "Windows drive with ownership review and no permission to delete",
    options: { ...DRIVE_MARKS.options, delete: undefined, review: true },
  },
  "not-entered": {
    description: "a ready tree with mount points that the scan did not enter: work and a disk two levels down",
    tree: { notEntered: ["work", "Library/Volumes/Backup's Disk"] },
    setup: (server) => server.finishScan(),
  },
  "partial-root": {
    description: "A macOS root scan with protected folders and skipped volumes",
    options: { rootPath: "/", system: "macOS", firstReadErrors: {
      count: 554, denied: 532,
      items: Array.from({ length: 20 }, (_, i) => ({ path: "/Library/Private/Folder " + i, kind: "read_dir", denied: true })),
    } },
    tree: { rootPath: "/", notEntered: ["dev", "net", "home", "System/Volumes/VM", "System/Volumes/Preboot", "System/Volumes/Update", "System/Volumes/Hardware", "Volumes/Backup"] },
    setup: (server) => server.finishScan(),
  },
  "system-mounts": {
    description: "a ready tree of / with system mount points that the scan did not enter (/dev, /net, /home, two system volumes) and a real disk in /Volumes",
    options: { rootPath: "/" },
    tree: {
      rootPath: "/",
      topNames: ["Applications", "Users", "System", "Library", "private", "opt", "usr", "Volumes"],
      notEntered: ["dev", "net", "home", "System/Volumes/VM", "System/Volumes/Preboot", "Volumes/Backup"],
    },
    setup: (server) => server.finishScan(),
  },
  "ssh-no-bundle": {
    description: "local build without a Linux helper",
    options: { sshBundleMissing: true },
    setup: (server) => server.finishScan(),
  },
  "ssh-local": ssh(
    "this computer can open SSH hosts (build-host and nas in the SSH config); a host connects in 1.5 s, checks in 1.5 s, then scans for 2 s",
    { connectMs: 1500, checkMs: 1500 },
    { open: false, scanMs: 2000 },
  ),
  "ssh-mount": {
    ...ssh("build-host:/ with a skipped work volume, system mounts and an unreadable folder",
      { connectMs: 0, checkMs: 0 }, { open: "/", scanMs: 2500 }),
    // Scan 1, node 5 is a skipped folder in both trees, but on different machines.
    tree: {
      sample: { "Screen recordings": { "video.mov": 8e9 }, Downloads: { "tools.zip": 2e9 } },
      notEntered: ["Backup"],
    },
    setup: readyWithMark,
  },
  "ssh-sheets": {
    description: "local and four SSH maps, including two roots on build-host, with independent review lists",
    tree: sourceTree("Screen recordings", 7),
    setup: readyWithMark,
    ssh: {
      plan: { connectMs: 0, checkMs: 0 },
      scanMs: 0,
      sources: [
        { host: "build-host", path: "~/work", mark: "Build outputs", seed: 23 },
        { host: "build-host", path: "~/archive", mark: "Old snapshots", seed: 41 },
        { host: "nas", path: "/srv/media", mark: "Transcodes", seed: 61 },
        { host: "lab", path: "/opt/datasets", mark: "Training runs", seed: 83 },
      ],
    },
  },
  "ssh-connect": ssh("build-host is open: it connects for 8 s, checks Atlas Maior for 8 s, then shows its map", { connectMs: 8000, checkMs: 8000 }),
  "ssh-connect-fast": ssh("the same in 0.6 s and 0.6 s, for tests", { connectMs: 600, checkMs: 600 }),
  "ssh-install": ssh("copy a matching Linux helper before opening a view-only map", { connectMs: 300, installMs: 2200, checkMs: 500 }, { viewOnly: true }),
  "ssh-client-missing": ssh("Windows OpenSSH Client is absent", { connectMs: 300, checkMs: 300, problem: "client_missing" }),
  "ssh-missing": ssh("build-host is open but has no matching Linux helper", { connectMs: 300, checkMs: 300, problem: "missing" }),
  "ssh-version": ssh("build-host is open; it has another version of Atlas Maior", { connectMs: 300, checkMs: 300, problem: "version" }),
  "ssh-auth": ssh("build-host is open; it asks for a password", { connectMs: 300, checkMs: 300, problem: "auth" }),
  "ssh-host-key": ssh("build-host is open; its host key is not known", { connectMs: 300, checkMs: 300, problem: "host_key" }),
  "ssh-unreachable": ssh("build-host is open; the connection is refused", { connectMs: 300, checkMs: 300, problem: "unreachable" }),
  "ssh-timeout": ssh("build-host is open; it does not answer", { connectMs: 300, checkMs: 300, problem: "timeout" }),
  "ssh-dropped": ssh("build-host is open and ready; after 6 s the connection drops, Connect again brings it back", { connectMs: 300, checkMs: 300, dropAfterMs: 6000 }),
  "ssh-delete": ssh(
    "build-host is open and ready with delete on; the system dialog of a delete stays open for 2 minutes",
    { connectMs: 0, checkMs: 0 },
    { delete: { answer: "confirm", confirmMs: 120_000, removeMs: 3000 } },
  ),
  // 32 characters so this is also a valid startup fragment for a new session.
  "fresh-start-after-session-expiry": {
    description: "a fresh session opened with a startup link after a refusal",
    tree: { sample: { "Fresh map": { "New example.txt": 128000 }, "Welcome.txt": 16000 } },
    setup: (server) => server.finishScan(),
  },
  tiny: {
    description: "a tree of about 12 nodes",
    tree: { nodes: 12 },
    setup: (server) => server.finishScan(),
  },
};

export interface ScenarioBase {
  token: string;
  rootPath: string;
  nodes: number;
  sizeSpread: number;
  scanMs: number;
  now?: () => number;
  onReveal?: (path: string) => void;
}

/** "rescan+slow" gives { name: "rescan", slow: true, speed: 1 }; "+x4" runs the scans 4 times faster; null for an unknown name. */
export function parseScenario(text: string): { name: string; slow: boolean; speed: number } | null {
  const [name = "", ...mods] = text.split("+");
  if (!(name in SCENARIOS) || mods.some((m) => m !== "slow" && !/^x[1-9]\d?$/.test(m))) return null;
  const fast = mods.find((m) => m.startsWith("x"));
  return { name, slow: mods.includes("slow"), speed: fast ? Number(fast.slice(1)) : 1 };
}

export function makeScenarioServer(name: string, base: ScenarioBase, speed = 1): MockServer {
  const scenario = SCENARIOS[name];
  if (!scenario) throw new Error(`no scenario '${name}'`);
  const tree = { rootPath: base.rootPath, nodes: base.nodes, sizeSpread: base.sizeSpread, seed: 7, chainShare: 0.12, ...scenario.tree };
  const server = new MockServer({
    token: base.token,
    rootPath: base.rootPath,
    scanMs: base.scanMs,
    makeTree: (n, deleted) => {
      const made = generateTree({ ...tree, omit: deleted, idOffset: (n - 1) * 1_000_003 });
      return scenario.olderFirst && n === 1 ? olderTree(made).tree : made;
    },
    delete: DELETE,
    ...(base.now ? { now: base.now } : {}),
    ...(base.onReveal ? { onReveal: base.onReveal } : {}),
    ...scenario.options,
  });
  if (speed !== 1) server.speedUp(speed);
  if (scenario.ssh) server.hosts = hostsOf(scenario.ssh, server, base);
  scenario.setup?.(server, base.token);
  return server;
}

/** The hosts of an ssh scenario: each host tree is a mock server of a Linux home, with the same token and clock. */
function hostsOf(plan: SshScenario, local: MockServer, base: ScenarioBase): MockHosts {
  const now = base.now ?? Date.now;
  const hosts = new MockHosts({
    names: SSH_HOSTS,
    plan: plan.plan,
    now,
    token: base.token,
    build: () => local.build,
    makeServer: (host, path) => {
      const rootPath = path.startsWith("~") ? HOST_ROOT + path.slice(1) : path;
      const source = plan.sources?.find((s) => s.host === host && s.path === path);
      const mountRoot = plan.open === "/" && path === "/";
      const tree = mountRoot ? {
        seed: 23,
        sample: { home: { demo: { archive: { "old.zip": 2e9 } } }, usr: { "tools.tar": 4e9 }, var: { "log.txt": 1e9 } },
        notEntered: ["dev", "proc", "home/demo/work"],
      } : source ? sourceTree(source.mark, source.seed) : { seed: 23, topNames: HOST_TOP };
      const server = new MockServer({
        token: base.token,
        rootPath,
        scanMs: Math.max(1, plan.scanMs),
        now,
        noReveal: true,
        firstReadErrors: mountRoot ? { count: 1, denied: 1, items: [{ path: "/root", kind: "read_dir", denied: true }] } : undefined,
        delete: plan.viewOnly ? undefined : plan.delete ?? DELETE,
        makeTree: (n, deleted) => generateTree({
          rootPath, nodes: 3000, sizeSpread: base.sizeSpread, chainShare: 0.1,
          ...tree, omit: deleted, idOffset: (n - 1) * 1_000_003,
        }),
      });
      if (mountRoot) {
        server.finishScan();
        server.set.add("/home/demo/archive");
      } else if (source) readyWithMark(server);
      else if (plan.scanMs === 0) server.finishScan();
      return server;
    },
  });
  if (plan.open) hosts.openHost("build-host", plan.open);
  for (const { host, path } of plan.sources ?? []) hosts.openHost(host, path);
  return hosts;
}
