// Time limits of the browser checks: a promise with a deadline and the --timeout option.

export const DEFAULT_CHECK_SECONDS = 300;
export const CALL_MS = 30000;

export class DeadlineError extends Error {
  name = "DeadlineError";
}

/** The promise, or a DeadlineError (with the text of describe()) when it does not settle in `ms`. */
export function withDeadline(promise, ms, describe) {
  let timer;
  const expired = new Promise((_, reject) => {
    timer = setTimeout(() => reject(new DeadlineError(typeof describe === "function" ? describe() : String(describe))), ms);
  });
  return Promise.race([promise, expired]).finally(() => clearTimeout(timer));
}

/** The seconds of a --timeout value; the default when there is none; an Error for a bad value. */
export function parseTimeout(value, fallback = DEFAULT_CHECK_SECONDS) {
  if (value === undefined) return fallback;
  const seconds = typeof value === "string" && /^\d+(\.\d+)?$/.test(value) ? Number(value) : NaN;
  if (!(seconds > 0)) throw new Error(`--timeout needs a number of seconds above 0, got ${JSON.stringify(value)}`);
  return seconds;
}
