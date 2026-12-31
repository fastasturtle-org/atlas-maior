import { Kind } from "../src/api/types.ts";
import { childPath } from "../src/model/setstate.ts";

/** The group table of the mock; the real server has its own. */
export const MOCK_GROUPS = [
  { id: 0, name: "other" },
  { id: 1, name: "images" },
  { id: 2, name: "audio and video" },
  { id: 3, name: "archives" },
  { id: 4, name: "documents" },
  { id: 5, name: "source code" },
  { id: 6, name: "build output" },
  { id: 7, name: "applications and binaries" },
  { id: 8, name: "disk images and VM" },
  { id: 9, name: "data and databases" },
  { id: 10, name: "caches and indexes" },
  { id: 11, name: "packages and dependencies" },
] as const;

/**
 * Kinds of random files: each has a typical size and a list of extensions with their group.
 * The kinds and their sizes are those of the eleven groups before the twelve, so the random
 * trees keep their shape; the extension gives the group.
 */
const KINDS: readonly (readonly (readonly [string, number])[])[] = [
  [["", 0], [".bak", 0], [".tmp", 0], [".lock", 0]],
  [[".jpg", 1], [".png", 1], [".heic", 1], [".gif", 1], [".svg", 1]],
  [[".mp4", 2], [".mov", 2], [".mp3", 2]],
  [[".len", 10], [".blob", 10], [".bm25", 10], [".shard", 10]],
  [[".zip", 3], [".tar.gz", 3], [".7z", 3], [".dmg.zip", 3]],
  [[".pdf", 4], [".md", 4], [".txt", 4], [".docx", 4], [".pages", 4]],
  [[".cpp", 5], [".h", 5], [".ts", 5], [".py", 5], [".rs", 5], [".go", 5], [".java", 5]],
  [[".o", 6], [".a", 6], [".class", 6], [".jar", 11], [".obj", 6]],
  [[".dylib", 7], [".app", 7], [".so", 7], [".exe", 7]],
  [[".dmg", 8], [".iso", 8], [".vmdk", 8], [".qcow2", 8]],
  [[".sqlite", 9], [".db", 9], [".json", 9], [".parquet", 9], [".csv", 9]],
];

/** Typical file size per kind, as the natural log of bytes. */
const LOG_SIZE: readonly number[] = [9, 13.5, 17, 15, 15.5, 11.5, 9, 11.5, 14, 18, 13];

const MEAN_LOG_SIZE = 13;

const DIR_NAMES = [
  "src", "lib", "build", "node_modules", "assets", "Documents", "Photos", "Music", "Movies", "cache",
  "tests", "docs", "data", "vendor", "target", "out", "dist", "projects", "archive", "tmp", "Downloads",
  "Library", "include", "tools", "scripts", "images", "logs", "backups", "release", "debug", "Projects",
  "website", "notes", "bin", "share", "resources", "fixtures", "samples", "packages", "models",
];
const FILE_STEMS = [
  "index", "main", "README", "report", "photo", "IMG_", "track", "video", "notes", "data", "config",
  "backup", "export", "draft", "invoice", "screen", "design", "model", "core", "util", "app", "test",
];

export interface MockNode {
  id: number;
  name: string;
  path: string;
  kind: typeof Kind.File | typeof Kind.Dir;
  allocated: number;
  logical: number;
  files: number;
  dirs: number;
  group: number;
  /** Age class (0 to 5, -1 unknown); a folder has the class of its newest file. */
  age: number;
  parent: MockNode | null;
  /** Sorted by allocated, largest first. */
  children: MockNode[];
  /** A mount point of another file system that the scan did not enter: an empty folder. */
  notEntered?: boolean;
  protected?: string;
}

export interface MockTree {
  root: MockNode;
  byId: Map<number, MockNode>;
  byPath: Map<string, MockNode>;
  count: number;
  /** Mounts actually entered in this version of the tree. */
  crossed?: MockNode[];
}

export interface TreeOptions {
  rootPath: string;
  /** About this many nodes. */
  nodes: number;
  seed: number;
  /** Added to every id except the root's, so that ids differ between scans. */
  idOffset?: number;
  /** Spread of file sizes: 1 is a realistic long tail, near 0 makes files alike (many visible blocks). */
  sizeSpread?: number;
  /** Share of directories at depth 1 to 3 that only wrap one subdirectory (a chain); 0 by default. */
  chainShare?: number;
  /** Paths left out of the tree (with their subtrees), to model removed directories. */
  omit?: readonly string[];
  /** Extra names mixed into the folder names and file stems (for hostile names). */
  names?: readonly string[];
  /** A complete example, without random extra names. */
  sample?: TreeSpec;
  /** Reasons a generated item cannot be marked, by absolute path. */
  protections?: Readonly<Record<string, string>>;
  /** Adds the folders of ENTITIES: hash-named caches, git checkouts with packages and builds inside. */
  entities?: boolean;
  /** Adds the folders of LONG_NAMES. */
  longNames?: boolean;
  /** Adds the folders of HOME: a developer home with the places that the named-place rules name. */
  home?: boolean;
  /** Adds the folders of NAMED_CORNER (for a tree of /): a named place that fills most of its parent. */
  namedCorner?: boolean;
  /** Names of the folders right under the root, in place of drawn names (as the top-level folders of /). */
  topNames?: readonly string[];
  /** Paths below the root of empty folders that are mount points the scan did not enter. */
  notEntered?: readonly string[];
  /**
   * A wide home for the live map: 40 top folders with 5 to 200 children each, sizes by a power
   * law per top folder, the types mixed more evenly.
   */
  wide?: boolean;
  /**
   * A tree in the shape of `/` for the live map (rootPath "/"): one chain `Users/demo` holds about
   * 95 % of the nodes, in Library, work, dev and the usual folders of a home; a few small system
   * folders beside it. `nodes` is spread by the shares of SLASH.
   */
  slash?: boolean;
}

/** The shares of the nodes of a tree of / (normalised); a number is a folder of random content. */
interface SlashSpec {
  [name: string]: SlashSpec | number;
}

const SLASH: SlashSpec = {
  Applications: 0.015,
  System: 0.012,
  Library: 0.008,
  usr: 0.006,
  opt: 0.004,
  private: 0.003,
  bin: 0.0005,
  sbin: 0.0005,
  Users: {
    Shared: 0.001,
    demo: {
      Library: { Caches: 0.12, "Application Support": 0.1, Containers: 0.08, Developer: 0.06, Logs: 0.01, Mail: 0.02 },
      work: 0.2,
      dev: 0.15,
      Documents: 0.05,
      Downloads: 0.04,
      Pictures: 0.04,
      Movies: 0.01,
      Music: 0.01,
      ".cache": 0.05,
      ".npm": 0.02,
      Desktop: 0.005,
    },
  },
};

function slashTotal(spec: SlashSpec): number {
  return Object.values(spec).reduce<number>((s, v) => s + (typeof v === "number" ? v : slashTotal(v)), 0);
}

/** The top folders of a wide tree. */
const WIDE_TOP = [
  "Library", "Movies", "Photos", "Music", "Projects", "Downloads", "Documents", "Backups", "Mail", "Developer",
  "Games", "Virtual Machines", "node_modules", "Archive", "Desktop", "Pictures", "build", "Logs", "Applications", "Docker",
  "Dropbox", "Books", "Podcasts", "Notes", "Screenshots", "Recordings", "Samples", "Models", "Datasets", "Videos",
  "Work", "Old Mac", "Temp", "Shared", "Public", "Fonts", "go", ".cache", ".gradle", ".m2",
];

/** A fixed part of a tree: a folder is an object, a file its size in bytes. */
export interface TreeSpec {
  [name: string]: TreeSpec | number;
}

const MB = 1_000_000;
const GB = 1_000_000_000;

/** `count` files "<stem>N<ext>" of `total` bytes together, of falling sizes. */
function files(stem: string, ext: string, count: number, total: number): TreeSpec {
  const out: TreeSpec = {};
  const weights = Array.from({ length: count }, (_, i) => 1 / (i + 2));
  const sum = weights.reduce((a, b) => a + b, 0);
  weights.forEach((w, i) => (out[`${stem}${i + 1}${ext}`] = Math.round((total * w) / sum)));
  return out;
}

/** Folders that the rules name: what a place says when its folder name says little. */
export const ENTITIES: TreeSpec = {
  work: {
    dirtree: {
      ".git": {
        objects: { pack: { "pack-5e1f09.pack": 640 * MB, "pack-5e1f09.idx": 22 * MB } },
        lfs: { objects: { ab: { "83": { ab830356f1c2e4d7a9b08e1f5c3d6a2b7e4f90c1d8a3b5e6f7c2d4e1a9b0945507c: 1.2 * GB } } } },
        index: 9 * MB,
        HEAD: 4096,
        config: 4096,
      },
      // A Cargo project in the same checkout: target holds the build, deps many small files.
      target: {
        debug: {
          deps: { ...files("libdirtree-", ".rlib", 6, 400 * MB), ...files("dirtree-", ".d", 160, 8 * MB) },
          build: files("build-script-", ".o", 8, 60 * MB),
          incremental: files("dep-graph", ".bin", 6, 150 * MB),
        },
      },
      "Cargo.toml": 4096,
      node_modules: {
        typescript: { lib: files("lib.es", ".d.ts", 12, 380 * MB), "package.json": 4096 },
        vite: { dist: files("chunk-", ".js", 10, 160 * MB), "package.json": 4096 },
        "@esbuild": { "darwin-arm64": { bin: { esbuild: 210 * MB } } },
        playwright: { "package.json": 4096, node_modules: { "playwright-core": { lib: files("server", ".js", 8, 520 * MB) } } },
      },
      build: {
        release: { dirtree: 420 * MB, "CMakeCache.txt": 90_000, tests: files("test", ".o", 14, 1.4 * GB) },
        asan: { dirtree: 610 * MB, tests: files("test", ".o", 10, 1.1 * GB) },
      },
      src: { scan: files("walk", ".cpp", 8, 2 * MB), api: files("api", ".cpp", 6, 1.5 * MB) },
      "package.json": 4096,
      "CMakeLists.txt": 12_000,
    },
    "wt-rules": {
      ".git": 4096,
      build: { release: { dirtree: 410 * MB, tests: files("test", ".o", 12, 1.3 * GB) } },
      src: files("rule", ".cpp", 6, 1.2 * MB),
    },
    notes: files("plan", ".md", 6, 40 * MB),
  },
  ".cache": {
    bazel: {
      _bazel_me: {
        "3f9a0c21d8e4b7aa": {
          execroot: { _main: { "bazel-out": { "darwin_arm64-fastbuild": { bin: files("libplatform", ".a", 18, 24 * GB) } } } },
          external: { maven: files("artifact", ".jar", 16, 11 * GB), rules_jvm: files("tool", ".jar", 8, 3 * GB) },
          action_cache: files("ac", ".bin", 6, 3 * GB),
        },
        "9be1c04d77aa21f3": {
          execroot: { _main: { "bazel-out": files("out", ".o", 12, 7 * GB) } },
          external: files("dep", ".jar", 10, 2 * GB),
        },
        install: { "0d3c6a7f": files("embedded", ".bin", 4, 400 * MB) },
      },
    },
  },
  ".claude": {
    projects: { "-Users-me-work-dirtree": files("session", ".jsonl", 8, 700 * MB) },
    "paste-cache": files("paste", ".txt", 4, 300 * MB),
    "settings.json": 4096,
  },
  Library: {
    Caches: {
      "0a1b2c3d-4e5f-6789-abcd-ef0123456789": files("blob", ".bin", 10, 2.6 * GB),
      "com.apple.Safari": files("cache", ".db", 6, 900 * MB),
      "claude-cli-nodejs": files("mcp-log", ".txt", 6, 500 * MB),
    },
    Developer: { Xcode: { DerivedData: { "App-bxfyzmlqkdjhgcaohrhfnqyhnqkb": { Build: files("Product", ".o", 10, 3.2 * GB), Index: files("index", ".db", 4, 900 * MB) } } } },
  },
};

/** The four IDE dev builds of HOME: "IDEA-U-<uuid>" folders of a few MB; too small for the map and for the list. */
export const DEV_BUILDS = [
  "IDEA-U-3f2a9c1e-7b4d-4e0a-9c61-0d8e5b2a4f17",
  "IDEA-U-8b41d0f6-2c9e-41a3-b7d5-6e0f9a1c3b28",
  "IDEA-U-c5e7a2b9-91f0-4d6c-8a3e-27b4d0e6f591",
  "IDEA-U-1d9f6b3a-e4c2-47b8-a0d1-5c8e3f7a2b64",
];

/**
 * Hash-named folders that are each "of" one checkout: the server would read the checkout from a file inside
 * (a probe); the mock knows it by the name.
 */
export const OF_CHECKOUT: Record<string, string> = {
  // IDE CLI search index shards
  "4e1f0a9c2b7d6e35": "main",
  "9a3c7e10f4b2d856": "stable",
  "c27b5d8e1a0f4936": "271",
  "70e9b4a1c3d5f28e": "dirtree",
  "e5d08c3b9f1a7462": "scratch",
  // accio code index
  "a1b2c3d4e5f60718": "main",
  "b8c9d0e1f2a3b4c5": "stable",
  "d6e7f8091a2b3c4d": "271",
  // Bazel output bases
  "8c1e5f02b7d94a3e6f1c0b9a2d7e4f13": "main",
  "f3a7c19e5b2d408a6c1e9b7d3f5a2c80": "stable",
};

const shard = (gb: number) => ({ data: files("segment", ".idx", 8, gb * 0.97 * GB), meta: files("terms", ".dat", 3, gb * 0.03 * GB), "checkout.txt": 4096 });

/** A home under / whose `.cache` (24.7 GB) is mostly the named place `accio` (20.4 GB), at its corner. */
export const NAMED_CORNER: TreeSpec = {
  Users: {
    demo: {
      ".cache": {
        accio: { index: { a1b2c3d4e5f60718: shard(9.4), b8c9d0e1f2a3b4c5: shard(6.6), d6e7f8091a2b3c4d: shard(4.4) } },
        pip: files("wheel", ".whl", 12, 2.6 * GB),
        huggingface: files("model", ".bin", 3, 1.7 * GB),
      },
      Documents: files("report", ".pdf", 20, 6.2 * GB),
      Downloads: files("installer", ".dmg", 6, 4.1 * GB),
    },
  },
};

/**
 * A sample developer home with 60 GB of IDE data, hash-named indexes and Bazel output bases for each
 * checkout, settings of three IDE versions, Toolbox in two places, two monorepo checkouts with their build
 * output, and large folders that no rule names (Docker, models).
 */
export const HOME: TreeSpec = {
  ".branch-deck": {
    pool: {
      "main-4c86fbc5": {
        "1": { ult: { ".git": 4096, ".ultimate.root.marker": 0, out: { classes: files("module", ".jar", 12, 9.4 * GB) }, src: files("src", ".kt", 10, 1.8 * GB) } },
        "2": { ult: { ".git": 4096, ".ultimate.root.marker": 0, out: { classes: files("module", ".jar", 12, 7.1 * GB) }, src: files("src", ".kt", 10, 1.8 * GB) } },
      },
    },
  },
  Library: {
    Caches: {
      JetBrains: {
        "IntelliJIdea2027.1": {
          index: files("stubs", ".dat", 24, 42 * GB),
          "acp-agents": files("session", ".db", 10, 10 * GB),
          caches: files("content", ".dat", 10, 4 * GB),
          LocalHistory: files("changes", ".dat", 4, 0.4 * GB),
          jcef_cache: files("blob", ".bin", 8, 3 * GB),
          log: files("idea", ".log", 6, 0.6 * GB),
        },
        "JetBrainsClient271.4192": { index: files("stubs", ".dat", 6, 0.8 * GB), caches: files("content", ".dat", 4, 0.4 * GB) },
        [DEV_BUILDS[0]!]: { log: files("idea", ".log", 2, 3.9 * MB) },
        [DEV_BUILDS[1]!]: { log: files("idea", ".log", 2, 2.1 * MB) },
        [DEV_BUILDS[2]!]: { log: files("idea", ".log", 2, 0.9 * MB) },
        [DEV_BUILDS[3]!]: { log: files("idea", ".log", 1, 0.2 * MB) },
        "monorepo-bazelisk": {
          downloads: { bazelbuild: { "bazel-7.4.1-darwin-arm64": { bin: { bazel: 62 * MB } }, "bazel-8.0.1-darwin-arm64": { bin: { bazel: 64 * MB } } } },
          "disk-cache": { ac: files("ac-", ".bin", 24, 1.4 * GB), cas: files("cas-", ".bin", 40, 6.2 * GB) },
        },
        "monorepo-tools": files("tool", ".jar", 14, 2.5 * GB),
        "code-engine": { backends: { java: files("backend", ".jar", 10, 6.8 * GB), kotlin: files("backend", ".jar", 8, 4.1 * GB), python: files("backend", ".jar", 4, 1.1 * GB) } },
        Toolbox: { download: files("idea", ".tar.gz", 3, 3 * GB) },
      },
      idecli: {
        "search-index": {
          "4e1f0a9c2b7d6e35": shard(7.1),
          "9a3c7e10f4b2d856": shard(6.6),
          c27b5d8e1a0f4936: shard(6.5),
          "70e9b4a1c3d5f28e": shard(0.8),
          e5d08c3b9f1a7462: shard(0.02),
        },
      },
      "com.apple.Safari": files("cache", ".db", 6, 0.9 * GB),
      Google: { Chrome: { Default: files("cache", ".bin", 12, 2.4 * GB) } },
      "com.spotify.client": files("chunk", ".bin", 10, 1.6 * GB),
      Homebrew: { downloads: files("bottle", ".tar.gz", 12, 3.1 * GB) },
    },
    "Application Support": {
      JetBrains: {
        "IntelliJIdea2027.1": { plugins: files("plugin", ".jar", 18, 2.5 * GB), options: files("settings", ".xml", 30, 0.1 * GB) },
        "IntelliJIdea2026.3": { plugins: files("plugin", ".jar", 18, 3.5 * GB), options: files("settings", ".xml", 30, 0.1 * GB) },
        "IntelliJIdea2026.2": { plugins: files("plugin", ".jar", 14, 2.6 * GB), options: files("settings", ".xml", 30, 0.1 * GB) },
        Toolbox: {
          apps: { "intellij-idea-ultimate": files("lib", ".jar", 30, 3.1 * GB), "jetbrains-client": files("lib", ".jar", 12, 1.9 * GB) },
        },
      },
      idecli: { sessions: files("session", ".json", 12, 120 * MB), logs: files("cli", ".log", 4, 220 * MB) },
      Slack: files("cache", ".bin", 8, 1.2 * GB),
      Code: { CachedExtensionVSIXs: files("ext", ".zip", 10, 2.1 * GB) },
    },
    Containers: { "com.docker.docker": { Data: { vms: { "0": { data: { "Docker.raw": 38 * GB } } } } } },
    Developer: {
      Xcode: { DerivedData: { "App-bxfyzmlqkdjhgcaohrhfnqyhnqkb": { Build: files("Product", ".o", 10, 4.2 * GB), Index: files("index", ".db", 4, 1.1 * GB) } } },
      CoreSimulator: { Devices: files("device", ".img", 6, 8.6 * GB) },
    },
    Mail: files("mbox", ".emlx", 20, 3.1 * GB),
  },
  ".cache": {
    accio: {
      index: {
        a1b2c3d4e5f60718: shard(4.6),
        b8c9d0e1f2a3b4c5: shard(4.1),
        d6e7f8091a2b3c4d: shard(2.3),
      },
    },
    bazel: {
      _bazel_demo: {
        "8c1e5f02b7d94a3e6f1c0b9a2d7e4f13": {
          execroot: { ultimate: { "bazel-out": { "darwin_arm64-fastbuild": { bin: files("lib", ".jar", 40, 27 * GB) } } } },
          external: files("dep", ".jar", 30, 11 * GB),
          action_cache: files("ac", ".bin", 6, 2 * GB),
          DO_NOT_BUILD_HERE: 4096,
        },
        f3a7c19e5b2d408a6c1e9b7d3f5a2c80: {
          execroot: { ultimate: { "bazel-out": { "darwin_arm64-fastbuild": { bin: files("lib", ".jar", 30, 16 * GB) } } } },
          external: files("dep", ".jar", 20, 7.6 * GB),
          action_cache: files("ac", ".bin", 4, 1.4 * GB),
          DO_NOT_BUILD_HERE: 4096,
        },
        install: { a3f9c06d: files("embedded", ".bin", 4, 0.6 * GB) },
      },
    },
    pip: files("wheel", ".whl", 20, 1.4 * GB),
    huggingface: { hub: files("model", ".safetensors", 6, 7.8 * GB) },
  },
  work: {
    main: {
      ".ultimate.root.marker": 4096,
      ".git": { objects: { pack: files("pack-", ".pack", 6, 11.5 * GB) }, index: 80 * MB, HEAD: 4096 },
      out: {
        classes: { production: files("module", ".jar", 40, 15.2 * GB), test: files("module", ".jar", 20, 4.6 * GB) },
        artifacts: files("artifact", ".zip", 6, 2.2 * GB),
      },
      community: { platform: files("Platform", ".java", 30, 1.8 * GB), plugins: files("Plugin", ".java", 30, 2.3 * GB) },
      plugins: files("Plugin", ".java", 30, 2.9 * GB),
      platform: files("Platform", ".java", 20, 1.6 * GB),
    },
    stable: {
      ".ultimate.root.marker": 4096,
      ".git": { HEAD: 4096, commondir: 4096 },
      out: {
        classes: { production: files("module", ".jar", 40, 13.4 * GB), test: files("module", ".jar", 20, 3.8 * GB) },
        artifacts: files("artifact", ".zip", 6, 1.8 * GB),
      },
      community: files("Platform", ".java", 30, 3.6 * GB),
      plugins: files("Plugin", ".java", 30, 2.7 * GB),
    },
    "271": {
      ".ultimate.root.marker": 4096,
      ".git": { HEAD: 4096 },
      community: files("Platform", ".java", 30, 3.4 * GB),
      plugins: files("Plugin", ".java", 30, 2.6 * GB),
    },
    dirtree: { ".git": { objects: files("pack-", ".pack", 2, 0.2 * GB), HEAD: 4096 }, build: files("test", ".o", 12, 3.1 * GB), src: files("walk", ".cpp", 8, 2 * MB) },
  },
  Downloads: { "ideaIU-2027.1.dmg": 1.6 * GB, "pycharm-2026.3.dmg": 1.1 * GB },
};

/** File types of HOME that the general table does not have. */
const HOME_EXTENSION_GROUPS: [string, number][] = [
  [".dat", 9], [".idx", 9], [".java", 5], [".xml", 9], [".raw", 8], [".img", 8], [".dmg", 8], [".whl", 11], [".safetensors", 9],
  [".tar.gz", 3], [".zip", 3], [".log", 4], [".emlx", 4],
];

/** Long names: a long file in a deep Java path, a long bundle, long folders with rules, a short folder with a long rule title, names in other scripts. */
export const LONG_NAMES: TreeSpec = {
  work: {
    "very-long-monorepo-checkout-name-2026": {
      ".git": { lfs: { objects: { ab: { "83": { ab830356f1c2e4d7a9b08e1f5c3d6a2b7e4f90c1d8a3b5e6f7c2d4e1a9b0945507c: 1.6 * GB } } } } },
      src: {
        main: {
          java: {
            com: {
              company: {
                product: {
                  module: {
                    infrastructure: {
                      persistence: { "AbstractTransactionalRepositoryIntegrationTestWithEmbeddedDatabaseAndMockedClockSupport.java": 1.4 * GB },
                    },
                  },
                },
              },
            },
          },
        },
      },
      dist: { assets: { "vendor-react-dom.production.min.chunk-3f9a0c21d8e4b7aa9be1c04d77aa21f3.bundle.js": 1.1 * GB } },
    },
    gotools: {
      ".git": { HEAD: 4096 },
      go: { pkg: { mod: files("module", ".zip", 6, 2 * GB) }, build: { "out.o": 1.5 * GB, tmp: { "cache.bin": 900 * MB } } },
    },
  },
  Library: {
    Developer: {
      CoreSimulator: { Devices: { "com.apple.CoreSimulator.SimDeviceType.iPhone-17-Pro": { data: { Containers: files("container", ".db", 6, 3 * GB) } } } },
    },
  },
  Documents: {
    "Отчёты и черновики": {
      "Отчёт о проделанной работе за второй квартал 2026 года.docx": 900 * MB,
      "東京オリンピック開会式の写真アルバムと動画の全記録.zip": 1.3 * GB,
      "\u{1F469}\u200D\u{1F469}\u200D\u{1F467}\u200D\u{1F466} family photos \u{1F3D6}\uFE0F summer holidays at the sea 2026.jpg": 1.2 * GB,
      "Supercalifragilisticexpialidociousandsomemorewordswithoutanybreakatall.txt": 700 * MB,
      "a name with spaces   and several   gaps in it.pdf": 650 * MB,
      "cafe\u0301 de\u0301compose\u0301 notes of the meeting with the architects.md": 600 * MB,
    },
  },
};

const EXTENSION_GROUPS: [string, number][] = [
  [".pack", 9], [".jar", 11], [".idx", 9], [".db", 9], [".bin", 0], [".o", 6], [".a", 6],
  [".cpp", 5], [".js", 5], [".ts", 5], [".json", 9], [".txt", 4], [".md", 4],
];

/** A small deterministic random generator (mulberry32). */
export function random(seed: number): () => number {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

export function generateTree(options: TreeOptions): MockTree {
  const rnd = random(options.seed);
  const pick = <T>(list: readonly T[]): T => list[Math.floor(rnd() * list.length)]!;
  const normal = () => Math.sqrt(-2 * Math.log(1 - rnd())) * Math.cos(2 * Math.PI * rnd());
  const omit = new Set(options.omit ?? []);
  const spread = options.sizeSpread ?? 1;
  const dirNames = options.names ? [...DIR_NAMES, ...options.names] : DIR_NAMES;
  const fileStems = options.names ? [...FILE_STEMS, ...options.names] : FILE_STEMS;

  const wide = options.wide === true;
  // A wide tree: file sizes of each top folder are scaled by its own power-law factor.
  const scaleOf = new Map<MockNode, number>();
  function makeDir(name: string, parent: MockNode | null, depth: number, budget: number): MockNode {
    const dir = node(name, Kind.Dir, parent);
    if (wide) scaleOf.set(dir, depth === 1 ? Math.pow(1 - rnd() * 0.985, -1 / 0.9) : parent ? (scaleOf.get(parent) ?? 1) : 1);
    const chainShare = options.chainShare ?? 0;
    if (chainShare > 0 && depth >= 1 && depth <= 3 && budget > 20 && rnd() < chainShare) {
      dir.children.push(makeDir(pick(dirNames), dir, depth + 1, budget - 1));
      return dir;
    }
    const flat = depth > 1 && rnd() < 0.05;
    const wanted = wide
      ? depth === 0
        ? WIDE_TOP.length
        : depth === 1
          ? Math.round(Math.exp(Math.log(5) + rnd() * (Math.log(200) - Math.log(5))))
          : 2 + Math.floor(rnd() * 20)
      : flat
        ? 80 + Math.floor(rnd() * 300)
        : depth === 0
          ? 12 + Math.floor(rnd() * 10)
          : 2 + Math.floor(rnd() * (depth < 2 ? 14 : 24));
    const count = wide && depth < 2 ? wanted : Math.max(1, Math.min(budget, wanted));
    const dirShare = wide ? (depth === 0 ? 1 : depth === 1 ? 0.35 : depth < 4 ? 0.2 : 0) : flat ? 0 : depth < 2 ? 0.6 : depth < 8 ? 0.3 : 0.1;
    const theme = Math.floor(rnd() * KINDS.length);
    const subdirs: string[] = [];
    const used = new Set<string>();
    const top = depth === 0 ? [...(options.topNames ?? (wide ? WIDE_TOP : []))] : [];
    for (let i = 0; i < count; i++) {
      if (top.length > 0) subdirs.push(unique(top.shift()!, used));
      else if (rnd() < dirShare) subdirs.push(unique(pick(dirNames), used));
      else addFile(dir, rnd() < 0.6 ? theme : Math.floor(rnd() * KINDS.length), used);
    }
    const left = Math.max(0, budget - count);
    const weights = subdirs.map(() => rnd() + 0.1);
    const total = weights.reduce((a, b) => a + b, 0);
    subdirs.forEach((name, i) => {
      const child = makeDir(name, dir, depth + 1, Math.round((left * weights[i]!) / total));
      if (!omit.has(child.path)) dir.children.push(child);
    });
    return dir;
  }

  function addFile(dir: MockNode, kind: number, used: Set<string>): void {
    const [ext, group] = pick(KINDS[kind]!);
    const stem = pick(fileStems);
    const name = unique(`${stem}${Math.floor(rnd() * 9000) + 100}${ext}`, used);
    const file = node(name, Kind.File, dir);
    file.group = group;
    const logSize = wide
      ? MEAN_LOG_SIZE + Math.log(scaleOf.get(dir) ?? 1) + spread * (0.45 * (LOG_SIZE[kind]! - MEAN_LOG_SIZE) + 1.4 * normal())
      : MEAN_LOG_SIZE + spread * (LOG_SIZE[kind]! - MEAN_LOG_SIZE + 1.6 * normal());
    file.logical = Math.max(0, Math.round(Math.exp(logSize)));
    file.allocated = Math.ceil(file.logical / 4096) * 4096;
    file.age = mockAge(dir.path, file.path);
    if (!omit.has(file.path)) dir.children.push(file);
  }

  function node(name: string, kind: MockNode["kind"], parent: MockNode | null): MockNode {
    return {
      id: -1,
      name,
      path: parent ? childPath(parent.path, name) : options.rootPath,
      kind,
      allocated: 0,
      logical: 0,
      files: 0,
      dirs: 0,
      group: -1,
      age: -1,
      parent,
      children: [],
    };
  }

  // A tree of /: fixed folders down to the shares, random content below them.
  function makeSlash(name: string, parent: MockNode, depth: number, spec: SlashSpec, scale: number): MockNode {
    const dir = node(name, Kind.Dir, parent);
    const used = new Set<string>();
    for (let i = 0; i < 3; i++) addFile(dir, Math.floor(rnd() * KINDS.length), used);
    for (const [kid, value] of Object.entries(spec)) {
      used.add(kid);
      dir.children.push(typeof value === "number" ? makeDir(kid, dir, depth + 1, Math.max(2, Math.round(value * scale))) : makeSlash(kid, dir, depth + 1, value, scale));
    }
    return dir;
  }
  let root: MockNode;
  if (options.sample) {
    root = node(options.rootPath, Kind.Dir, null);
    graft(root, options.sample, [...KINDS.flat(), [".wav", 2], [".flac", 2]]);
  } else if (options.slash) {
    root = node(options.rootPath, Kind.Dir, null);
    const scale = Math.max(1, options.nodes) / slashTotal(SLASH);
    for (const [name, value] of Object.entries(SLASH)) {
      root.children.push(typeof value === "number" ? makeDir(name, root, 1, Math.max(2, Math.round(value * scale))) : makeSlash(name, root, 1, value, scale));
    }
  } else root = makeDir(options.rootPath, null, 0, Math.max(1, options.nodes));
  if (options.entities) graft(root, ENTITIES);
  if (options.longNames) graft(root, LONG_NAMES);
  if (options.home) graft(root, HOME, [...HOME_EXTENSION_GROUPS, ...EXTENSION_GROUPS]);
  if (options.namedCorner) graft(root, NAMED_CORNER, [...HOME_EXTENSION_GROUPS, ...EXTENSION_GROUPS]);
  for (const path of options.notEntered ?? []) {
    let dir = root;
    for (const name of path.split("/")) {
      const have = dir.children.find((c) => c.name === name && c.kind === Kind.Dir);
      const sub = have ?? node(name, Kind.Dir, dir);
      if (!have) dir.children.push(sub);
      dir = sub;
    }
    dir.children = [];
    dir.notEntered = true;
  }

  function graft(dir: MockNode, spec: TreeSpec, groups: readonly (readonly [string, number])[] = EXTENSION_GROUPS): void {
    for (const [name, value] of Object.entries(spec)) {
      if (typeof value === "number") {
        const file = node(name, Kind.File, dir);
        file.group = groups.find(([ext]) => name.endsWith(ext))?.[1] ?? (name.includes(".") ? 0 : 7);
        file.logical = value;
        file.allocated = Math.ceil(value / 4096) * 4096;
        file.age = mockAge(dir.path, file.path);
        dir.children.push(file);
        continue;
      }
      const have = dir.children.find((c) => c.name === name && c.kind === Kind.Dir);
      const sub = have ?? node(name, Kind.Dir, dir);
      if (!have) dir.children.push(sub);
      graft(sub, value, groups);
    }
  }

  return indexTree(root, options.idOffset ?? 0, options.protections);
}

/** Add the same contents on the next full scan as on the first visit to the mount. */
export function includeMounts(tree: MockTree, paths: readonly string[], scan: number): MockTree {
  if (!paths.length) return tree;
  const crossed = tree.crossed ?? [];
  for (const path of paths) {
    const dir = tree.byPath.get(path);
    if (!dir?.notEntered) continue;
    const branch = generateTree({
      rootPath: path, nodes: 1, seed: 1,
      sample: { projects: { "workspace.tar.gz": 5e9, "notes.txt": 4096 }, "build.img": 3e9 },
    });
    delete dir.notEntered;
    dir.children = branch.root.children;
    for (const child of dir.children) child.parent = dir;
    dir.protected = "a folder on another file system";
    for (const item of branch.byId.values()) item.protected = dir.protected;
    crossed.push(dir);
  }
  return { ...indexTree(tree.root, (scan - 1) * 1_000_003), crossed };
}

function indexTree(root: MockNode, offset: number, protections?: TreeOptions["protections"]): MockTree {
  const byId = new Map<number, MockNode>();
  const byPath = new Map<string, MockNode>();
  let next = 0;
  (function finish(n: MockNode): void {
    n.id = next === 0 ? 0 : next + offset;
    next++;
    byId.set(n.id, n);
    byPath.set(n.path, n);
    if (n.kind === Kind.Dir) {
      n.allocated = n.logical = n.files = n.dirs = 0;
      n.age = -1;
      for (const c of n.children) {
        finish(c);
        n.allocated += c.allocated;
        n.logical += c.logical;
        n.files += c.kind === Kind.File ? 1 : c.files;
        n.dirs += c.kind === Kind.Dir ? 1 + c.dirs : 0;
        if (c.age >= 0 && (n.age < 0 || c.age < n.age)) n.age = c.age;
      }
      n.children.sort((a, b) => b.allocated - a.allocated || a.name.localeCompare(b.name));
    }
  })(root);

  for (const [path, reason] of Object.entries(protections ?? {})) {
    const item = byPath.get(path);
    if (item) item.protected = reason;
  }
  return { root, byId, byPath, count: next };
}

function hash(text: string): number {
  let h = 2166136261;
  for (let i = 0; i < text.length; i++) h = Math.imul(h ^ text.charCodeAt(i), 16777619);
  return h >>> 0;
}

/**
 * Age class of a mock file from its path, so that the random sizes stay as
 * they were: files of one folder share a base age and spread a little around it.
 */
function mockAge(dirPath: string, path: string): number {
  const h = hash(path);
  if (h % 40 === 0) return -1;
  const base = hash(dirPath) % 6;
  const step = (h >>> 8) % 4;
  return Math.max(0, Math.min(5, base + (step === 0 ? -1 : step === 3 ? 1 : 0)));
}

function unique(name: string, used: Set<string>): string {
  let candidate = name;
  for (let i = 2; used.has(candidate); i++) candidate = `${name} ${i}`;
  used.add(candidate);
  return candidate;
}

export function ancestorsOf(node: MockNode): { id: number; name: string }[] {
  const list: { id: number; name: string }[] = [];
  for (let p = node.parent; p; p = p.parent) list.unshift({ id: p.id, name: p.name });
  return list;
}
