import type { RemoteProblem } from "../api/hosts.ts";
import { safeText } from "../format/names.ts";
import { canOpenHosts, removalPending, type AppState, type RemoteView } from "../state/app-state.ts";

/** A refusal of "Open SSH host" in plain words, by the error code of the server; null for a code that is not a refusal. */
export function refusalText(code: string): string | null {
  switch (code) {
    case "bad_host":
      return "This is not a host name. Use a name from your SSH config, or user@host.";
    case "bad_parameter":
      return "The folder must be ~, start with ~/ or start with /.";
    case "too_many":
      return "4 hosts are open, the most at one time. Close one of them first.";
    case "not_supported":
      return "Atlas Maior on this computer cannot open SSH hosts.";
    default:
      return null;
  }
}

/** The title of each problem, in the small capitals of the sheet. */
const PROBLEM_LABEL: Record<RemoteProblem, string> = {
  client_missing: "OpenSSH missing",
  missing: "Not installed",
  version: "Another version",
  auth: "Not let in",
  host_key: "Unknown host key",
  unreachable: "No connection",
  timeout: "No answer",
  dropped: "Connection lost",
};

/** The words of a problem when the server sends none. */
function problemText(problem: RemoteProblem, host: string): string {
  switch (problem) {
    case "client_missing":
      return "OpenSSH Client is missing on this computer. In Windows Settings, search for Optional features, add OpenSSH Client and connect again.";
    case "missing":
      return `Atlas Maior is not installed on ${host}.`;
    case "version":
      return `${host} has another version of Atlas Maior than this computer.`;
    case "auth":
      return `${host} asked for a password. It must accept a key or an agent without a prompt.`;
    case "host_key":
      return `The key of ${host} is not known. Connect once in a terminal: ssh ${host}`;
    case "unreachable":
      return `${host} cannot be reached.`;
    case "timeout":
      return `${host} did not answer in 30 s.`;
    case "dropped":
      return `The connection to ${host} was lost.`;
  }
}

export type HostSheetAction = "reconnect" | "back";

/**
 * The connection sheet of a host tree that is not ready: in the map frame, as
 * the title block of a first scan. An installation step appears only when
 * the server needs to copy a matching helper.
 */
export interface HostSheetModel {
  kind: Exclude<RemoteView["state"], "ready">;
  label: string;
  host: string;
  /** "Folder ~/work", or empty. */
  folder: string;
  /** "Connecting to build-host…", or empty after a failure. */
  step: string;
  message: string;
  actions: HostSheetAction[];
}

export function hostSheetModel(state: Pick<AppState, "tree" | "remote">): HostSheetModel | null {
  const remote = state.remote;
  if (state.tree === null || !remote || remote.state === "ready") return null;
  return sheetOf(remote);
}

/** A host tree shows its connection sheet: no map yet, so nothing to rescan. */
export function hostWaiting(state: Pick<AppState, "tree" | "remote">): boolean {
  return hostSheetModel(state) !== null;
}

function sheetOf(remote: RemoteView): HostSheetModel {
  const host = remote.host;
  const folder = remote.path ? `Folder ${remote.path}` : "";
  const base = { host, folder, message: "" };
  switch (remote.state) {
    case "connecting":
      return { ...base, kind: "connecting", label: "Connecting", step: `Connecting to ${host}…`, actions: ["back"] };
    case "installing":
      return { ...base, kind: "installing", label: "Installing", step: `Installing Atlas Maior on ${host}…`, actions: ["back"] };
    case "checking":
      return { ...base, kind: "checking", label: "Checking", step: `Checking Atlas Maior on ${host}…`, actions: ["back"] };
    case "gone":
      return {
        ...base,
        kind: "gone",
        label: "Not open",
        host: host || "This host",
        step: "",
        message: "This computer has no such host open now. Atlas Maior was restarted, or the host was closed.",
        actions: ["back"],
      };
    default: {
      const problem = remote.problem ?? "unreachable";
      return {
        ...base,
        kind: "failed",
        label: PROBLEM_LABEL[problem],
        step: "",
        message: remote.message.trim() || problemText(problem, host),
        actions: ["reconnect", "back"],
      };
    }
  }
}

/** The title of the browser tab: the shown folder, the host of a host tree, the product. */
export function pageTitle(folder: string | null, host: string | null): string {
  return [folder, host, "Atlas Maior"].filter((part) => part !== null && part !== "").join(" · ");
}

/** Switching sheets within this source leaves the controller and its pending work in place. */
export function canSwitchSource(state: AppState): boolean {
  return state.phase !== "no-token" && !state.switchingRoot && !state.driveReview &&
    state.pendingMarks === 0 && !removalPending(state);
}

/** A command about hosts: open one, back to this computer, close this one, go to another open one. */
export interface HostMove {
  kind: "open" | "back" | "close" | "go";
  label: string;
  /** The tree of "go". */
  id: string | null;
  /** The folder of "go" or a short explanation for an unavailable action. */
  detail: string;
  disabled?: boolean;
}

/** Only local builds missing the helper explain an unavailable SSH action. */
export function hostMoves(state: Pick<AppState, "tree" | "remote" | "status" | "hosts">): HostMove[] {
  const open: HostMove = { kind: "open", label: "Open SSH host…", id: null, detail: "" };
  if (state.tree === null && state.status?.sshBundleMissing) {
    return [{ ...open, disabled: true, detail: "This build has no Linux helper." }];
  }
  const enabled = canOpenHosts(state);
  const moves: HostMove[] = enabled ? [open] : [];
  if (state.tree !== null) {
    moves.push({ kind: "back", label: "Back to this computer", id: null, detail: "" });
    const remote = state.remote;
    if (remote && remote.state !== "gone" && remote.host !== "") moves.push({ kind: "close", label: `Close ${remote.host}`, id: state.tree, detail: "" });
  }
  if (!enabled) return moves;
  for (const h of state.hosts) {
    if (h.id !== state.tree) moves.push({ kind: "go", label: `Go to ${h.host}`, id: h.id, detail: h.path });
  }
  return moves;
}

/**
 * The wait for the system dialog of a delete. On a host the dialog is on this computer and asks about the host.
 * It fits the one line of the place block at 1280 px and on a phone; a long host is cut, "this computer" never.
 */
export function confirmText(host: string | null = null): string {
  return host === null ? "Confirm in the system dialog." : `Dialog on this computer, for ${safeText(host)}`;
}

/** The hint of "Delete now": the name is safe text already. */
export function deleteNowHint(name: string, host: string | null, keys: string): string {
  return host === null
    ? `Delete ${name} forever. A system dialog asks first (${keys})`
    : `Delete ${name} on ${safeText(host)} forever. A system dialog on this computer asks first (${keys})`;
}
