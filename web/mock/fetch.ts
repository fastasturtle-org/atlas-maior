import type { MockServer } from "./server.ts";

/** A fetch function that answers from a MockServer, for tests. */
export function mockFetch(server: MockServer): (input: string, init?: RequestInit) => Promise<Response> {
  return async (input, init = {}) => {
    if (init.signal?.aborted) throw new DOMException("aborted", "AbortError");
    const headers: Record<string, string> = {};
    // Header names are not case sensitive; the DOM of some test environments keeps the case they were given.
    new Headers(init.headers).forEach((value, key) => (headers[key.toLowerCase()] = value));
    const result = server.handle({ method: init.method ?? "GET", url: input, headers });
    await Promise.resolve();
    if (result.status === 0) throw new TypeError("Failed to fetch");
    if (init.signal?.aborted) throw new DOMException("aborted", "AbortError");
    const body = result.body === undefined ? null : JSON.stringify(result.body);
    return new Response(body, { status: result.status, headers: { "content-type": "application/json" } });
  };
}
