import { mockFetch } from "../mock/fetch.ts";
import { MockServer, type MockServerOptions } from "../mock/server.ts";
import { generateTree, type TreeOptions } from "../mock/tree.ts";
import { ApiClient } from "../src/api/client.ts";
import type { PlaceRule } from "../src/api/rules.ts";
import type { WireRect } from "../src/api/types.ts";
import { buildLayout, type TreemapLayout } from "../src/model/layout.ts";

export const TOKEN = "t0k3n";
export const ROOT = "/Users/test";

export interface Clock {
  now: () => number;
  advance: (ms: number) => void;
}

export function manualClock(start = 1_000_000): Clock {
  let t = start;
  return { now: () => t, advance: (ms) => (t += ms) };
}

export function makeServer(
  options: Partial<MockServerOptions> & { tree?: Partial<TreeOptions>; omitInScan?: Record<number, string[]> } = {},
) {
  const clock = manualClock();
  const server = new MockServer({
    token: TOKEN,
    rootPath: ROOT,
    scanMs: 1000,
    now: clock.now,
    makeTree: (n, deleted) =>
      generateTree({
        rootPath: ROOT,
        nodes: 400,
        seed: 11,
        idOffset: (n - 1) * 100_000,
        omit: [...deleted, ...(options.omitInScan?.[n] ?? [])],
        ...options.tree,
      }),
    ...options,
  });
  const api = new ApiClient({ token: TOKEN, fetch: mockFetch(server) });
  return { server, api, clock };
}

/**
 * A small hand-made layout: root 0 with dir 1 (files 3, 4) and file 2, plus
 * an "other" block in dir 1. `ages` gives the age class of each slot.
 */
export function sampleLayout(ages?: readonly number[]): TreemapLayout {
  const plain = [
    [0, -1, 0, 1, -1, 0, 0, 200, 100],
    [1, 0, 1, 1, -1, 2, 16, 120, 82],
    [2, 0, 1, 0, 5, 122, 16, 76, 82],
    [3, 1, 2, 0, 1, 4, 32, 60, 64],
    [4, 1, 2, 0, 4, 64, 32, 40, 64],
    [-1, 1, 2, 2, -1, 104, 32, 16, 64],
  ] satisfies WireRect[];
  const rects: WireRect[] = ages ? plain.map((r, i) => [...r, ages[i]!]) : plain;
  return buildLayout({
    scanId: 1,
    rootId: 0,
    width: 200,
    height: 100,
    truncated: false,
    rects,
    labels: { "0": "root", "1": "dir" },
  });
}

/** Rules of the places of entityLayout, as the treemap gives them. */
export const ENTITY_RULES = [
  { rule: "developer-tools/bazel-output", title: "Bazel output base", label: "auto" },
  { rule: "developer-tools/git-checkout", title: "Git checkout", label: "name" },
  { rule: "developer-tools/node-modules", title: "Packages of a Node project", label: "auto" },
  { rule: "developer-tools/docker-disk", title: "Docker disk image", label: "auto" },
] as const;

/**
 * A map with places of the rules: `_bazel_x/3f9a0c21d8e4b7aa` (Bazel output
 * base, 41 GB) with execroot/a.o, a checkout `app` with `node_modules/x/a.js`
 * and `src/main.c`, and the file place `Docker.raw`. Slots in comments.
 */
export function entityLayout(places = true): TreemapLayout {
  const rects: WireRect[] = [
    [0, -1, 0, 1, -1, 0, 0, 1200, 800, 1], // 0 root
    [10, 0, 1, 1, -1, 0, 0, 600, 800, 1], // 1 _bazel_x
    [11, 10, 2, 1, -1, 0, 0, 600, 600, 1], // 2 3f9a0c21d8e4b7aa
    [14, 10, 2, 0, 0, 0, 600, 600, 200, 1], // 3 install.bin
    [12, 11, 3, 1, -1, 0, 0, 600, 600, 1], // 4 execroot
    [13, 12, 4, 0, 7, 0, 0, 400, 600, 1], // 5 a.o
    [15, 12, 4, 0, 7, 400, 0, 200, 600, 1], // 6 b.o
    [20, 0, 1, 1, -1, 600, 0, 600, 600, 1], // 7 app
    [21, 20, 2, 1, -1, 600, 0, 400, 600, 1], // 8 node_modules
    [22, 21, 3, 1, -1, 600, 0, 400, 400, 1], // 9 x
    [23, 22, 4, 0, 6, 600, 0, 400, 400, 1], // 10 a.js
    [26, 21, 3, 0, 6, 600, 400, 400, 200, 1], // 11 b.js
    [24, 20, 2, 1, -1, 1000, 0, 200, 600, 1], // 12 src
    [25, 24, 3, 0, 6, 1000, 0, 200, 600, 1], // 13 main.c
    [30, 0, 1, 0, 9, 600, 600, 600, 200, 1], // 14 Docker.raw
  ];
  const names: Record<string, string> = {
    "0": "/Users/x", "10": "_bazel_x", "11": "3f9a0c21d8e4b7aa", "14": "install.bin", "12": "execroot", "13": "a.o", "15": "b.o",
    "20": "app", "21": "node_modules", "22": "x", "23": "a.js", "26": "b.js", "24": "src", "25": "main.c", "30": "Docker.raw",
  };
  const values: Record<string, number> = {
    "0": 100e9, "10": 50e9, "11": 41e9, "14": 9e9, "12": 41e9, "13": 30e9, "15": 11e9,
    "20": 30e9, "21": 20e9, "22": 13e9, "23": 13e9, "26": 7e9, "24": 10e9, "25": 10e9, "30": 20e9,
  };
  const [bazel, checkout, packages, docker] = ENTITY_RULES;
  return buildLayout({
    scanId: 1,
    rootId: 0,
    width: 1200,
    height: 800,
    truncated: false,
    rects,
    labels: names,
    values,
    places: places ? new Map<number, PlaceRule>([[11, bazel], [20, checkout], [21, packages], [30, docker]]) : undefined,
    placesStamp: places ? { state: "ready", revision: 1 } : null,
  });
}
