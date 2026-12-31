export class ApiError extends Error {
  constructor(
    readonly status: number,
    readonly code: string,
    message: string,
  ) {
    super(message || `${code} (HTTP ${status})`);
    this.name = "ApiError";
  }
}

/** Only a reply to the removal POST itself proves the new helper refused it. */
export class MapReplacedError extends ApiError {
  constructor(readonly removalRefused = false) {
    super(409, "map_replaced", "The map session changed.");
  }
}

/** 409: the request named a scan that is no longer the current ready scan. */
export class StaleScanError extends ApiError {
  constructor(readonly currentScanId: number | null) {
    super(409, "stale_scan", "A newer scan replaced the last scan.");
    this.name = "StaleScanError";
  }
}

/** 503: the server has no ready tree yet. */
export class NotReadyError extends ApiError {
  constructor(message: string) {
    super(503, "not_ready", message || "The first scan is not done yet.");
    this.name = "NotReadyError";
  }
}

/** 403 "forbidden": the token is wrong, for example after a restart of the server. A 403 "delete_off" is not this. */
export function isForbidden(error: unknown): boolean {
  return error instanceof ApiError && error.status === 403 && (error.code === "forbidden" || error.code === "http_403");
}

export function isNotFound(error: unknown): boolean {
  return error instanceof ApiError && error.status === 404;
}

/** The text of an error for the owner: no raw browser text ("Failed to fetch") for a call that did not reach the server. */
export function errorText(e: unknown): string {
  if (e instanceof TypeError && /fetch|network|load failed/i.test(e.message)) return "No connection to the server.";
  return e instanceof Error ? e.message : String(e);
}

export function isAbort(error: unknown): boolean {
  return error instanceof DOMException && error.name === "AbortError";
}
