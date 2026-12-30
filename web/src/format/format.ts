const UNITS = ["KB", "MB", "GB", "TB", "PB", "EB"] as const;

const countFormat = new Intl.NumberFormat("en-US");

/** Size in decimal units, as Finder shows it: 1 KB = 1000 bytes. */
export function formatSize(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes < 0) return "–";
  if (bytes === 0) return "Zero bytes";
  if (bytes === 1) return "1 byte";
  if (bytes < 1000) return `${Math.round(bytes)} bytes`;
  let value = bytes / 1000;
  let unit = 0;
  while (unit < UNITS.length - 1 && roundForUnit(value) >= 1000) {
    value /= 1000;
    unit++;
  }
  return `${trimZero(roundForUnit(value))} ${UNITS[unit]}`;
}

function roundForUnit(value: number): number {
  return value >= 100 ? Math.round(value) : Math.round(value * 10) / 10;
}

function trimZero(value: number): string {
  return Number.isInteger(value) ? String(value) : value.toFixed(1);
}

export function formatCount(n: number): string {
  return countFormat.format(n);
}

export function plural(n: number, one: string, many: string): string {
  return `${formatCount(n)} ${n === 1 ? one : many}`;
}

/** Elapsed time as m:ss or h:mm:ss. */
export function formatDuration(ms: number): string {
  const total = Math.max(0, Math.floor(ms / 1000));
  const s = total % 60;
  const m = Math.floor(total / 60) % 60;
  const h = Math.floor(total / 3600);
  const ss = String(s).padStart(2, "0");
  return h > 0 ? `${h}:${String(m).padStart(2, "0")}:${ss}` : `${m}:${ss}`;
}

/** How long a scan took: as a clock, but "under 1 s" for less than a second. */
export function formatTook(ms: number): string {
  return ms < 1000 ? "under 1 s" : formatDuration(ms);
}

/** Share of a whole, e.g. "42%", "3.5%", "<0.1%". */
export function formatShare(part: number, whole: number): string {
  if (whole <= 0 || part <= 0) return "0%";
  const pct = (part / whole) * 100;
  if (pct < 0.1) return "<0.1%";
  if (pct >= 10) return `${Math.round(pct)}%`;
  return `${trimZero(Math.round(pct * 10) / 10)}%`;
}

/** Clock time of a moment: today as "14:03", other days with the date. */
export function formatMoment(unixMs: number, now: number = Date.now()): string {
  const date = new Date(unixMs);
  const today = new Date(now);
  const sameDay = date.toDateString() === today.toDateString();
  const time = date.toLocaleTimeString("en-US", { hour: "2-digit", minute: "2-digit", hour12: false });
  if (sameDay) return time;
  const day = date.toLocaleDateString("en-US", { month: "short", day: "numeric" });
  return `${day}, ${time}`;
}

const THIN = "\u2009";

/** A size on the map: three figures and a thin space before the unit, e.g. "1.94 GB", "307 MB". */
export function formatFigure(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes < 0) return "–";
  if (bytes < 1000) return `${Math.round(bytes)}${THIN}B`;
  let value = bytes / 1000;
  let unit = 0;
  while (unit < UNITS.length - 1 && value >= 999.5) {
    value /= 1000;
    unit++;
  }
  const text = value >= 99.95 ? value.toFixed(0) : value >= 9.995 ? value.toFixed(1) : value.toFixed(2);
  return `${text}${THIN}${UNITS[unit]}`;
}
