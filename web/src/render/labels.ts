import { Kind } from "../api/types.ts";
import { formatFigure } from "../format/format.ts";
import { cutHash, graphemes, middleElide, safeText } from "../format/names.ts";
import { entityName, needsCaption, tabText, type TabName } from "../model/entity.ts";
import { placeOf, type TreemapLayout } from "../model/layout.ts";
import { entityOfSlot } from "../model/namedlook.ts";
import { regions } from "../model/regions.ts";

/** Pure layout in map coordinates. Rendering, picking and the side index share these boxes. */

export interface Box {
  x: number;
  y: number;
  w: number;
  h: number;
}

export interface RegionLabel {
  type: "region";
  slot: number;
  text: string;
  font: string;
  size: number;
  /** Centre of the text and its baseline. */
  x: number;
  y: number;
  fig: string;
  figFont: string;
  figY: number;
  nameOffset?: number;
  figureOffset?: number;
  /** The space the label keeps free. */
  box: Box;
}

export interface TabLabel {
  type: "tab";
  slot: number;
  level: number;
  lines?: string[];
  pad?: number;
  edge?: "left" | "right" | "low";
  /** The tab of a named place. */
  entity?: boolean;
  text: string;
  font: string;
  fig: string | null;
  figFont: string;
  box: Box;
}

export interface FileLabel {
  type: "file";
  slot: number;
  /** The name of a named place set across its block: ink of the sheet, the italic face. */
  entity?: boolean;
  lines: string[];
  font: string;
  lineHeight: number;
  /** Centre of the text block and its top. */
  x: number;
  top: number;
  fig: string | null;
  figFont: string;
  box: Box;
}

export interface FigureLabel {
  type: "figure";
  slot: number;
  text: string;
  font: string;
  x: number;
  y: number;
  box: Box;
}

export type MapLabel = RegionLabel | TabLabel | FileLabel | FigureLabel;

export interface LabelFonts {
  serif: string;
  sans: string;
}

/** A named place too small for its label but large enough to matter: a small corner sign in its block. */
export interface NamedSign {
  slot: number;
  x: number;
  y: number;
}

export interface LabelPlan {
  labels: MapLabel[];
  /** Named places that show a sign in place of their label. */
  signs?: NamedSign[];
  /** Labels that gave way to a region name. */
  hidden: number;
}

export type Measure = (font: string, text: string) => number;

/** The smallest type on the map. */
export const MIN_LABEL_PX = 10.5;
/** Below this width the map is a phone map: fewer labels, not smaller type. */
export const PHONE_WIDTH = 600;

/** Label thresholds to send with a treemap request: every block this large gets a name and a value. */
export const LABEL_MIN_W = 39;
export const LABEL_MIN_H = 14;

export function labelFonts(fonts: LabelFonts) {
  const serif = fonts.serif;
  const sans = fonts.sans;
  return {
    region: (px: number) => `400 ${px}px ${serif}`,
    tab1: `600 12.5px ${serif}`,
    tab2: `400 11.5px ${serif}`,
    // A named place: the italic of the same serif, the one italic of the page (as the rule notes of the path line).
    named1: `italic 600 12.5px ${serif}`,
    named2: `italic 400 12px ${serif}`,
    namedRegion: (px: number) => `italic 400 ${px}px ${serif}`,
    lake: `400 18px ${serif}`,
    file: `400 15px ${serif}`,
    sound: `400 11.5px ${sans}`,
    fig: `400 11px ${sans}`,
    regionFig: (px: number) => `400 ${px}px ${sans}`,
  };
}

/** Sizes of the region names on a sheet of 1124×852, largest first: 4 steps by the share of the sheet. */
export const REGION_STEPS = [44, 35, 28, 22] as const;
const REGION_SHARES = [0.35, 0.15, 0.07, 0];
const REFERENCE_SIDE = Math.sqrt(1124 * 852);

/**
 * The region name sizes to try for a region with this share of a W×H sheet,
 * largest first. The steps scale with the side of the sheet; a phone sheet
 * keeps them at 0.62 or more, so the smallest step stays readable.
 */
export function regionSizes(share: number, W: number, H: number): number[] {
  const k = Math.min(1.3, Math.max(0.62, Math.sqrt(W * H) / REFERENCE_SIDE));
  const first = REGION_SHARES.findIndex((min) => share >= min);
  return REGION_STEPS.slice(Math.max(0, first)).map((px) => Math.max(MIN_LABEL_PX, Math.round(px * k)));
}

/** The size figure under a region name grows with the name, from 12 px (11 on a phone) to 17 px. */
export function regionFigPx(size: number, phone: boolean): number {
  return Math.min(17, Math.max(phone ? 11 : 12, Math.round(size * 0.4)));
}

const ELLIPSIS = "…";
const SEP = " / ";

/**
 * "a / b / c": the middle is cut first, then all after the head; the head
 * itself only when `cut`, its name before its tail.
 */
export function fitChain(names: readonly TabName[], maxW: number, width: (s: string) => number, cut: boolean): string | null {
  if (names.length === 0 || maxW <= 0) return null;
  const texts = names.map(tabText);
  let s = texts.join(SEP);
  if (width(s) <= maxW) return s;
  const head = texts[0]!;
  if (texts.length > 2) {
    let suffix = "";
    for (let i = texts.length - 1; i >= 2; i--) {
      const next = SEP + texts[i] + suffix;
      if (width(head + SEP + ELLIPSIS + next) > maxW) break;
      suffix = next;
    }
    if (suffix) return head + SEP + ELLIPSIS + suffix;
  }
  if (texts.length > 1) {
    s = `${head}${SEP}${ELLIPSIS}`;
    if (width(s) <= maxW) return s;
  }
  if (!cut) return null;
  const { name, tail } = names[0]!;
  const chars = graphemes(name);
  for (let k = chars.length - 1; k >= 3; k--) {
    s = chars.slice(0, k).join("") + ELLIPSIS + tail;
    if (width(s) <= maxW) return s;
  }
  return null;
}

function overlap(a: Box, b: Box): number {
  const w = Math.min(a.x + a.w, b.x + b.w) - Math.max(a.x, b.x);
  const h = Math.min(a.y + a.h, b.y + b.h) - Math.max(a.y, b.y);
  return w > 0 && h > 0 ? w * h : 0;
}

function rectOf(layout: TreemapLayout, slot: number): Box {
  return { x: layout.x[slot]!, y: layout.y[slot]!, w: layout.w[slot]!, h: layout.h[slot]! };
}

export function folderCaption(layout: TreemapLayout, slot: number): string {
  const id = layout.id[slot]!;
  const name = layout.labels.get(id) ?? "";
  if (!needsCaption(name)) return name;
  const named = entityOfSlot(layout, slot);
  if (named && name && !layout.entities.has(id)) {
    // A numeric worktree slot can contain one named checkout. Keep both
    // real components so 1/ult and 2/ult remain different.
    const child = layout.chains.get(id)?.find((item) => layout.entities.has(item));
    const tail = child !== undefined ? layout.labels.get(child) : undefined;
    if (tail && !needsCaption(tail)) return safeText(`${name}/${tail}`);
  }
  if (named) return safeText(named.name);
  for (const member of [id, ...(layout.chains.get(id) ?? [])]) {
    const place = placeOf(layout, member);
    if (place && !place.untitled) return entityName(place);
  }
  return cutHash(name);
}

export function placeLabels(layout: TreemapLayout, measure: Measure, fonts: LabelFonts): LabelPlan {
  const { width: W, height: H } = layout;
  const A = W * H;
  const labels: MapLabel[] = [];
  if (!layout.count || !A) return { labels, hidden: 0 };
  const phone = W < PHONE_WIDTH;
  const F = labelFonts(fonts);
  const placed: Box[] = [];
  let hidden = 0;
  const hits = (b: Box) => placed.some((p) => overlap(b, p) > 0);
  const value = (slot: number) => layout.values.get(layout.id[slot]!);
  const nameOf = (slot: number) => layout.labels.get(layout.id[slot]!);
  const blocks: number[] = [];
  const lakes: number[] = [];
  const area = (s: number) => layout.w[s]! * layout.h[s]!;
  for (let i = 1; i < layout.count; i++) {
    if (layout.kind[i] !== Kind.File) continue;
    blocks.push(i);
    if (area(i) >= A * 0.0035 && nameOf(i)) lakes.push(i);
  }
  lakes.sort((a, b) => area(b) - area(a));

  // Reserve the file names first. A large file can fill almost its whole folder.
  const named = new Set<number>();
  for (const s of lakes) {
    const r = rectOf(layout, s);
    const name = nameOf(s)!;
    const big = area(s) >= A * 0.02;
    for (const font of big ? [F.lake, F.file] : [F.file]) {
      const lh = font === F.lake ? 18 : 15;
      let lines: string[] | null = null;
      if (measure(font, name) + 12 <= r.w && r.h >= lh + 8) lines = [name];
      else if (r.h >= lh * 2 + 10) {
        let bestW = Infinity;
        for (let i = 2; i < name.length - 2; i++) {
          if (!"_-. ".includes(name[i]!)) continue;
          const a = name.slice(0, i + 1);
          const c = name.slice(i + 1);
          const w = Math.max(measure(font, a), measure(font, c));
          if (w < bestW) {
            bestW = w;
            lines = [a, c];
          }
        }
        if (bestW + 12 > r.w) lines = null;
      }
      if (!lines) continue;
      const v = value(s);
      const figText = v === undefined ? null : formatFigure(v);
      const fig = figText && r.h >= lines.length * lh + 26 && measure(F.fig, figText) + 10 <= r.w ? figText : null;
      const th = lines.length * lh + (fig ? 14 : 0);
      const wmax = Math.max(fig ? measure(F.fig, fig) : 0, ...lines.map((t) => measure(font, t)));
      const cx = r.x + r.w / 2;
      const topY = r.y + r.h / 2 - th / 2;
      const box = { x: cx - wmax / 2 - 4, y: topY - 2, w: wmax + 8, h: th + 4 };
      if (hits(box)) {
        hidden++;
        break;
      }
      labels.push({ type: "file", slot: s, lines, font, lineHeight: lh, x: cx, top: topY, fig, figFont: F.fig, box });
      placed.push(box);
      named.add(s);
      break;
    }
  }
  const maxFigures = phone ? 5 : 10;
  const middle = blocks
    .filter((s) => layout.kind[s] === Kind.File && !named.has(s) && area(s) >= A * 0.0015 && value(s) !== undefined)
    .sort((a, b) => area(b) - area(a));
  let figures = 0;
  for (const s of middle) {
    if (figures >= maxFigures) break;
    const r = rectOf(layout, s);
    const text = formatFigure(value(s)!);
    const w = measure(F.sound, text);
    if (w + 8 > r.w || r.h < 17) continue;
    const box = { x: r.x + r.w / 2 - w / 2 - 3, y: r.y + r.h / 2 - 8, w: w + 6, h: 16 };
    if (hits(box)) {
      hidden++;
      continue;
    }
    labels.push({ type: "figure", slot: s, text, font: F.sound, x: r.x + r.w / 2, y: r.y + r.h / 2 + 4, box });
    placed.push(box);
    figures++;
  }

  placeFolderNames(layout, labels, measure, fonts);
  // A file that fills its folder can show a lone size identical to the
  // folder's. Keep the caption, including the figure, just once.
  const captions = new Map<number, string>();
  for (const l of labels) if ((l.type === "region" || l.type === "tab") && l.fig) captions.set(l.slot, l.fig);
  const visible = labels.filter((l) => {
    if (l.type !== "figure") return true;
    const parent = layout.parent[l.slot]!;
    return captions.get(parent) !== l.text || layout.firstChild[parent] !== l.slot || layout.nextSibling[l.slot] !== -1;
  });
  return { labels: visible, hidden: hidden + labels.length - visible.length };
}

const meets = (a: Box, b: Box, gap: number) =>
  a.x < b.x + b.w + gap && b.x < a.x + a.w + gap &&
  a.y < b.y + b.h + gap && b.y < a.y + a.h + gap;

function placeFolderNames(L: TreemapLayout, labels: MapLabel[], measure: Measure, fonts: LabelFonts): void {
  const total = L.width * L.height;
  const area = (i: number) => L.w[i]! * L.h[i]!;
  const font = (size: number) => `400 ${size}px ${fonts.serif}`;
  const figure = (size: number) => `400 ${size}px ${fonts.sans}`;
  const placed = new Set<number>();
  const free = (box: Box, d: number) => !labels.some((l) => meets(l.box, box, d));
  const folder = (slot: number) => L.kind[slot] === Kind.Dir && !placed.has(slot);
  const bytes = (slot: number) => L.values.get(L.id[slot]!);
  const lands = regions(L).roots;

  function centre(slot: number): void {
    if (!folder(slot) || area(slot) < total * 0.024) return;
    const name = folderCaption(L, slot);
    const v = bytes(slot);
    if (!name || v === undefined) return;
    const b = rectOf(L, slot);
    if (labels.some((l) => l.type === "file" && meets(b, l.box, 0) && area(l.slot) > area(slot) * 0.6)) return;
    const fig = formatFigure(v);
    const size = Math.min(31, Math.max(17, Math.round(Math.sqrt(area(slot)) / 17) + 10));
    for (let px = size; px >= 17; px -= 2) {
      const face = font(px);
      const figFont = figure(Math.max(12, Math.round(px * 0.6)));
      const tw = measure(face, name);
      const fw = measure(figFont, fig);
      const inline = tw + fw + px * 0.72 < b.w * 0.83;
      const w = Math.ceil(inline ? tw + fw + px * 0.72 : Math.max(tw, fw)) + 10;
      const h = Math.ceil(px * (inline ? 1.35 : 2.1));
      if (w > b.w - 10 || h > b.h * 0.55) continue;
      const y0 = b.y + (b.h - h) / 2;
      const candidates = [y0];
      for (const { box } of labels) {
        if (meets(box, b, 0)) candidates.push(box.y - h - 8, box.y + box.h + 8);
      }
      for (const top of candidates.sort((a, b) => Math.abs(a - y0) - Math.abs(b - y0))) {
        if (Math.abs(top - y0) > (b.h - h) * 0.32) continue;
        const box = { x: b.x + (b.w - w) / 2, y: top, w, h };
        if (!free(box, 7)) continue;
        const y = top + h / 2 + px * (inline ? 0.31 : -0.06);
        labels.push({
          type: "region", slot, text: name, font: face, size: px, x: box.x + w / 2, y, box,
          fig, figFont, figY: inline ? y : y + px * 0.84,
          nameOffset: inline ? 5 + (tw - w) / 2 : 0, figureOffset: inline ? (w - fw) / 2 - 5 : 0,
        });
        placed.add(slot);
        return;
      }
    }
  }

  // A file caption can yield the corner only if it still fits in its own file.
  function reserve(box: Box, slot: number): boolean {
    if (free(box, 2)) return true;
    if (area(slot) < total * 0.003) return false;
    const moves: (FileLabel | FigureLabel)[] = [];
    const y = box.y + box.h + 3;
    for (const l of labels) {
      if (!meets(l.box, box, 2)) continue;
      if (l.type !== "file" && l.type !== "figure") return false;
      if (y + l.box.h > L.y[l.slot]! + L.h[l.slot]! - 1) return false;
      if (labels.some((p) => p !== l && meets(p.box, { ...l.box, y }, 2))) return false;
      moves.push(l);
    }
    for (const l of moves) {
      if (l.type === "file") l.top += y - l.box.y;
      else l.y += y - l.box.y;
      l.box.y = y;
    }
    return true;
  }

  // Lay out parents first. A tag at the right or lower edge of a folder
  // must still come before the tag of a nested folder in reading order.
  const tabs = new Map<number, Box>();
  function ordered(slot: number, box: Box): boolean {
    for (let p = L.parent[slot]!; p > 0; p = L.parent[p]!) {
      const t = tabs.get(p);
      if (t && (t.y >= box.y + box.h || (t.y === box.y && t.x > box.x))) return false;
    }
    return true;
  }

  function tag(slot: number): void {
    if (!folder(slot)) return;
    const b = rectOf(L, slot);
    if ((L.level[slot]! > 1 && area(slot) < total * 0.002) || b.h < 35 || b.w < 39 || area(slot) < 1500) return;
    const text = folderCaption(L, slot);
    if (!text) return;
    const compact = b.w < 90;
    const pad = compact ? 3 : 5;
    const margins = 2 * pad + 2;
    const limit = b.w - margins - (compact ? 2 : 3);
    const min = compact ? 12 : 13;
    let face = font(15);
    for (let px = 14; px >= min && measure(face, text) > limit; px--) face = font(px);
    let lines = [text];
    let tw = measure(face, text);
    const split = text.lastIndexOf(" · ");
    const alias = split > 0 && needsCaption(L.labels.get(L.id[slot]!) ?? "");
    if (tw > limit && alias) {
      // The distinctive part of a rule name is the checkout after the dot.
      // Keep that part intact first. The index and Find retain the full name.
      const fit = (s: string) => middleElide(s, limit, (t) => measure(face, t));
      const key = fit(text.slice(split + 3));
      const category = text.slice(0, split);
      const short = category.split(" ").slice(0, -1).join(" ");
      const head = measure(face, category) > limit && short && measure(face, short) <= limit ? short : fit(category);
      lines = b.h >= 60 ? [head, key] : [key];
      tw = Math.max(...lines.map((s) => measure(face, s)));
    } else if (tw > limit && b.h >= 100 && area(slot) >= total * 0.01) {
      for (const { index } of text.matchAll(/[ _-]/g)) {
        const pair = [text.slice(0, index + 1).trimEnd(), text.slice(index + 1)];
        if (!pair[0] || !pair[1]) continue;
        const width = Math.max(...pair.map((s) => measure(face, s)));
        if (width < tw) { tw = width; lines = pair; }
      }
    }
    if (tw > limit) return;
    const v = bytes(slot);
    const size = v === undefined ? null : formatFigure(v);
    const figFont = figure(11);
    const fw = size ? measure(figFont, size) : 0;
    for (const fig of size && lines.length === 1 && tw + fw + margins + 7 <= b.w - 4 ? [size, null] : [null]) {
      const box = { x: b.x, y: b.y, w: tw + margins + (fig ? fw + 7 : 0), h: lines.length === 1 ? 18 : 32 };
      let edge: TabLabel["edge"] = "left";
      if (!ordered(slot, box) || !reserve(box, slot)) {
        if (area(slot) < total * 0.003) continue;
        edge = "right";
        box.x = b.x + b.w - box.w - 1;
        if (!ordered(slot, box) || !free(box, 2)) {
          edge = "low";
          box.x = b.x;
          box.y = b.y + b.h - box.h - 6;
          if (!ordered(slot, box) || !free(box, 2)) continue;
        }
      }
      tabs.set(slot, box);
      labels.push({ type: "tab", slot, level: L.level[slot]!, text, lines, font: face, fig, figFont, box, edge, pad });
      placed.add(slot);
      return;
    }
  }

  lands.forEach(centre);
  const candidates = new Set(lands.filter(folder));
  for (let i = 1; i < L.count; i++) if (area(i) >= total * 0.009 && entityOfSlot(L, i)) candidates.add(i);
  [...candidates].sort((a, b) => L.level[a]! - L.level[b]! || area(b) - area(a)).forEach(tag);
}
