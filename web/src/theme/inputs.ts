import type { Oklch } from "../colors/oklch.ts";

export type Scheme = "light" | "dark";
export type ThemeChoice = "auto" | Scheme;

/**
 * The few numbers a look is made of. The CSS custom properties `--in-*` on
 * the root element hold them; the chrome derives its roles in CSS and the
 * map derives its colours here, so both follow one set of inputs.
 */
export interface ThemeInputs {
  paper: Oklch;
  ink: Oklch;
  /** The red of the selection. */
  overprint: Oklch;
  /** 1 is the default; higher values make lines and secondary text stronger. */
  contrast: number;
  /** Scales the chroma of the day region washes and both age scales. */
  mapChroma: number;
  /** Font families: the serif for place names, the sans for figures. */
  serif: string;
  sans: string;
}

const LIGHT: ThemeInputs = {
  paper: { l: 0.966, c: 0.013, h: 90 },
  ink: { l: 0.335, c: 0.032, h: 232 },
  overprint: { l: 0.5337, c: 0.18, h: 23 },
  contrast: 1,
  mapChroma: 1,
  serif: '"Baskerville", "Garamond", "Palatino Linotype", Palatino, Georgia, serif',
  sans: '"Avenir Next", "Segoe UI Variable Text", "Segoe UI", "Noto Sans", Cantarell, system-ui, sans-serif',
};

const DARK: ThemeInputs = {
  ...LIGHT,
  paper: { l: 0.224, c: 0.025, h: 244 },
  ink: { l: 0.961, c: 0.012, h: 90 },
  overprint: { l: 0.7226, c: 0.1723, h: 28 },
};

export const DEFAULT_INPUTS = LIGHT;

/** The inputs of the built-in look for a scheme, used until the page styles are read. */
export function defaultInputs(scheme: Scheme): ThemeInputs {
  return scheme === "dark" ? DARK : LIGHT;
}

const COLOR_INPUTS: readonly ("paper" | "ink" | "overprint")[] = ["paper", "ink", "overprint"];

/** Reads the inputs from computed CSS custom properties; missing or bad values keep the defaults of the scheme. */
export function readThemeInputs(read: (name: string) => string, scheme: Scheme = "light"): ThemeInputs {
  const base = defaultInputs(scheme);
  const num = (name: string, fallback: number) => {
    const value = Number.parseFloat(read(name));
    return Number.isFinite(value) ? value : fallback;
  };
  const inputs: ThemeInputs = { ...base };
  for (const key of COLOR_INPUTS) {
    const color = base[key];
    inputs[key] = {
      l: num(`--in-${key}-l`, color.l),
      c: num(`--in-${key}-c`, color.c),
      h: num(`--in-${key}-h`, color.h),
    };
  }
  inputs.contrast = num("--in-contrast", base.contrast);
  inputs.mapChroma = num("--in-map-chroma", base.mapChroma);
  const serif = read("--font-serif").trim();
  if (serif) inputs.serif = serif;
  const sans = read("--font-ui").trim();
  if (sans) inputs.sans = sans;
  return inputs;
}

/** The theme named in the page address (`?theme=dark`), if any. */
export function themeFromUrl(url: URL): ThemeChoice | null {
  const value = url.searchParams.get("theme");
  return value === "light" || value === "dark" || value === "auto" ? value : null;
}

export function resolveScheme(choice: ThemeChoice, systemDark: boolean): Scheme {
  if (choice === "auto") return systemDark ? "dark" : "light";
  return choice;
}
