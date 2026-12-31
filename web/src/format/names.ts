/** The mark that stands for a character that could hide or reorder a name. One quiet character, in every font, so a cut in the middle never splits it. */
export const DECEPTIVE_MARK = "\u00A4";

const emojiJoiner = /(?<=\p{Extended_Pictographic}\uFE0F?\p{Emoji_Modifier}?)\u200D(?=\p{Extended_Pictographic})/uy;

/** The same set as `deceptive_char` and `control_char` in `src/util/utf8.h`: such a character is shown as the mark. */
export function deceptiveCode(code: number, text = "", at = 0): boolean {
  if (code === 0x200d) {
    emojiJoiner.lastIndex = at;
    return !emojiJoiner.test(text);
  }
  if (code < 0x20 || (code >= 0x7f && code < 0xa0)) return true;
  switch (code) {
    case 0x00ad:
    case 0x034f:
    case 0x061c:
    case 0x115f:
    case 0x1160:
    case 0x180e:
    case 0x2044:
    case 0x2215:
    case 0x2571:
    case 0x29f8:
    case 0x3164:
    case 0xfeff:
    case 0xff0f:
    case 0xffa0:
      return true;
  }
  return (
    (code >= 0x200b && code <= 0x200f) ||
    (code >= 0x2028 && code <= 0x202e) ||
    (code >= 0x2060 && code <= 0x206f) ||
    (code >= 0xfff9 && code <= 0xfffb) ||
    (code >= 0xe0000 && code <= 0xe007f)
  );
}

/**
 * The display form of a name or a path part: each deceptive character (bidi controls, zero-width
 * characters, control characters, slash look-alikes) becomes the mark, so the text can neither
 * reorder nor hide anything. Joined emoji and letters of right-to-left scripts stay. Not for the true bytes:
 * "Copy path" and every request to the server keep the name as it is.
 */
export function safeText(text: string): string {
  let out = "";
  let start = 0;
  for (let at = 0; at < text.length; ) {
    const code = text.codePointAt(at)!;
    const next = at + (code > 0xffff ? 2 : 1);
    if (deceptiveCode(code, text, at)) {
      out += text.slice(start, at) + DECEPTIVE_MARK;
      start = next;
    }
    at = next;
  }
  return start === 0 ? text : out + text.slice(start);
}

/** The name of a folder or file as the page shows it: the scan root's name is its whole path, so it keeps the last part ("/" stays "/"). */
export function displayName(name: string, isRoot: boolean): string {
  if (!isRoot || /^[a-z]:\/$/i.test(name)) return safeText(name);
  return safeText(name.split("/").filter(Boolean).at(-1) ?? name);
}

export function nodeName(node: { name: string; ancestors: readonly unknown[] }): string {
  return displayName(node.name, node.ancestors.length === 0);
}

/** The text cut in the middle to a width: "node_mo…dules"; at least one character on each side. */
export function middleElide(text: string, maxW: number, width: (s: string) => number): string {
  if (width(text) <= maxW) return text;
  const chars = graphemes(text);
  const cut = (k: number) => chars.slice(0, Math.ceil(k / 2)).join("") + "…" + chars.slice(chars.length - Math.floor(k / 2)).join("");
  let lo = 2;
  let hi = chars.length - 1;
  if (width(cut(lo)) > maxW) return cut(lo);
  while (lo < hi) {
    const mid = Math.ceil((lo + hi) / 2);
    if (width(cut(mid)) <= maxW) lo = mid;
    else hi = mid - 1;
  }
  return cut(lo);
}

/**
 * A name that is a hash or an id, with at most a short extension: 16 or more hex digits (dashes
 * allowed), or a base64-like run of 16 or more, with no dash, where digits and letters alternate three times or more.
 */
export function isHashName(name: string): boolean {
  const hex = /^([0-9a-f-]{16,})(\.[A-Za-z0-9]{1,8})?$/i.exec(name);
  if (hex !== null && hex[1]!.replace(/-/g, "").length >= 16) return true;
  const run = /^([A-Za-z0-9_+=]{16,})(\.[A-Za-z0-9]{1,8})?$/.exec(name)?.[1];
  return run !== undefined && (run.match(/[0-9]+/g)?.length ?? 0) >= 3 && (run.match(/[A-Za-z]+/g)?.length ?? 0) >= 3;
}

/** The extension of a file name, with its dot: ".java"; none for a name that starts with its only dot. */
function extensionOf(name: string): string {
  const m = /(\.[\p{L}\p{N}]{1,8})$/u.exec(name);
  return m && m.index > 0 ? m[1]! : "";
}

/** A hash-like name cut in the middle, eight characters kept on each side and the extension: "ab830356…0945507c"; other names as they are. */
export function cutHash(name: string): string {
  if (name.endsWith("/") && name.length > 1) return `${cutHash(name.slice(0, -1))}/`;
  if (!isHashName(name)) return name;
  const ext = extensionOf(name);
  const stem = ext && !/^\.[0-9a-f]*$/i.test(ext) ? name.slice(0, -ext.length) : name;
  const tail = stem === name ? "" : ext;
  return stem.length <= 17 ? name : `${stem.slice(0, 8)}…${stem.slice(-8)}${tail}`;
}

const segmenter = typeof Intl !== "undefined" && "Segmenter" in Intl ? new Intl.Segmenter(undefined, { granularity: "grapheme" }) : null;

/** The characters of a text as the reader sees them: an emoji with its joiners or a letter with its marks is one. */
export function graphemes(text: string): string[] {
  return segmenter ? Array.from(segmenter.segment(text), (s) => s.segment) : Array.from(text);
}

/** The least that a middle cut keeps: eight characters at the start, "…", eight at the end. */
export const CUT_MIN = 17;

/**
 * A name cut in the middle to `keep` characters: the start, "…" and the end, at least eight
 * characters on each side, the end with the extension. Counts graphemes, so no emoji or accent is split.
 */
export function cutMiddle(text: string, keep: number): string {
  const chars = graphemes(text);
  if (chars.length <= Math.max(keep, CUT_MIN)) return text;
  const tail = Math.min(Math.max(8, graphemes(extensionOf(text)).length + 3), chars.length - 9);
  const head = Math.max(8, Math.max(keep, CUT_MIN) - 1 - tail);
  return `${chars.slice(0, head).join("").trimEnd()}…${chars.slice(chars.length - tail).join("").trimStart()}`;
}

/** A name cut in the middle to a width (see cutMiddle); never shorter than CUT_MIN characters. */
export function cutToWidth(text: string, maxW: number, width: (s: string) => number): string {
  if (width(text) <= maxW) return text;
  let lo = CUT_MIN;
  let hi = graphemes(text).length - 1;
  if (hi < lo) return text;
  while (lo < hi) {
    const mid = Math.ceil((lo + hi) / 2);
    if (width(cutMiddle(text, mid)) <= maxW) lo = mid;
    else hi = mid - 1;
  }
  return cutMiddle(text, lo);
}

/** A fixed column cannot make room like the path line can. Shorten both
 * ends as needed, keeping the extension intact whenever it fits. */
export function fitName(text: string, fits: (s: string) => boolean): string {
  if (fits(text)) return text;
  if (!fits("…")) return "";
  const chars = graphemes(text);
  const ext = graphemes(extensionOf(text)).length;
  const preferredTail = Math.max(8, ext + 3);
  const cut = (keep: number) => {
    // Share space between the two ends until the preferred suffix fits.
    const half = Math.floor(keep / 2);
    const tail = Math.min(keep, Math.max(ext, Math.min(half, preferredTail)));
    return `${chars.slice(0, keep - tail).join("").trimEnd()}…${chars.slice(chars.length - tail).join("").trimStart()}`;
  };
  let lo = 0;
  let hi = chars.length - 1;
  while (lo < hi) {
    const mid = Math.ceil((lo + hi) / 2);
    if (fits(cut(mid))) lo = mid;
    else hi = mid - 1;
  }
  return cut(lo);
}
