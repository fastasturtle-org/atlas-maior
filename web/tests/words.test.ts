import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { literals, sources } from "./literals.ts";

/**
 * The words of the page: retired words never come back in a text that a
 * person can read. The texts are the string literals of `src/**` (both forms
 * of each `plural(n, "one", "many")` too) and the text, aria-label and title
 * of `index.html`. Class names, ids and other code tokens are left out.
 */

/** A retired word or phrase as a whole word, and the word to use. */
const RETIRED: readonly [RegExp, string][] = [
  [/\bplaces?\b/i, "item"],
  [/\b(entry|entries)\b/i, "item"],
  [/\bnodes?\b/i, "item"],
  [/\bmembers?\b/i, "item"],
  [/\bthe set\b|\bdelete set\b/i, "To delete, the marks"],
  [/\bkept\b/i, "excluded"],
  [/\bby hand\b/i, "marked by you"],
  [/\bveil(ed)?\b/i, "faded"],
  [/\bcostly\b/i, "describe the contents"],
  [/\bcaution\b/i, "describe the contents"],
  [/\bnot entered\b/i, "not scanned"],
  [/\bscan root\b|\bthe root\b/i, "scanned folder"],
  [/\bthe tree\b/i, "the last scan"],
  [/\bsheets?\b/i, "Disk, To delete"],
  [/\bindex\b/i, "In this folder"],
  [/\bkeys?\b/i, "legend (a keyboard key is in ALLOWED)"],
];

/** Texts that keep a retired word on purpose: "file: text". A keyboard key goes here. */
const ALLOWED: ReadonlySet<string> = new Set<string>([
  // Place is the name of the approved colour mode.
  "src/views/commands.ts: Colour the map by place",
  "src/views/legend.ts: Colour the map by place (A)",
  "src/views/legend.ts: Place",
  // The key of an SSH host, and a key that logs in: the words of ssh (spec ssh-source, "Remote problem texts").
  "src/model/hosts.ts: Unknown host key",
  "src/model/hosts.ts: … asked for a password. It must accept a key or an agent without a prompt.",
  "src/model/hosts.ts: The key of … is not known. Connect once in a terminal: ssh …",
]);

/** A list of class names or CSS selectors, not words: "key-row is-static", ".a, .b". */
const codeLike = (t: string) => t.trim().split(/[\s,]+/).every((w) => /^[.#]?[a-z0-9]+(?:[-_][a-z0-9]+)*$/.test(w)) && /[-_.#]/.test(t);

/** A text that a person reads: words with a space, or a word with a capital, and not code. */
const readable = (t: string) => /[A-Za-z]/.test(t) && (/\s/.test(t.trim()) || /^[A-Z][a-z]/.test(t.trim())) && !codeLike(t);

function pageTexts(): { file: string; text: string }[] {
  const out: { file: string; text: string }[] = [];
  for (const file of sources()) {
    const code = readFileSync(file, "utf8");
    for (const text of literals(code)) if (readable(text)) out.push({ file, text });
    for (const m of code.matchAll(/\bplural\([^,()]+,\s*"([^"]*)",\s*"([^"]*)"\)/g)) out.push({ file, text: m[1]! }, { file, text: m[2]! });
  }
  const html = readFileSync("index.html", "utf8").replace(/<script[\s\S]*?<\/script>/g, "");
  for (const m of html.matchAll(/\b(?:aria-label|title)="([^"]*)"/g)) out.push({ file: "index.html", text: m[1]! });
  for (const m of html.matchAll(/>([^<>]*[A-Za-z][^<>]*)</g)) out.push({ file: "index.html", text: m[1]!.trim() });
  return out;
}

const TEXTS = pageTexts();

describe("the words of the page", () => {
  it("reads the texts of the page and of index.html", () => {
    const has = (file: string, text: string) => TEXTS.some((t) => t.file === file && t.text === text);
    expect(has("index.html", "In this folder")).toBe(true);
    expect(has("index.html", "Side panel")).toBe(true);
    expect(TEXTS.some((t) => t.text === "item" && t.file.endsWith("matches.ts"))).toBe(true);
    for (const word of ["usually safe", "slow to restore", "check first", "info only", "mark all safe", "can be freed", "do not suggest"]) {
      expect(TEXTS.filter((t) => t.text.toLowerCase().includes(word)), word).toEqual([]);
    }
    expect(TEXTS.length).toBeGreaterThan(500);
  });

  it("leaves out class names and selectors, not words", () => {
    expect(codeLike("key-row is-static")).toBe(true);
    expect(codeLike(".key-mode, .names-toggle")).toBe(true);
    expect(codeLike("Show the whole legend")).toBe(false);
    expect(codeLike("not scanned")).toBe(false);
  });

  for (const [word, use] of RETIRED) {
    it(`never says ${word.source.replaceAll("\\b", "")} (use: ${use})`, () => {
      expect(TEXTS.filter((t) => word.test(t.text) && !ALLOWED.has(`${t.file}: ${t.text}`))).toEqual([]);
    });
  }
});
