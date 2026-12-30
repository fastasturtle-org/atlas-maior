import type { Group } from "../api/types.ts";
import { DEFAULT_INPUTS, defaultInputs, type Scheme, type ThemeInputs } from "../theme/inputs.ts";
import { contrast, mixOklab, oklchToHex, type Oklch } from "./oklch.ts";

export type { Scheme } from "../theme/inputs.ts";

export const GROUP_KEYS = [
  "data",
  "packages",
  "caches",
  "other",
  "archives",
  "build",
  "diskImages",
  "apps",
  "media",
  "images",
  "documents",
  "code",
] as const;
export type GroupKey = (typeof GROUP_KEYS)[number];

/** Names of the classes in the key of the map. */
export const GROUP_LABELS: Record<GroupKey, string> = {
  data: "Data, databases",
  packages: "Packages",
  caches: "Caches, indexes",
  other: "Other types",
  archives: "Archives",
  build: "Build output",
  diskImages: "Disk images, VMs",
  apps: "Apps, binaries",
  media: "Audio, video",
  images: "Images",
  documents: "Documents",
  code: "Source code",
};

/**
 * Class colours of the light and the night sheet. Hue follows the land-use
 * logic of atlases: data is forest green, other types open land, archives
 * sand, build output suburb pink, binaries brick, disk images lake blue,
 * audio and video deep water, caches marsh (water that comes and goes) and
 * packages a quarry umber (raw material that a build takes in). The night
 * sheet keeps the hue order of the day in muted mid tones (OKLab L 0.47 to
 * 0.62, low chroma) that step up and down in lightness around the hue circle,
 * so that neighbours differ by lightness as well as hue; other types is a
 * quiet filled slate. Every class is at least 0.22 OKLab L above the ground.
 * Pairs differ by at least 6 OKLab steps by day and 5 by night
 * (tests/colors.test.ts). Full saturation is kept for the selection.
 */
const GROUP_SPECS: Record<Scheme, Record<GroupKey, Oklch>> = {
  light: {
    other: { l: 0.9078, c: 0.0575, h: 95.4 },
    images: { l: 0.7843, c: 0.0712, h: 322.3 },
    media: { l: 0.6878, c: 0.0829, h: 277.7 },
    caches: { l: 0.7696, c: 0.0715, h: 192.4 },
    archives: { l: 0.7834, c: 0.1173, h: 76.5 },
    documents: { l: 0.7957, c: 0.006, h: 84.6 },
    code: { l: 0.7631, c: 0.1104, h: 109.3 },
    build: { l: 0.7911, c: 0.0724, h: 22 },
    apps: { l: 0.6371, c: 0.0955, h: 32.3 },
    packages: { l: 0.72, c: 0.075, h: 56 },
    diskImages: { l: 0.8108, c: 0.0557, h: 243.5 },
    data: { l: 0.7952, c: 0.0772, h: 140.3 },
  },
  dark: {
    other: { l: 0.448, c: 0.016, h: 262 },
    images: { l: 0.53, c: 0.066, h: 330 },
    media: { l: 0.48, c: 0.068, h: 290 },
    caches: { l: 0.52, c: 0.066, h: 198 },
    archives: { l: 0.62, c: 0.07, h: 74 },
    documents: { l: 0.5, c: 0.01, h: 250 },
    code: { l: 0.56, c: 0.04, h: 120 },
    build: { l: 0.57, c: 0.064, h: 4 },
    apps: { l: 0.47, c: 0.082, h: 26 },
    packages: { l: 0.54, c: 0.062, h: 52 },
    diskImages: { l: 0.57, c: 0.058, h: 242 },
    data: { l: 0.58, c: 0.075, h: 158 },
  },
};

/** Names of the age classes, from the youngest (0) to the oldest (5), then unknown. */
export const AGE_LABELS: readonly string[] = [
  "Under 1 week",
  "1 week to 1 month",
  "1 to 6 months",
  "6 to 12 months",
  "1 to 3 years",
  "3 years or more",
  "No date",
];

/** Index of the "unknown" ink among the age inks. */
export const AGE_UNKNOWN = 6;

/**
 * Age scales: lightness alone carries the order, so the map reads without
 * hue and for colour-blind eyes. Fresh is quiet, near the ground; old is the
 * strong colour, furthest from the ground and with the most chroma, and goes
 * warm (ochre, amber) while fresh stays cool, so old large blocks stand out.
 * The file lettering switches to dark ink over the lightest warm washes.
 */
const AGE_SPECS: Record<Scheme, readonly Oklch[]> = {
  light: [
    { l: 0.925, c: 0.022, h: 230 },
    { l: 0.87, c: 0.035, h: 210 },
    { l: 0.815, c: 0.06, h: 150 },
    { l: 0.76, c: 0.08, h: 105 },
    { l: 0.705, c: 0.105, h: 80 },
    { l: 0.655, c: 0.13, h: 62 },
    { l: 0.8, c: 0.004, h: 90 },
  ],
  dark: [
    { l: 0.406, c: 0.065, h: 254 },
    { l: 0.458, c: 0.082, h: 229 },
    { l: 0.506, c: 0.085, h: 191 },
    { l: 0.573, c: 0.085, h: 154 },
    { l: 0.655, c: 0.109, h: 94 },
    { l: 0.743, c: 0.132, h: 73 },
    { l: 0.45, c: 0.01, h: 250 },
  ],
};

/** The colour key of each group name of the server (`src/query/groups.cpp`); tests/colors.test.ts keeps the two in step. */
export const GROUP_OF_NAME: Readonly<Record<string, GroupKey>> = {
  other: "other",
  images: "images",
  "audio and video": "media",
  archives: "archives",
  documents: "documents",
  "source code": "code",
  "build output": "build",
  "applications and binaries": "apps",
  "disk images and VM": "diskImages",
  "data and databases": "data",
  "caches and indexes": "caches",
  "packages and dependencies": "packages",
};

/** Maps a server group name to a colour key. The server owns the names; unknown names get "other". */
export function groupKey(name: string): GroupKey {
  return Object.hasOwn(GROUP_OF_NAME, name) ? GROUP_OF_NAME[name]! : "other";
}

/** The inks of one class: the fill of a file, its edge, the line of a folder of this class, and tints toward the paper. */
export interface GroupInk {
  fill: string;
  /** File name and size on this fill. */
  name: string;
  figure: string;
  /** Right and bottom edge of a file block. */
  edge: string;
  /** Borders of deep folders whose main class this is. */
  line: string;
  /** Tints from strong to pale: index 0 to 5. */
  tones: readonly string[];
}

/** Colours and fonts of the map other than the class colours. */
export interface MapTheme {
  scheme: Scheme;
  paper: string;
  inkHex: string;
  /** The ink at an opacity, as a CSS colour. */
  ink(alpha: number): string;
  /** The paper at an opacity, for halos and veils. */
  paperAlpha(alpha: number): string;
  /** The overprint red of the selection. */
  overprint: string;
  /** The light veil over the map outside the folder in focus. */
  veil: string;
  serif: string;
  sans: string;
  /** The hatch of the blocks in the delete set: a strong line with a thin halo, readable over any fill. */
  setHatch: { line: string; halo: string };
  /** Opacity of the border lines by nesting level 1, 2, 3; deeper levels use the class line. */
  borderAlpha: readonly [number, number, number];
  contrast: number;
}

export interface Palette {
  readonly scheme: Scheme;
  readonly map: MapTheme;
  /** The inks of a server group id; unknown ids get "other". */
  group(groupId: number): GroupInk;
  ink(key: GroupKey): GroupInk;
  /** Fill of a file of a server group. */
  file(groupId: number): string;
  /** Fill of a key, for the key of the map and the lists. */
  key(key: GroupKey): string;
  /** Group key of a server group id. */
  keyOf(groupId: number): GroupKey;
  /** The inks of an age class from the server (0 to 5); -1 or any other value gets "unknown". */
  age(ageClass: number): GroupInk;
}

/** Mixes two hex colours in sRGB, t = 0 gives a. */
export function mixHex(a: string, b: string, t: number): string {
  const pa = parseHex(a);
  const pb = parseHex(b);
  const out = pa.map((v, i) => Math.round(v + (pb[i]! - v) * t));
  return `#${out.map((v) => v.toString(16).padStart(2, "0")).join("")}`;
}

export function hexAlpha(hex: string, alpha: number): string {
  const [r, g, b] = parseHex(hex);
  return `rgba(${r}, ${g}, ${b}, ${Math.round(Math.min(1, Math.max(0, alpha)) * 1000) / 1000})`;
}

function parseHex(hex: string): [number, number, number] {
  const h = hex.replace("#", "");
  return [0, 2, 4].map((i) => Number.parseInt(h.slice(i, i + 2), 16)) as [number, number, number];
}

/** How far each tone goes from the fill toward the paper. */
const TONES: Record<Scheme, readonly number[]> = {
  light: [0.4, 0.56, 0.44, 0.33, 0.23, 0.14],
  dark: [0.3, 0.3, 0.22, 0.22, 0.22, 0.22],
};

/** Keep the sheet ink where possible. Some mid tones need black even on the night sheet. */
function fileText(fill: string, scheme: Scheme, ink: string) {
  const nameAlpha = scheme === "dark" ? 0.97 : 0.86;
  for (const alpha of [0.65, 0.75, 0.85, 0.95, 1]) {
    const figure = mixHex(fill, ink, alpha);
    if (contrast(figure, fill) >= 4.5) return { name: mixHex(fill, ink, Math.max(nameAlpha, alpha)), figure };
  }
  const figure = contrast("#ffffff", fill) >= 4.5 ? "#ffffff" : "#000000";
  return { name: figure, figure };
}

/**
 * The inks of a class from its fill. By day the lines and edges are a darker
 * ink and the tints go toward the paper in sRGB, as on a print. By night
 * edges and folder lines are gaps in the ground colour, and the tints are one
 * step toward the ground, mixed in OKLab so that a hue stays clean.
 */
export function classInk(fill: string, scheme: Scheme, paper: string, ink: string): GroupInk {
  if (scheme === "light") {
    return {
      fill,
      ...fileText(fill, scheme, ink),
      edge: mixHex(fill, ink, 0.2),
      line: mixHex(fill, ink, 0.58),
      tones: TONES.light.map((t) => mixHex(fill, paper, t)),
    };
  }
  return {
    fill,
    ...fileText(fill, scheme, ink),
    edge: paper,
    line: paper,
    tones: TONES.dark.map((t) => mixOklab(fill, paper, t)),
  };
}

export function createMapTheme(inputs: ThemeInputs, scheme: Scheme): MapTheme {
  const paper = oklchToHex(inputs.paper);
  const ink = oklchToHex(inputs.ink);
  const k = inputs.contrast;
  const inkCache = new Map<number, string>();
  const paperCache = new Map<number, string>();
  const dark = scheme === "dark";
  return {
    scheme,
    paper,
    inkHex: ink,
    ink: (a) => {
      let c = inkCache.get(a);
      if (!c) inkCache.set(a, (c = hexAlpha(ink, a * k)));
      return c;
    },
    paperAlpha: (a) => {
      let c = paperCache.get(a);
      if (!c) paperCache.set(a, (c = hexAlpha(paper, a)));
      return c;
    },
    overprint: oklchToHex(inputs.overprint),
    veil: hexAlpha(paper, dark ? 0.32 : 0.28),
    setHatch: dark ? { line: hexAlpha(paper, 0.92), halo: hexAlpha(ink, 0.3) } : { line: hexAlpha(ink, 0.78), halo: hexAlpha(paper, 0.55) },
    serif: inputs.serif,
    sans: inputs.sans,
    borderAlpha: dark ? [0.8, 0.7, 0.95] : [0.92, 0.82, 0.95],
    contrast: k,
  };
}

export function createPalette(
  groups: readonly Group[],
  scheme: Scheme,
  inputs: ThemeInputs = scheme === "light" ? DEFAULT_INPUTS : defaultInputs(scheme),
): Palette {
  const paper = oklchToHex(inputs.paper);
  const ink = oklchToHex(inputs.ink);
  const inks = {} as Record<GroupKey, GroupInk>;
  for (const key of GROUP_KEYS) {
    const spec = GROUP_SPECS[scheme][key];
    inks[key] = classInk(oklchToHex({ ...spec, c: spec.c * inputs.mapChroma }), scheme, paper, ink);
  }
  const ages = AGE_SPECS[scheme].map((spec) =>
    classInk(oklchToHex({ ...spec, c: spec.c * inputs.mapChroma }), scheme, paper, ink),
  );
  const keyById = new Map<number, GroupKey>();
  for (const g of groups) keyById.set(g.id, groupKey(g.name));
  const keyOf = (id: number): GroupKey => keyById.get(id) ?? "other";
  return {
    scheme,
    map: createMapTheme(inputs, scheme),
    group: (id) => inks[keyOf(id)],
    ink: (key) => inks[key],
    file: (id) => inks[keyOf(id)].fill,
    key: (key) => inks[key].fill,
    keyOf,
    age: (a) => ages[a >= 0 && a < AGE_UNKNOWN ? a : AGE_UNKNOWN]!,
  };
}
