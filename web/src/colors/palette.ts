import { TONES_PER_WASH } from "../model/regions.ts";
import { defaultInputs, type Scheme, type ThemeInputs } from "../theme/inputs.ts";
import { contrast, mixOklab, oklchToHex, type Oklch } from "./oklch.ts";

export type { Scheme } from "../theme/inputs.ts";

/** Six region washes, then the background of folders that span several regions. */
const DAY: readonly Oklch[] = [
  { l: 0.8108, c: 0.0557, h: 243.5 },
  { l: 0.7843, c: 0.0712, h: 322.3 },
  { l: 0.7952, c: 0.0772, h: 140.3 },
  { l: 0.7834, c: 0.1173, h: 76.5 },
  { l: 0.7696, c: 0.0715, h: 192.4 },
  { l: 0.7911, c: 0.0724, h: 22 },
  { l: 0.9078, c: 0.0575, h: 95.4 },
];

const NIGHT: readonly Oklch[] = [
  { l: 0.479, c: 0.097, h: 246 },
  { l: 0.479, c: 0.099, h: 292 },
  { l: 0.457, c: 0.083, h: 173 },
  { l: 0.502, c: 0.102, h: 14 },
  { l: 0.443, c: 0.100, h: 217 },
  { l: 0.451, c: 0.100, h: 333 },
  { l: 0.420, c: 0.040, h: 230 },
];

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

/** A block's fill and the two text colours readable over it. */
export interface MapInk {
  fill: string;
  name: string;
  figure: string;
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
  contrast: number;
}

export interface Palette {
  readonly scheme: Scheme;
  readonly map: MapTheme;
  place(tone: number): MapInk;
  /** Age class from the server (0 to 5). Other values select the unknown class. */
  age(ageClass: number): MapInk;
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

/** Keep the sheet ink where possible. Some mid tones need black even on the night sheet. */
function mapInk(fill: string, { scheme, inkHex: ink }: MapTheme): MapInk {
  const nameAlpha = scheme === "dark" ? 0.97 : 0.86;
  for (const alpha of [0.65, 0.75, 0.85, 0.95, 1]) {
    const figure = mixHex(fill, ink, alpha);
    if (contrast(figure, fill) >= 4.5) return { fill, name: mixHex(fill, ink, Math.max(nameAlpha, alpha)), figure };
  }
  const figure = contrast("#ffffff", fill) >= 4.5 ? "#ffffff" : "#000000";
  return { fill, name: figure, figure };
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
    contrast: k,
  };
}

export function createPalette(scheme: Scheme, inputs: ThemeInputs = defaultInputs(scheme)): Palette {
  const map = createMapTheme(inputs, scheme);
  const scaled = (spec: Oklch) => oklchToHex({ ...spec, c: spec.c * inputs.mapChroma });
  const ages = AGE_SPECS[scheme].map((spec) => mapInk(scaled(spec), map));
  // Day mixes the rounded sRGB washes with paper. Night uses fixed OKLCH washes directly.
  const day = scheme === "light" ? DAY.map(scaled) : [];
  const tones: MapInk[] = [];
  function placeFill(tone: number): string {
    const wash = Math.floor(tone / TONES_PER_WASH);
    const small = tone % TONES_PER_WASH >= 5;
    const shade = tone % 5;
    if (scheme === "dark") {
      const { l, c, h } = NIGHT[wash]!;
      const delta = [0, 0.02, -0.017, -0.039, 0.038][shade]!;
      return oklchToHex({ l: l + delta - (small ? 0.024 : 0), c: small ? c * 0.86 : c, h });
    }
    const delta = [0, -0.07, 0.05, 0.12, -0.14][shade]!;
    return mixOklab(day[wash]!, map.paper, (small ? 0.7 : 0.54) + delta);
  }
  return {
    scheme,
    map,
    place: (tone) => tones[tone] ??= mapInk(placeFill(tone), map),
    age: (a) => ages[a >= 0 && a < AGE_UNKNOWN ? a : AGE_UNKNOWN]!,
  };
}
