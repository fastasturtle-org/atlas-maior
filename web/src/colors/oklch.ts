/** A colour in OKLCH: lightness 0..1, chroma 0..~0.37, hue in degrees. */
export interface Oklch {
  l: number;
  c: number;
  h: number;
}

function toLinearSrgb({ l, c, h }: Oklch): [number, number, number] {
  const rad = (h * Math.PI) / 180;
  const a = c * Math.cos(rad);
  const b = c * Math.sin(rad);
  const l_ = (l + 0.3963377774 * a + 0.2158037573 * b) ** 3;
  const m_ = (l - 0.1055613458 * a - 0.0638541728 * b) ** 3;
  const s_ = (l - 0.0894841775 * a - 1.291485548 * b) ** 3;
  return [
    4.0767416621 * l_ - 3.3077115913 * m_ + 0.2309699292 * s_,
    -1.2684380046 * l_ + 2.6097574011 * m_ - 0.3413193965 * s_,
    -0.0041960863 * l_ - 0.7034186147 * m_ + 1.707614701 * s_,
  ];
}

function inGamut(rgb: readonly number[]): boolean {
  return rgb.every((v) => v >= -1e-4 && v <= 1 + 1e-4);
}

function encode(v: number): number {
  const x = Math.min(1, Math.max(0, v));
  const s = x <= 0.0031308 ? 12.92 * x : 1.055 * x ** (1 / 2.4) - 0.055;
  return Math.round(s * 255);
}

/**
 * Converts to an sRGB hex colour. A colour outside sRGB keeps its lightness
 * and hue and loses chroma until it fits, which keeps palettes even.
 */
export function oklchToHex(color: Oklch): string {
  let rgb = toLinearSrgb(color);
  if (!inGamut(rgb)) {
    let lo = 0;
    let hi = color.c;
    for (let i = 0; i < 20; i++) {
      const mid = (lo + hi) / 2;
      if (inGamut(toLinearSrgb({ ...color, c: mid }))) lo = mid;
      else hi = mid;
    }
    rgb = toLinearSrgb({ ...color, c: lo });
  }
  return `#${rgb.map((v) => encode(v).toString(16).padStart(2, "0")).join("")}`;
}

function decode(v: number): number {
  const s = v / 255;
  return s <= 0.04045 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4;
}

/** OKLab of a hex colour: lightness and the two opponent axes. */
export function hexToOklab(hex: string): [number, number, number] {
  const n = Number.parseInt(hex.slice(1, 7), 16);
  const r = decode((n >> 16) & 255);
  const g = decode((n >> 8) & 255);
  const b = decode(n & 255);
  const l = Math.cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
  const m = Math.cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
  const s = Math.cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
  return [
    0.2104542553 * l + 0.793617785 * m - 0.0040720468 * s,
    1.9779984951 * l - 2.428592205 * m + 0.4505937099 * s,
    0.0259040371 * l + 0.7827717662 * m - 0.808675766 * s,
  ];
}

/** Mixes two hex colours in OKLab, t = 0 gives a: the hue stays clean on the way (no grey or brown middle as in sRGB). */
export function mixOklab(a: string, b: string, t: number): string {
  const pa = hexToOklab(a);
  const pb = hexToOklab(b);
  const [l, x, y] = pa.map((v, i) => v + (pb[i]! - v) * t) as [number, number, number];
  const h = (Math.atan2(y, x) * 180) / Math.PI;
  return oklchToHex({ l, c: Math.hypot(x, y), h: h < 0 ? h + 360 : h });
}

/** Distance of two hex colours in OKLab (×100, about one step of ΔE). */
export function oklabDistance(a: string, b: string): number {
  const pa = hexToOklab(a);
  const pb = hexToOklab(b);
  return 100 * Math.hypot(pa[0] - pb[0], pa[1] - pb[1], pa[2] - pb[2]);
}

/** Relative luminance (WCAG) of a hex colour, 0..1. */
export function luminance(hex: string): number {
  const n = Number.parseInt(hex.slice(1, 7), 16);
  const lin = (c: number) => {
    const s = c / 255;
    return s <= 0.04045 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4;
  };
  return 0.2126 * lin((n >> 16) & 255) + 0.7152 * lin((n >> 8) & 255) + 0.0722 * lin(n & 255);
}

/** WCAG contrast ratio of two hex colours. */
export function contrast(a: string, b: string): number {
  const [hi, lo] = [luminance(a), luminance(b)].sort((x, y) => y - x) as [number, number];
  return (hi + 0.05) / (lo + 0.05);
}
