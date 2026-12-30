/** A path of an icon; the signs of the theme switch set their own stroke width or fill. */
type Stroke = string | { readonly d: string; readonly width?: number; readonly fill?: boolean };

/**
 * The sun and the moon of the theme switch, drawn as almanac signs: a ring with
 * eight rays and a solid crescent. Their centre is (7.5, 7.5), so the upright
 * rays fall on whole pixels at 1x and 2x; the ray strokes are 1 px.
 */
const SUN: readonly Stroke[] = [
  { d: "M4.75 7.5a2.75 2.75 0 1 0 5.5 0a2.75 2.75 0 1 0-5.5 0z", width: 1 },
  { d: "M12.1 7.5h1.8M10.75 10.75l1.28 1.28M7.5 12.1v1.8M4.25 10.75l-1.28 1.28M2.9 7.5H1.1M4.25 4.25 2.97 2.97M7.5 2.9V1.1M10.75 4.25l1.28-1.28", width: 1 },
];
const MOON: readonly Stroke[] = [{ d: "M7.24 2.26A5.25 5.25 0 1 0 12.42 9.34A4.4 4.4 0 0 1 7.24 2.26z", fill: true }];

/**
 * The icon set: 16 x 16, drawn with one 1.5 px stroke in the current text
 * colour, round ends and joins; box corners have a 2 px radius, the small
 * corners of folders and pages 1 px.
 */
const PATHS = {
  home: ["M1.5 7.5 8 2l6.5 5.5", "M3.5 6v7.5h3v-4h3v4h3V6"],
  drive: ["M1.5 9.5 4 3.8q.2-.3.7-.3h6.6q.5 0 .7.3l2.5 5.7", "M2.5 8.5h11a1 1 0 0 1 1 1v2a1 1 0 0 1-1 1h-11a1 1 0 0 1-1-1v-2a1 1 0 0 1 1-1z", "M11.5 10.5h.01"],
  up: ["M8 13V3.5", "M3.5 8 8 3.5 12.5 8"],
  down: ["M8 3v9.5", "M3.5 8 8 12.5 12.5 8"],
  back: ["M13 8H3.5", "M8 3.5 3.5 8 8 12.5"],
  chevron: ["M6.5 4 10.5 8l-4 4"],
  more: ["M3.5 8h.01", "M8 8h.01", "M12.5 8h.01"],
  rescan: ["M13 8a5 5 0 1 1-1.6-3.7", "M13 2.5v3h-3"],
  stop: ["M5.5 4.5h5a1 1 0 0 1 1 1v5a1 1 0 0 1-1 1h-5a1 1 0 0 1-1-1v-5a1 1 0 0 1 1-1z"],
  reveal: ["M2.5 12.5v-8a1 1 0 0 1 1-1h3l1.5 1.5h4.5a1 1 0 0 1 1 1V7", "M2.5 12.5h5", "M10 13.5l3.5-3.5", "M10.5 10h3v3"],
  copy: ["M5.5 5.5h6a2 2 0 0 1 2 2v4a2 2 0 0 1-2 2h-4a2 2 0 0 1-2-2z", "M10.5 3.5V3a.5.5 0 0 0-.5-.5H4.5a2 2 0 0 0-2 2V10a.5.5 0 0 0 .5.5h.5"],
  panel: ["M4.5 2.5h7a2 2 0 0 1 2 2v7a2 2 0 0 1-2 2h-7a2 2 0 0 1-2-2v-7a2 2 0 0 1 2-2z", "M9.5 2.5v11"],
  search: ["M7 12a5 5 0 1 0 0-10 5 5 0 0 0 0 10z", "M10.5 10.5 13.5 13.5"],
  close: ["M4 4l8 8", "M12 4l-8 8"],
  file: ["M4.5 2.5h4.5l3 3v7a1 1 0 0 1-1 1h-6.5a1 1 0 0 1-1-1v-9a1 1 0 0 1 1-1z", "M9 2.5v3h3"],
  open: ["M2.5 12.5v-8a1 1 0 0 1 1-1h3l1.5 1.5h4.5a1 1 0 0 1 1 1v6.5a1 1 0 0 1-1 1h-9a1 1 0 0 1-1-1z"],
  host: ["M3.5 3h9a1 1 0 0 1 1 1v6a1 1 0 0 1-1 1h-9a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1z", "M5.5 13.5h5", "M8 11v2.5"],
  map: ["M3.5 2.5h9a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1h-9a1 1 0 0 1-1-1v-9a1 1 0 0 1 1-1z", "M2.5 6.5h11", "M7 6.5v7"],
  labels: ["M2.5 11.5l3-7 3 7", "M3.6 9h3.8", "M13.5 11.5V8.8a1.8 1.8 0 0 0-3.4-.8", "M13.5 10.2c-.6-.5-3.6-.7-3.6.6 0 1.4 2.6 1.1 3.6-.6"],
  /** Mark to delete: the square of a place with the hatch of the map, as the sign of a marked place. */
  set: ["M3.5 2.5h9a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1h-9a1 1 0 0 1-1-1v-9a1 1 0 0 1 1-1z", "M2.5 7.5l5-5", "M3 13.5 13.5 3", "M8.5 13.5l5-5"],
  /** Delete now: a bare cross, as thin as the frame of the mark square. */
  delete: [{ d: "M4 4l8 8M12 4l-8 8", width: 1 }],
  /** Not possible: a small lock, as thin as the cross. */
  lock: [{ d: "M5 7.5h6a1 1 0 0 1 1 1v4a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1v-4a1 1 0 0 1 1-1zM6 7.5V5.5a2 2 0 0 1 4 0v2", width: 1 }],
  sun: SUN,
  moon: MOON,
} satisfies Record<string, readonly Stroke[]>;

export type IconName = keyof typeof PATHS;

const NS = "http://www.w3.org/2000/svg";

export function icon(name: IconName, doc: Document = document): SVGSVGElement {
  const svg = doc.createElementNS(NS, "svg");
  svg.setAttribute("viewBox", "0 0 16 16");
  svg.setAttribute("width", "16");
  svg.setAttribute("height", "16");
  svg.setAttribute("aria-hidden", "true");
  svg.setAttribute("focusable", "false");
  svg.setAttribute("class", "icon");
  for (const stroke of PATHS[name] as readonly Stroke[]) {
    const path = doc.createElementNS(NS, "path");
    if (typeof stroke === "string") {
      path.setAttribute("d", stroke);
    } else {
      path.setAttribute("d", stroke.d);
      if (stroke.width !== undefined) path.setAttribute("stroke-width", String(stroke.width));
      if (stroke.fill) path.setAttribute("style", "fill: currentColor; stroke: none");
    }
    svg.append(path);
  }
  return svg;
}

export function isIconName(name: string): name is IconName {
  return Object.hasOwn(PATHS, name);
}

/** Puts the icon named in `data-icon` into each marked element of the page. */
export function fillIcons(root: ParentNode): void {
  for (const node of root.querySelectorAll<HTMLElement>("[data-icon]")) {
    const name = node.dataset.icon ?? "";
    if (isIconName(name)) node.replaceChildren(icon(name));
  }
}
