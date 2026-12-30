/** Dates of files and folders. Times are whole seconds since the Unix epoch; 0 stands for 1970 or before. */

const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"] as const;

const DAY_MS = 86_400_000;

/** A time before 1970 is 0 in the scan; the true date is not known. */
export const BEFORE_EPOCH = "1970 or before";

/** The absolute date in the local time zone, e.g. "3 Dec 2026". */
export function formatDate(unixSeconds: number): string {
  if (unixSeconds <= 0) return BEFORE_EPOCH;
  const d = new Date(unixSeconds * 1000);
  return `${d.getDate()} ${MONTHS[d.getMonth()]} ${d.getFullYear()}`;
}

/** Whole local calendar days from `from` to `to`; the time of day does not count. */
function calendarDays(from: Date, to: Date): number {
  const a = Date.UTC(from.getFullYear(), from.getMonth(), from.getDate());
  const b = Date.UTC(to.getFullYear(), to.getMonth(), to.getDate());
  return Math.round((b - a) / DAY_MS);
}

/** Whole local calendar months from `from` to `to`. */
function calendarMonths(from: Date, to: Date): number {
  const months = (to.getFullYear() - from.getFullYear()) * 12 + to.getMonth() - from.getMonth();
  return to.getDate() < from.getDate() ? months - 1 : months;
}

function count(n: number, unit: string): string {
  return `${n} ${unit}${n === 1 ? "" : "s"} ago`;
}

/**
 * The age in the largest sensible unit: "today", "yesterday", "5 days ago",
 * "3 weeks ago", "8 months ago", "2 years ago". Null when there is no age:
 * the time is unknown (0) or lies in the future.
 */
export function formatAge(unixSeconds: number, now: number = Date.now()): string | null {
  if (unixSeconds <= 0 || unixSeconds * 1000 > now) return null;
  const date = new Date(unixSeconds * 1000);
  const days = calendarDays(date, new Date(now));
  if (days <= 0) return "today";
  if (days === 1) return "yesterday";
  if (days < 14) return count(days, "day");
  if (days < 56) return count(Math.floor(days / 7), "week");
  const months = Math.max(1, calendarMonths(date, new Date(now)));
  return months < 12 ? count(months, "month") : count(Math.floor(months / 12), "year");
}

/** The date with its age: "3 Dec 2026 · 7 days ago"; a future date or an unknown one has the date only. */
export function formatDateAge(unixSeconds: number, now: number = Date.now()): string {
  const age = formatAge(unixSeconds, now);
  return age === null ? formatDate(unixSeconds) : `${formatDate(unixSeconds)} · ${age}`;
}
