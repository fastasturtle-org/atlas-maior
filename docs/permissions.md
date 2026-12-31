# Permissions, privacy and saved data

## Start with one folder

Open a local folder as your usual account. No administrator access,
Full Disk Access or background runner is needed for an ordinary scan.
A map opened from Places on Windows or macOS lets you request permanent
removal. Each request requires a separate native confirmation. New maps
opened by `maior open` and the Linux desktop support review only.

Larger rectangles represent more space on disk. A scan describes a point
in time. Files can change before the next scan. A protected or unreadable
folder can look small because its contents were skipped. Other volumes
are normally left out. A displayed total is not an estimate of space you
can reclaim. Hard links, shared storage, snapshots and compressed files
can make those numbers differ.

On APFS, Atlas Maior counts a confirmed full clone group once within a
scan. Two identical 16 MiB clones in the map each receive an 8 MiB share.
Scanning either file’s folder alone can show the full 16 MiB. Each file
retains its own logical size. After a write, two files may share only part
of their data. In that case the map can count some blocks twice. Snapshots
and copies outside the scan can retain blocks after you delete a file.

If something looks missing, check the selected folder and any access
errors. Open a smaller folder you can read or adjust access only for the
folder you need. Reopen the app after a permission change and choose
**Rescan**. You can also run `maior scan .` inside the folder to check
the totals and the error count.

| System | Access and limits |
| --- | --- |
| Windows | Select a disk in Places or use Open Folder. Start without elevation. A normal scan uses directory listings and skips junctions and linked directories. Restrict access changes to the folder you intend to inspect. |
| macOS | If you denied access, check the [Files & Folders controls](https://support.apple.com/guide/mac-help/control-access-to-files-and-folders-on-mac-mchld5a35146/mac) in **System Settings → Privacy & Security**. Optional **Full Disk Access** can expose protected data across your account. Grant it only to the installed app if needed, quit and reopen, then check coverage. Terminal has its own access context. Revoke a grant in the same settings. |
| Ubuntu | Choose another folder with Ctrl+O. Scans use your account's permissions. Installing the DEB can require an administrator. Keep the app itself unprivileged. |

The Windows app scans without asking for administrator approval. Only
an explicit [command-line request](windows-desktop.md#scan-a-local-ntfs-drive)
with `--reader mft` can ask Windows User Account Control (UAC) to let
`maior-ntfs.exe` read the drive’s file table once. Decline to use the
ordinary scan. Approval for permanent removal is separate.

A selected root can resolve to its real directory. Inside it, the scanner
does not follow symbolic links into their targets. On supported systems
you can include a named mount with `--cross` at startup or **Scan & add**
in the [map](remote.md#open-a-host-from-the-page). The map requests a
skipped folder by its current node and scan IDs. Including it grants no
permission to remove files across the mount. This includes Linux bind
mounts on the same filesystem. To work inside a mounted folder, select
it as the scan root. If Linux cannot verify the mount boundary, Atlas
Maior refuses new marks and removal for that path. You can still view it.

On macOS, choosing Home or the system disk from the welcome window gives
you a chance to review permissions before scanning. The app does not open
protected folders to trigger requests in advance. macOS may still ask about
specific folders or the media library during the scan. You can decline.
The map then covers only the items the app could read.

The start window saves up to ten recently opened folder paths on this
computer. On macOS they live in the app preferences. Windows and Ubuntu
use the files below. **Clear** removes this list without changing scan
estimates or review lists. CLI launches do not add a path.

## Offline use

After installation, the local map and search work without an internet
connection. The app serves its embedded interface through the computer's
loopback address. It needs no cloud account. For an offline installation,
bring the [required runtime and dependencies](downloads.md) with the
verified package. Use a local folder whose contents are already available.
Network drives, cloud providers and the system browser can have their own
network behaviour.

The scan uses names, sizes, timestamps and other filesystem metadata.
[Recognition rules](rules.md#probes) can read up to 4 KiB from a named
metadata file on systems that support probes. A rule describes what a
folder contains. It cannot mark or remove files.

Treat the startup URL printed by `maior serve` or `maior ssh` as a
credential. It grants access to the live map. Keep it out of chat, issue
reports, shell logs and screenshots. Automatic browser launch can briefly
expose the URL to process viewers. On a shared machine, prefer the desktop
window or use `--no-open` and keep the terminal private. Stop a foreground
server with Ctrl+C. A browser tab closing alone may leave a server running.

## Review and permanent removal

A mark adds an item to **To delete**. The file stays on disk. Check the full paths
before acting. A marked folder includes its contents except items you
explicitly exclude. New files can appear in the folder after a scan.
Rescan if another application is still writing there. Undo reverses a
list edit. It cannot restore an erased file.

Marks follow the path across rescans, including when a file's contents
change. If a folder replaces a file or a file replaces a folder, the
review shows **Paused**. Older marks whose type is unknown also pause.
Open the item on **Disk** and mark it again, or choose **Unmark** in the
list. If the old folder had exclusions, unmark it before marking the
replacement file. Resolve all pauses before deleting marked items.
A missing path stays in the list as **gone**.

If you use **Scan & add** under a marked folder, the list pauses that
mark unless an existing exclusion already covers the whole mounted folder.
The paused entry contributes no bytes to the estimate. Unmark it and
choose the items on the original disk individually. To review items on
the other volume, open it as a separate scan.

On Windows and macOS, choosing a folder in the app enables requests for
permanent removal. Each operation requires native confirmation. For a new
review-only map, use `maior open`. Reopening a session preserves its original
permissions. To change them, close the session and open a new one.
Back up anything you may need before confirming.

On a local Windows drive, an ordinary folder installed for several accounts
may have a different owner. When **Mark anyway…** is available, review its
full path before adding it. The exception belongs to that folder, its owner
and your account. The application checks them again when reopening the list
and before removal. A change to the folder identity invalidates the review.
This option never grants extra Windows permissions and is unavailable for
agent proposals, SSH maps and immediate deletion.

**Delete forever** permanently erases the selected item or reviewed list
without using the Trash or Recycle Bin. The final question appears in a
native system dialog. Check the machine and targets. Cancel, closing the
dialog or letting it time out before approval keeps the items. If the
list changed, review it again. A removal already in progress can finish
partly, so read its result before retrying. Linux has no local removal
dialog.

Two names can refer to the same file. Removing one name leaves the
contents on disk while another hard link exists. Atlas Maior counts
the file once and hides the free-space forecast when the review list
includes a known hard link.

If the deletion log cannot be written, the map shows a separate warning
alongside the result. A file can be gone even if the disk was too full
to record the operation. Check the result before taking further action.
**Dismiss** closes the warning without repeating the request.

## Remote maps

**Open SSH host…** connects to a machine you choose. The picker can read
configured aliases. The page requires a known host key and key-based login.
Verify new or changed host fingerprints independently. The matching
`maior` on the remote computer scans with the SSH account's access.
Names, sizes and other map data travel through SSH to this computer.
SSH agent forwarding is disabled.

Connecting can [install or update a bundled Linux executable](remote.md#what-connecting-installs)
at `~/.local/share/maior/ssh/maior` under that account.
A remote map without removal permission supports viewing only.
Each remote removal requires one confirmation on this computer.
The local dialog names the host and targets. Removal happens there.
A lost connection before approval cancels the question. If the connection
ends after approval, check the remote folder before doing anything else.

**Back to this computer** leaves the host open. **Close** ends the
connection. For the standalone `maior ssh` command, Ctrl+C ends the
forward. See [SSH setup and security](remote.md).

## Local tools and agents

A tool running as your account can discover managed local sessions, read
their status and review list, and propose exact paths in a scanned folder
when review is enabled. Proposals change the shared list and appear in
the map. Review them yourself. These commands do not expose the browser
credential, start removal or answer a dialog. They cannot select an SSH
session.

This limit applies to the [session commands](cli.md). A tool with separate
shell or filesystem permissions still has those permissions. An external
agent service may receive what you pass to it, including names and paths.
Use a test folder before granting access to a tool. To run a separate map
outside local session discovery, use `maior serve --standalone .`.

## Saved data

The locations below are relative to your home directory. On Windows the
default is your profile folder. An absolute `HOME` with a drive and forward
slashes can override it for Atlas Maior data. Remote maps store their own
state in the remote account.

| Location | What it contains |
| --- | --- |
| `~/.config/maior/` | Settings and your own rule files under `rules/`. Back up custom rules before removing them. |
| `%LOCALAPPDATA%\Atlas Maior\recent-folders.txt` | Windows Places history. The adjacent lock file holds no paths. |
| `~/.local/state/maior/recent-folders.json` | Ubuntu Places history. |
| `~/.local/state/maior/scans.json` | Recent folder paths, totals and timestamps for scan estimates. |
| `~/.local/state/maior/delete-set.json` | Review lists, including marked paths and exclusions. Manually reviewed Windows drive folders also record volume and folder IDs, creation time and the security identifiers of the reviewing account and owner. |
| `~/.local/state/maior/deletes.log` and `deletes.log.1` | Removal history, including paths and outcomes, when removal has run. |
| `~/.cache/maior/last-scan/` | Map previews with sizes and path hashes. These omit plain file names. |
| `%LOCALAPPDATA%\Atlas Maior\WebView2` | Windows desktop web view profile. |
| Browser storage | Page preferences and a tab-scoped session credential. Browser history can include folder names. |
| A file explicitly chosen with `--token-file` | A reusable server credential stored at the path you supplied. |

Once a preview has been saved, open **Find** and choose **Forget the last
scan** to remove that map's preview. A later scan can save it again.
On Windows the default location is under your profile, even without
`HOME`. An invalid or conflicting override disables the preview.
The `--no-cache` option skips preview loading and saving for one run.
It leaves existing previews, estimates, recent folders and marks alone.
See [cache settings](rules.md) for the persistent option.

## Uninstall

Close the app, stop foreground sessions and disconnect remote hosts.
A background session can stay alive for 15 idle minutes. Check
`maior status --json` locally before removing data. Do not share that output.

- On **Windows**, remove Atlas Maior from **Settings → Apps → Installed apps**.
  The MSI removes its program files, shortcuts and PATH entry. Leave the
  shared WebView2 runtime installed.
- On **Ubuntu**, remove `atlas-maior` through the package manager. Shared
  libraries and home-directory data can remain.
- On **macOS**, quit the app, move the installed bundle to Trash, remove any
  CLI symlink you created and revoke optional permissions.
- For the **portable CLI**, remove the extracted copy and any shortcut or PATH
  entry you added. If you also installed a separate copy on an SSH host,
  remove it there only when no one still needs it.

To clear remaining data, first save any settings and rules you want to
keep. Inspect and remove only the app-specific folders listed above,
any credential file you explicitly created and the browser data for
the local map. Repeat separately for any remote account you control.
Removing the app does not undo permanent file removal.

[Back to the first map](../README.md) · [Report a security problem](../SECURITY.md)
