/** Folders the scan could not read and boundaries it did not cross. */
import type { ScanStatus } from "../api/types.ts";
import { scannerSystem } from "./platform.ts";

/** What the page shows in place of the size of 0 of such a folder. */
export const NOT_SCANNED = "another file system · not scanned";

export function folderReadProblem(status: ScanStatus | null, path: string): string | null {
  const error = status?.ready?.readErrors?.find((item) => item.path === path && item.kind === "read_dir");
  return error ? (error.denied ? "Access denied" : "Could not read this folder") : null;
}

/** A known mount point of the system: a short word for rows and a plain line; a scan of it gives nothing useful. */
export interface SystemMount {
  short: string;
  line: string;
}

const MAC_VOLUMES = new Set(["VM", "Preboot", "Update", "xarts", "iSCPreboot", "Hardware"]);
const DEVICES: SystemMount = { short: "system devices", line: "System devices, not files. Takes no disk space." };
const AUTOMOUNT: SystemMount = { short: "automount point", line: "Automount point of macOS; usually empty." };
const MEMORY: SystemMount = { short: "system data", line: "System data held in memory, not files on a disk." };

/** The server runs on Linux: it cannot show a path in a file manager. */
export function linuxServer(status: Pick<ScanStatus, "system" | "revealEnabled"> | null | undefined): boolean {
  return scannerSystem(status) === "Linux";
}

/** A known system mount point by its path, or null for a folder where a scan can make sense. */
export function systemMount(path: string, linux: boolean): SystemMount | null {
  const top = path.split("/")[1] ?? "";
  if (linux) return ["proc", "sys", "dev", "run"].includes(top) ? MEMORY : null;
  if (path === "/dev" || path.startsWith("/dev/")) return DEVICES;
  if (path === "/net" || path === "/home") return AUTOMOUNT;
  const volume = path.match(/^\/System\/Volumes\/([^/]+)$/);
  if (volume && MAC_VOLUMES.has(volume[1]!)) return { short: "system volume", line: "A system volume of macOS." };
  return null;
}

/** The note shown in the folder list for a folder that was not scanned. */
export function notScannedNote(path: string, linux: boolean): string {
  const system = systemMount(path, linux);
  return system ? `${system.short} · not scanned` : NOT_SCANNED;
}

/** `--cross <path>`, with the path quoted for a POSIX shell when it needs it (as the server prints it). */
export function crossOption(path: string): string {
  if (/^[A-Za-z0-9/._\-+,:@%=]+$/.test(path)) return `--cross ${path}`;
  return `--cross '${path.replaceAll("'", "'\\''")}'`;
}
