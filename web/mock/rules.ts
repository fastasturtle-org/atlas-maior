import { Kind } from "../src/api/types.ts";
import type { Label } from "../src/api/rules.ts";
import { OF_CHECKOUT, type MockNode, type MockTree } from "./tree.ts";

interface MockRule {
  id: string;
  /** The folder name; empty for a rule that `test` decides. */
  name: string;
  title: string;
  explain: string;
  probe?: "line-file" | "json-key";
  label: Label;
  /** No title of its own: `title` is the title of the rule of its parent folder, as the server gives it. */
  untitled?: boolean;
  /** A folder that the name alone cannot tell: tried before the names, in order. */
  test?: (node: MockNode) => boolean;
  /**
   * A named place (mockup of `entity = true`): the name that a person knows, made from the folder name (the
   * server would fill a template of the rule); the key joins the places of one thing; the family joins similar things.
   */
  entity?: (node: MockNode) => MockEntity;
}

export interface MockEntity {
  name: string;
  key: string;
  /** Similar things that the list joins in one row: "<family> · N <unit>" (N things, not places). */
  family?: string;
  unit?: string;
}

interface MockGroup {
  id: string;
  title: string;
  description: string;
  draft: boolean;
  /** Its rules are tried before the rules of the other groups (the named places win over the general rules). */
  first?: boolean;
  rules: MockRule[];
  /** A group of a user file; replaces_builtin when it has the id of a built-in group. */
  user?: { file: string; replacesBuiltin: boolean };
}

const rule = (id: string, name: string, title: string, explain: string, more: Partial<MockRule> = {}): MockRule => ({
  id,
  name,
  title,
  explain,
  label: "auto",
  ...more,
});

const hasChild = (node: MockNode, name: string) => node.children.some((c) => c.name === name);

/** Rules by folder name only: enough for the page; the server has the real conditions. */
const BUILTIN_GROUPS: MockGroup[] = [
  {
    id: "macos",
    title: "macOS",
    description: "Folders that macOS and its apps keep.",
    draft: false,
    rules: [
      rule("app-cache", "cache", "App caches (per user)", "Application resources cached for the current user.", { untitled: true }),
      rule("tmp", "tmp", "Temp files", "Temporary files used by a running program or a previous session."),
      rule("logs", "logs", "App logs", "Application event logs and diagnostic reports.", { untitled: true }),
      rule("library-caches", "Caches", "App caches (per user)", "The user’s application caches are organized here by application."),
      rule("app-cache-folder", "", "App caches (per user)", "Cached resources and downloads for one application.", {
        untitled: true,
        test: (n) => n.parent?.name === "Caches" && !n.name.startsWith("claude-"),
      }),
      rule("derived-data", "DerivedData", "Xcode DerivedData", "Xcode build products, indexes and project logs.", { label: "both" }),
      rule("simulator-device", "", "Simulator device", "Applications, settings and files from a simulated Apple device.", {
        test: (n) => n.name.startsWith("com.apple.CoreSimulator."),
      }),
    ],
  },
  {
    id: "developer-tools",
    title: "Developer tools",
    description: "Build output and package caches.",
    draft: false,
    rules: [
      rule("node-modules", "node_modules", "Node packages (node_modules)", "Packages installed for the project, including its transitive dependencies."),
      rule("build", "build", "Build output", "Compiled files and intermediate output from the project build."),
      rule("target", "target", "Cargo build output", "Cargo build artifacts, dependency output and incremental compilation data."),
      rule("dist", "dist", "JavaScript dist folder", "Bundled JavaScript and other assets produced by the project."),
      rule("vendor", "vendor", "Vendored code", "Code from external dependencies stored with this project."),
      rule("go-cache", "", "Go module cache of the toolchain", "Module versions stored by the Go toolchain.", {
        test: (n) => n.name === "go" && hasChild(n, "pkg"),
      }),
      rule("git", ".git", "Git history (.git)", "Git objects, references, branches and stashes for the repository."),
      rule("git-checkout", "", "Git checkout", "A working tree with its Git metadata in .git.", {
        label: "name",
        test: (n) => hasChild(n, ".git"),
      }),
      rule("bazel-output", "", "Bazel build output and caches", "Bazel build products and external dependencies for this workspace.", {
        test: (n) => (n.parent?.name.startsWith("_bazel_") ?? false) && /^[0-9a-f]{16}$/.test(n.name),
      }),
    ],
  },
  {
    id: "claude",
    title: "Claude",
    description: "Folders of Claude Code and of the Claude desktop app.",
    draft: false,
    rules: [
      rule("code-home", "", "Claude Code home", "Claude Code settings, memory, session transcripts and caches.", {
        test: (n) => n.name === ".claude",
      }),
      rule("transcripts", "", "Claude Code session transcripts", "Claude Code session records organized by project folder.", {
        test: (n) => n.name === "projects" && n.parent?.name === ".claude",
      }),
      rule("code-caches", "", "Claude Code caches", "Cached data, shell snapshots and diagnostic logs for Claude Code.", {
        test: (n) => n.parent?.name === ".claude" && ["cache", "paste-cache", "shell-snapshots", "debug"].includes(n.name),
      }),
      rule("cli-cache", "", "Claude Code CLI cache (Library)", "Logs from the tool servers used by Claude Code.", {
        test: (n) => n.name === "claude-cli-nodejs" && n.parent?.name === "Caches",
      }),
    ],
  },
  {
    id: "jetbrains",
    title: "JetBrains",
    description: "JetBrains IDEs and the Toolbox app. A draft.",
    draft: true,
    rules: [rule("backups", "backups", "IDE backups", "Project and settings backups created by the IDE.")],
  },
  {
    id: "jetbrains-internal",
    title: "JetBrains internal",
    description: "The IntelliJ monorepo and the tools around it. A draft.",
    draft: true,
    rules: [rule("monorepo-out", "out", "Monorepo build output", "Compiled classes and artifacts from the IntelliJ monorepo.")],
  },
];

/** The parent folders of a node, nearest last, are these names. */
function under(node: MockNode, names: readonly string[]): boolean {
  let p = node.parent;
  for (let i = names.length - 1; i >= 0; i--, p = p?.parent ?? null) if (p?.name !== names[i]) return false;
  return true;
}

const PRODUCTS: Record<string, string> = {
  IntelliJIdea: "IntelliJ IDEA",
  IdeaIC: "IntelliJ IDEA CE",
  PyCharm: "PyCharm",
  WebStorm: "WebStorm",
  CLion: "CLion",
  GoLand: "GoLand",
  Rider: "Rider",
  RustRover: "RustRover",
  JetBrainsClient: "JetBrains Client",
};

/** "IntelliJIdea2027.1" is { product: "IntelliJ IDEA", version: "2027.1" }; null for a folder of no known IDE. */
function ideOf(name: string): { product: string; version: string } | null {
  const m = /^([A-Za-z]+?)(\d{3,4}\.\d+)$/.exec(name);
  const product = m ? PRODUCTS[m[1]!] : undefined;
  return m && product ? { product, version: m[2]! } : null;
}

const MONOREPO = (node: MockNode) => node.children.some((c) => c.name === ".ultimate.root.marker");

/** The IDE system folder of a node inside it, or null. */
const ideSystem = (node: MockNode | null) => (node && ideOf(node.name) && under(node, ["Library", "Caches", "JetBrains"]) ? node : null);

/** "of <checkout>" of a hash-named folder (the server would read it from a file inside: a probe). */
const ofCheckout = (node: MockNode) => OF_CHECKOUT[node.name] ?? "gone";

/**
 * The named places of a developer of the IntelliJ monorepo (mockup of the rule key `entity`). Names come from
 * the folder name by a template (product and version of an IDE), or from a probe (the checkout of a
 * hash-named index or Bazel output base).
 */
const ENTITY_GROUP: MockGroup = {
  id: "places",
  title: "JetBrains",
  description: "IDE folders, the Bazel caches and the tools of the IntelliJ monorepo, as named places.",
  draft: true,
  first: true,
  rules: [
    rule("caches-root", "", "JetBrains caches", "One folder per IDE version and per tool.", {
      test: (n) => n.name === "JetBrains" && under(n, ["Library", "Caches"]),
    }),
    rule("ide-system", "", "IDE version folder", "Indexes, caches, agent sessions and local history of one IDE version.", {
      test: (n) => ideSystem(n) !== null,
      entity: (n) => {
        const ide = ideOf(n.name)!;
        return { name: `${ide.product} ${ide.version} · system`, key: `system:${n.name}` };
      },
    }),
    rule("ide-index", "", "IDE indexes", "Indexes for source navigation and search in this IDE version.", {
      test: (n) => n.name === "index" && ideSystem(n.parent) !== null,
    }),
    rule("ide-agents", "", "IDE agent sessions", "Session records and history for coding agents in this IDE.", {
      test: (n) => n.name === "acp-agents" && ideSystem(n.parent) !== null,
    }),
    rule("ide-caches", "", "IDE caches", "Cached workspace and project data for this IDE version.", { test: (n) => n.name === "caches" && ideSystem(n.parent) !== null }),
    rule("ide-history", "", "IDE local history", "Snapshots of files recorded by the IDE’s Local History feature.", {
      test: (n) => n.name === "LocalHistory" && ideSystem(n.parent) !== null,
    }),
    rule("dev-build", "", "IDE dev build", "The system folder of an IDE built from the monorepo and run from it.", {
      test: (n) => n.name.startsWith("IDEA-U-") && under(n, ["Library", "Caches", "JetBrains"]),
      entity: (n) => ({ name: "IDEA dev build", key: `dev:${n.name}`, family: "IDEA dev build" }),
    }),
    rule("bazelisk", "", "Monorepo Bazel folder", "Bazel installations and shared disk cache used by the monorepo build.", {
      test: (n) => n.name === "monorepo-bazelisk" && under(n, ["Library", "Caches", "JetBrains"]),
      entity: () => ({ name: "Bazel disk cache · monorepo", key: "bazel:cache" }),
    }),
    rule("bazel-output", "", "Monorepo Bazel output (per checkout)", "Bazel build products and external dependencies for this workspace.", {
      probe: "line-file",
      test: (n) => n.parent?.name.startsWith("_bazel_") === true && n.children.some((c) => c.name === "DO_NOT_BUILD_HERE"),
      entity: (n) => ({ name: `Bazel output · ${ofCheckout(n)}`, key: `bazel:${n.name}` }),
    }),
    rule("monorepo-tools", "", "Monorepo tool downloads", "Tools that the monorepo build downloads.", {
      test: (n) => n.name === "monorepo-tools" && under(n, ["Library", "Caches", "JetBrains"]),
      entity: () => ({ name: "Monorepo tool downloads", key: "monorepo-tools" }),
    }),
    rule("code-engine", "", "Code Engine", "The language backends that IDE CLI runs.", {
      test: (n) => n.name === "code-engine" && under(n, ["Library", "Caches", "JetBrains"]),
      entity: () => ({ name: "Code Engine (IDE CLI backends)", key: "code-engine" }),
    }),
    rule("toolbox", "", "Toolbox app", "The Toolbox app, the IDEs it installed and its downloads.", {
      test: (n) => n.name === "Toolbox" && (under(n, ["Library", "Application Support", "JetBrains"]) || under(n, ["Library", "Caches", "JetBrains"])),
      entity: () => ({ name: "Toolbox", key: "toolbox" }),
    }),
    rule("ide-config", "", "IDE settings and plugins", "Settings, keymaps and plugins of one IDE version.", {
      test: (n) => ideOf(n.name) !== null && under(n, ["Library", "Application Support", "JetBrains"]),
      entity: (n) => {
        const ide = ideOf(n.name)!;
        return { name: `${ide.product} ${ide.version} · settings`, key: `settings:${n.name}`, family: `${ide.product} settings`, unit: "versions" };
      },
    }),
    rule("idecli-index", "", "IDE CLI search index", "Search indexes used by IDE CLI, grouped by checkout.", {
      test: (n) => n.name === "search-index" && under(n, ["Library", "Caches", "idecli"]),
      entity: () => ({ name: "IDE CLI search index", key: "idecli-index" }),
    }),
    rule("idecli-shard", "", "IDE CLI folder index", "The part of the IDE CLI search index of one checkout.", {
      test: (n) => n.parent?.name === "search-index" && under(n, ["Library", "Caches", "idecli", "search-index"]),
      entity: (n) => ({ name: `IDE CLI index · ${ofCheckout(n)}`, key: `idecli-index:${n.name}` }),
    }),
    rule("idecli", "", "IDE CLI", "Sessions and logs for IDE CLI.", {
      test: (n) => n.name === "idecli" && under(n, ["Library", "Application Support"]),
      entity: () => ({ name: "IDE CLI", key: "idecli" }),
    }),
    rule("accio", "", "accio data", "Source code indexes used by accio, organized by checkout.", {
      test: (n) => n.name === "accio" && under(n, [".cache"]),
      entity: () => ({ name: "accio data", key: "accio" }),
    }),
    rule("accio-shard", "", "accio index (per tree)", "The part of the accio code index of one checkout.", {
      probe: "json-key",
      test: (n) => n.parent?.name === "index" && under(n, [".cache", "accio", "index"]),
      entity: (n) => ({ name: `accio index · ${ofCheckout(n)}`, key: `accio-index:${n.name}` }),
    }),
    rule("branch-deck-pool", "", "Branch Deck worktree pool", "Git worktrees leased to Branch Deck sessions, grouped by repository.", {
      test: (n) => n.name === "pool" && n.parent?.name === ".branch-deck",
      entity: () => ({ name: "Branch Deck worktree pool", key: "branch-deck" }),
    }),
    rule("branch-deck-repo-pool", "", "Branch Deck worktree pool", "The worktrees of one repository.", {
      untitled: true,
      test: (n) => n.parent?.name === "pool" && n.parent.parent?.name === ".branch-deck",
      entity: (n) => ({ name: `Branch Deck pool · ${n.name.replace(/-[0-9a-f]+$/, "")}`, key: `branch-deck:${n.name}` }),
    }),
    rule("monorepo-checkout", "", "Monorepo checkout", "A working copy of the IntelliJ monorepo.", {
      test: MONOREPO,
      entity: (n) => ({ name: `Monorepo · ${n.name}`, key: `checkout:${n.path}` }),
    }),
    rule("monorepo-out", "", "Monorepo build output", "Compiled classes and artifacts from the IntelliJ monorepo.", {
      test: (n) => n.name === "out" && n.parent !== null && MONOREPO(n.parent),
      entity: (n) => ({ name: `Build output · ${n.parent!.name}`, key: `out:${n.path}` }),
    }),
  ],
};

/** A group of a user file, as `~/.config/maior/rules/mine.toml` gives it. */
const USER_GROUP: MockGroup = {
  id: "mine",
  title: "My folders",
  description: "Folder names defined in a local rules file.",
  draft: false,
  user: { file: "mine.toml", replacesBuiltin: false },
  rules: [
    rule("scratch", "scratch", "Scratch space", "Temporary working files for this project."),
    rule("renders", "renders", "Render output", "Rendered image sequences and animation frames."),
  ],
};

/** A user file with long texts: for a look at how the page wraps a long title, group and explanation. */
const LONG_GROUP: MockGroup = {
  id: "mine",
  title: "My places",
  description: "Folder names from a graphics project.",
  draft: false,
  user: { file: "mine.toml", replacesBuiltin: false },
  rules: [
    rule(
      "renders",
      "include",
      "Rendered frames from the spring animation project, including draft scenes, lighting studies and presentation sequences",
      "This folder contains one image per frame, grouped by shot and camera. Each sequence uses an identifier such as ExteriorCourtyardMorningLightWideShotWithForegroundMotionAndRollingClouds.",
    ),
    rule("images", "images", "Images", "Images produced by the graphics pipeline."),
  ],
};

interface Match {
  node: MockNode;
  rule: MockRule;
  group: MockGroup;
}

const zero = () => ({ places: 0, allocated: 0 });

function untitledOf(r: MockRule): { untitled?: true } {
  return r.untitled ? { untitled: true } : {};
}

function fileOf(group: MockGroup): string {
  return group.user?.file ?? `${group.id}.toml`;
}

function isInside(path: string, folder: string): boolean {
  return path === folder || path.startsWith(folder.endsWith("/") ? folder : `${folder}/`);
}

function description(rule: MockRule) {
  return {
    title: rule.title,
    ...untitledOf(rule),
    label: rule.label,
    entity: !!rule.entity,
    probe: rule.probe ?? null,
    explain: rule.explain,
  };
}

function ruleBody({ rule, group }: Match) {
  return {
    id: `${group.id}/${rule.id}`,
    group: group.id,
    group_title: group.title,
    draft: group.draft,
    ...description(rule),
    source: group.user ? "user" : "builtin",
    file: fileOf(group),
  };
}

export class MockRules {
  revision = 1;
  private groups: MockGroup[] = BUILTIN_GROUPS;
  readonly off = new Set<string>();
  errors: { file: string; line: number; column: number; key: string; message: string }[] = [];
  private cache: { tree: MockTree; revision: number; matches: Match[]; byNode: Map<MockNode, Match> } | null = null;

  changed(): void {
    this.revision++;
  }

  addUserGroup(): void {
    this.groups = [...BUILTIN_GROUPS, USER_GROUP];
    this.changed();
  }

  addEntityGroup(): void {
    this.groups = [ENTITY_GROUP, ...BUILTIN_GROUPS];
    this.changed();
  }

  addLongTexts(): void {
    this.groups = [...BUILTIN_GROUPS, LONG_GROUP];
    this.changed();
  }

  private index(tree: MockTree) {
    if (this.cache?.tree === tree && this.cache.revision === this.revision) return this.cache;
    const byName = new Map<string, { rule: MockRule; group: MockGroup }>();
    const tests: { rule: MockRule; group: MockGroup }[] = [];
    const first: { rule: MockRule; group: MockGroup }[] = [];
    for (const group of this.groups) {
      for (const r of group.rules) {
        if (this.off.has(`${group.id}/${r.id}`)) continue;
        if (group.first && r.test) first.push({ rule: r, group });
        else if (r.test) tests.push({ rule: r, group });
        else byName.set(r.name, { rule: r, group });
      }
    }
    const matches: Match[] = [];
    for (const node of tree.byId.values()) {
      if (node.kind !== Kind.Dir || !node.parent) continue;
      const found = first.find((t) => t.rule.test!(node)) ?? byName.get(node.name) ?? tests.find((t) => t.rule.test!(node));
      if (found) matches.push({ node, ...found });
    }
    matches.sort((a, b) => b.node.allocated - a.node.allocated || a.node.id - b.node.id);
    this.cache = { tree, revision: this.revision, matches, byNode: new Map(matches.map((m) => [m.node, m])) };
    return this.cache;
  }

  listing(tree: MockTree | null, scanId: number | null, matching = false, folder: MockNode | null = tree?.root ?? null) {
    const counts = new Map<MockRule, { places: number; allocated: number }>();
    if (tree && folder && !matching) {
      for (const m of this.index(tree).matches) {
        if (!isInside(m.node.path, folder.path)) continue;
        const count = counts.get(m.rule) ?? zero();
        count.places++;
        count.allocated += m.node.allocated;
        counts.set(m.rule, count);
      }
    }
    return {
      revision: this.revision,
      state: matching ? "matching" : "ready",
      scan_id: tree && !matching ? scanId : null,
      current: tree !== null && !matching,
      folder: folder ? { id: folder.id, path: folder.path } : null,
      match_ms: 3,
      groups: this.groups.map((g) => ({
        id: g.id,
        title: g.title,
        description: g.description,
        draft: g.draft,
        builtin: !g.user,
        source: g.user ? "user" : "builtin",
        replaces_builtin: g.user?.replacesBuiltin ?? false,
        file: fileOf(g),
        places: g.rules.reduce((sum, r) => sum + (counts.get(r)?.places ?? 0), 0),
        rules: g.rules.map((r) => {
          const id = `${g.id}/${r.id}`;
          return { id, ...description(r), off: this.off.has(id), ...(counts.get(r) ?? zero()) };
        }),
      })),
      errors: this.errors,
      settings_error: null,
    };
  }

  placesBody(tree: MockTree, scanId: number, folder: MockNode, group: string, offset: number, limit: number) {
    const chosen = this.index(tree).matches.filter(
      (m) => isInside(m.node.path, folder.path) && (!group || m.group.id === group),
    );
    return {
      scan_id: scanId,
      revision: this.revision,
      folder: { id: folder.id, path: folder.path },
      total: chosen.length,
      offset,
      items: chosen.slice(offset, offset + limit).map((m) => ({
        id: m.node.id,
        path: m.node.path,
        name: m.node.name,
        dir: m.node.kind === Kind.Dir,
        allocated: m.node.allocated,
        files: m.node.files,
        rule: ruleBody(m),
        ...this.namedPlace(tree, m),
      })),
    };
  }

  memberRule(tree: MockTree, node: MockNode) {
    const own = this.index(tree).byNode.get(node);
    return own ? { id: `${own.group.id}/${own.rule.id}`, title: own.rule.title, ...untitledOf(own.rule) } : null;
  }

  nodeFields(tree: MockTree, node: MockNode, matching = false) {
    if (matching) return { rules_state: "matching", rule: null, inside: null, places: [] };
    const { byNode } = this.index(tree);
    const own = byNode.get(node);
    let inside: Match | undefined;
    const places = [];
    for (let at: MockNode | null = node; at; at = at.parent) {
      const match = byNode.get(at);
      if (!match) continue;
      if (at !== node) inside ??= match;
      places.push({ id: at.id, ...this.placeRule(match), allocated: at.allocated, files: at.files, ...this.namedPlace(tree, match) });
    }
    return {
      rules_state: "ready",
      rule: own ? ruleBody(own) : null,
      inside: inside ? { id: inside.node.id, rule: `${inside.group.id}/${inside.rule.id}`, title: inside.rule.title, ...untitledOf(inside.rule) } : null,
      places: places.reverse(),
    };
  }

  private namedPlace(tree: MockTree, match: Match) {
    const entity = this.entities(tree).get(match.node);
    if (!entity) return {};
    const kind = match.rule.probe;
    const name = OF_CHECKOUT[match.node.name];
    const probe = kind ? { kind, state: name ? "ready" : "failed", text: name ?? "", exists: name ? name !== "gone" : null } : null;
    return { entity: { ...entity, probe } };
  }

  /**
   * The named places of the tree by node, with the size of the whole thing (all places of its key) and the
   * number of its places.
   */
  private entities(tree: MockTree): Map<MockNode, MockEntity & { total: number; places: number }> {
    if (this.entityCache?.tree === tree && this.entityCache.revision === this.revision) return this.entityCache.map;
    const named = this.index(tree).matches.flatMap((m) => (m.rule.entity ? [{ node: m.node, entity: m.rule.entity(m.node) }] : []));
    const totals = new Map<string, { total: number; places: number }>();
    for (const { node, entity } of named) {
      const t = totals.get(entity.key) ?? { total: 0, places: 0 };
      t.total += node.allocated;
      t.places++;
      totals.set(entity.key, t);
    }
    const map = new Map(named.map(({ node, entity }) => [node, { ...entity, ...totals.get(entity.key)! }]));
    this.entityCache = { tree, revision: this.revision, map };
    return map;
  }

  private entityCache: { tree: MockTree; revision: number; map: Map<MockNode, MockEntity & { total: number; places: number }> } | null = null;

  /** `entities` of a treemap: the named places among the given ids (rects and chain members). */
  mapEntities(tree: MockTree, ids: readonly number[]): Record<string, unknown> {
    const entities = this.entities(tree);
    const out: Record<string, unknown> = {};
    for (const id of ids) {
      const node = tree.byId.get(id);
      const e = node ? entities.get(node) : undefined;
      if (e) out[String(id)] = e;
    }
    return out;
  }

  private placeRule(m: Match) {
    return { rule: `${m.group.id}/${m.rule.id}`, title: m.rule.title, ...untitledOf(m.rule), label: m.rule.label };
  }

  /** `places` and `place_rules` of a treemap: the given ids (rects and chain members) that are places. */
  mapPlaces(tree: MockTree, ids: readonly number[]): { places: Record<string, number>; place_rules: unknown[] } {
    const own = new Map(this.index(tree).matches.map((m) => [m.node.id, m]));
    const places: Record<string, number> = {};
    const rules: Match[] = [];
    for (const id of ids) {
      const m = own.get(id);
      if (!m) continue;
      let k = rules.findIndex((r) => r.rule === m.rule && r.group === m.group);
      if (k < 0) k = rules.push(m) - 1;
      places[String(id)] = k;
    }
    return { places, place_rules: rules.map((m) => this.placeRule(m)) };
  }

  ruleKnown(id: string): boolean {
    return this.groups.some((g) => g.rules.some((r) => `${g.id}/${r.id}` === id));
  }
}
