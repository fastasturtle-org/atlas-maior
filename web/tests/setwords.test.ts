import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import type { MemberProgress, SetDeleteProgress } from "../src/api/set.ts";
import type { DeleteProgress } from "../src/api/types.ts";
import type { Deletion, SetDeletion } from "../src/state/app-state.ts";
import { deleteLine } from "../src/views/placemodel.ts";
import { reviewPhase } from "../src/views/setmodel.ts";
import { literals, sources } from "./literals.ts";

/** A text that a person reads: words with a space, or a word with a capital. */
const readable = (t: string) => /[A-Za-z]/.test(t) && (/\s/.test(t.trim()) || /^[A-Z][a-z]/.test(t.trim()));

const TEXTS = sources().flatMap((file) => literals(readFileSync(file, "utf8")).filter(readable).map((text) => ({ file, text })));

describe("the words of the set and of the delete", () => {
  it("reads the texts of every part of the set and the delete", () => {
    const has = (text: string) => TEXTS.some((t) => t.text === text);
    for (const text of [
      "Deleting ",
      "Deleting …",
      "Cancelled. Nothing was deleted.",
      "Show folder",
      "Include folder",
      "Undo",
      "Nothing to undo.",
      "Delete is off. Start the server with --allow-delete to mark and delete.",
      "Marked to delete",
      "marked to delete with its folder",
      "Unmark all",
      "Marked … (…) to delete…",
      "Unmarked ……",
      "Excluded … (…)",
      "… is marked to delete again",
    ]) {
      expect(has(text), text).toBe(true);
    }
  });

  it("says excluded for an item left out of the set, in no text of the page says kept", () => {
    expect(TEXTS.filter((t) => /\b(kept|keeps?|keeping|unkeep)\b/i.test(t.text))).toEqual([]);
  });

  it("says no delete set, set folder or the set in any text of the page", () => {
    expect(TEXTS.filter((t) => /delete set|\bthe set\b|\bin set\b|set folder/i.test(t.text))).toEqual([]);
  });

  it("says Unmark for taking a place off the list, and never Remove", () => {
    expect(TEXTS.filter((t) => /\bunmark/i.test(t.text)).length).toBeGreaterThan(3);
    expect(TEXTS.filter((t) => /\bremov/i.test(t.text))).toEqual([]);
  });

  it("says the text of delete off in one form", () => {
    expect(TEXTS.filter((t) => /Delete is off/.test(t.text)).map((t) => t.text)).toEqual(["Delete is off. Start the server with --allow-delete to mark and delete."]);
  });

  it("never says delete for taking a place out of the set", () => {
    expect(TEXTS.filter((t) => /\bdelet(e|ed|es|ing)\b[^.]*\bfrom the (delete )?set\b/i.test(t.text))).toEqual([]);
  });

  it("says Deleting on the plate, in the status line and in every phase of a delete; nothing of the disk says remove", () => {
    const plate = readFileSync("src/render/canvas2d.ts", "utf8");
    expect(plate).toContain("`Deleting ${plate.name}`");
    const files = (n: number, bytes: number) => ({ files: n, bytes });
    const one = (state: DeleteProgress["state"]): DeleteProgress =>
      ({ state, scanId: 1, nodeId: 2, path: "/r/x", total: files(3, 300), removed: files(1, 100), errors: 2, messages: ["x: denied"], problem: null, result: null, rescan: true, elapsedMs: 1 }) as unknown as DeleteProgress;
    const single = (["asking", "confirming", "removing", "done", "cancelled", "failed", "refused"] as Deletion["phase"][]).map(
      (phase) => deleteLine({ phase, name: "x", path: "/r/x", progress: one(phase === "removing" || phase === "done" ? phase : "failed"), message: null }),
    );
    const member = (state: MemberProgress["state"]): MemberProgress => ({ path: `/r/place-${state.length}`, state, reason: state === "skipped" ? "changed since the scan" : null, estimate: files(2, 200), removed: files(1, 100), errors: state === "failed" ? 2 : 0, messages: [] });
    const all = (state: SetDeleteProgress["state"]): SetDeleteProgress => ({
      state,
      scanId: 1,
      total: { places: 4, files: 8, bytes: 800 },
      removed: files(3, 300),
      current: 0,
      members: (["removed", "skipped", "failed", "not_reached"] as const).map(member),
      errors: 2,
      problem: "it stopped",
      result: null,
      rescan: true,
      elapsedMs: 1,
    });
    const set = (["asking", "confirming", "removing", "done", "cancelled", "failed", "refused"] as SetDeletion["phase"][]).map((phase) =>
      reviewPhase({ phase, progress: phase === "refused" ? null : all(phase === "removing" ? "removing" : "done"), message: "the server said no" }, "/r"),
    );
    const texts = [
      ...single.flatMap((l) => [`${l.before}${l.name ?? ""}${l.after}`, ...l.details.filter((d) => d !== "x: denied")]),
      ...set.flatMap((p) => [p.text, ...p.lines.map((l) => l.text)]),
    ];
    expect(texts.filter((t) => /remov/i.test(t))).toEqual([]);
    expect(texts.some((t) => /^Deleting item \d of 4: /.test(t))).toBe(true);
    expect(texts.filter((t) => /\bplaces?\b(?!-)|the delete\b|\bthe set\b|\bkept\b/i.test(t))).toEqual([]);
    expect(texts).toContain("Deleting x: 1 of 3 files, 100 B of 300 B");
  });
});
