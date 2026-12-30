import { isAbort } from "../api/errors.ts";
import type { SearchItem, SearchPage } from "../api/search.ts";

export const SEARCH_LIMIT = 50;
export const MIN_SEARCH_CHARS = 2;

export interface SearchTiming {
  /** Quiet time after the last key before the request. */
  debounceMs: number;
  /** "Searching…" shows only when an answer takes longer than this. */
  slowMs: number;
}

export const SEARCH_TIMING: SearchTiming = { debounceMs: 120, slowMs: 200 };

/**
 * off: fewer than 2 characters; waiting: a request is due or under way, the
 * rows of the last answer stay; slow: the answer takes long; done: the rows
 * are the answer to `query`; failed: the request failed.
 */
export interface SearchView {
  phase: "off" | "waiting" | "slow" | "done" | "failed";
  query: string;
  scanId: number | null;
  items: SearchItem[];
  total: number;
}

export const SEARCH_OFF: SearchView = { phase: "off", query: "", scanId: null, items: [], total: 0 };

export type SearchFetch = (query: string, signal: AbortSignal) => Promise<SearchPage>;

/** "  a  b " gives "a b"; the query is sent as typed, the server splits it the same way. */
export function normalQuery(text: string): string {
  return text.split(" ").filter(Boolean).join(" ");
}

/**
 * The letters of a query as the server counts them: composed (NFC), and a
 * combining mark is no letter, so "e" and a mark after it count one.
 */
export function countLetters(query: string): number {
  let count = 0;
  for (const char of query.normalize("NFC")) if (!/^\p{M}$/u.test(char)) count++;
  return count;
}

/**
 * The search as the owner types: one request after a pause in typing, the
 * request before it aborted, and only the answer to the newest request shown.
 */
export class SearchSession {
  private view: SearchView = SEARCH_OFF;
  private wanted = "";
  private seq = 0;
  private debounce: ReturnType<typeof setTimeout> | undefined;
  private slow: ReturnType<typeof setTimeout> | undefined;
  private abort: AbortController | null = null;

  constructor(
    private readonly fetch: SearchFetch,
    private readonly onChange: (view: SearchView) => void,
    private readonly onError: (error: unknown) => void = () => {},
    private readonly timing: SearchTiming = SEARCH_TIMING,
  ) {}

  get current(): SearchView {
    return this.view;
  }

  setQuery(text: string): void {
    const query = normalQuery(text);
    if (query === this.wanted) return;
    this.wanted = query;
    this.cancel();
    if (countLetters(query) < MIN_SEARCH_CHARS) {
      this.set(SEARCH_OFF);
      return;
    }
    if (this.view.phase !== "slow") this.set({ ...this.view, phase: "waiting" });
    this.debounce = setTimeout(() => void this.send(query), this.timing.debounceMs);
  }

  /** Stops timers and the request; the view goes off. */
  reset(): void {
    this.wanted = "";
    this.cancel();
    this.set(SEARCH_OFF);
  }

  private async send(query: string): Promise<void> {
    const seq = ++this.seq;
    const abort = new AbortController();
    this.abort = abort;
    this.slow = setTimeout(() => {
      if (seq === this.seq) this.set({ ...SEARCH_OFF, phase: "slow", query });
    }, this.timing.slowMs);
    try {
      const page = await this.fetch(query, abort.signal);
      if (seq !== this.seq) return;
      clearTimeout(this.slow);
      this.abort = null;
      this.set({ phase: "done", query, scanId: page.scanId, items: page.items, total: page.total });
    } catch (e) {
      if (seq !== this.seq || isAbort(e)) return;
      clearTimeout(this.slow);
      this.abort = null;
      this.set({ ...SEARCH_OFF, phase: "failed", query });
      this.onError(e);
    }
  }

  private cancel(): void {
    clearTimeout(this.debounce);
    clearTimeout(this.slow);
    ++this.seq;
    this.abort?.abort();
    this.abort = null;
  }

  private set(view: SearchView): void {
    if (view === this.view) return;
    this.view = view;
    this.onChange(view);
  }
}
