import type { ScanStatus, ScanSystem } from "../api/types.ts";

type Scanner = Partial<Pick<ScanStatus, "system" | "rootPath" | "revealEnabled" | "remote">> | null | undefined;

/** The scanning machine owns paths. The viewing machine owns the keyboard. */
export function scannerSystem(status: Scanner, path = status?.rootPath): ScanSystem {
  if (status?.system) return status.system;
  if (path && (/^[A-Za-z]:[\\/]/.test(path) || path.startsWith("//"))) return "Windows";
  return status?.revealEnabled === false ? "Linux" : "macOS";
}

export function nativePath(path: string, status?: Scanner): string {
  return scannerSystem(status, path) === "Windows" ? path.replaceAll("/", "\\") : path;
}

export function canReveal(status: Scanner): boolean {
  return status?.revealEnabled !== false && !status?.remote && scannerSystem(status) !== "Linux";
}

export function revealLabel(status: Scanner, name = ""): string {
  const item = name ? " " + name : "";
  switch (scannerSystem(status)) {
    case "Windows": return "Show" + item + " in File Explorer";
    case "Linux": return "Show" + item + " in file manager";
    case "macOS": return "Reveal" + item + " in Finder";
  }
}
