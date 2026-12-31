# Atlas Maior on Windows

[Build the window](#build-the-window) and run `AtlasMaior.exe`. A local
MSI installation also provides a Start menu entry and an optional desktop
shortcut. **Places** opens before scanning. Select **Home**, a local drive or a recent
folder to open its map. For another location choose **Open Folder…**, then
**Open map**. Cancel returns to Places without starting a server.
The first window shows **Opening map…** and the selected path while
WebView2 starts. It switches to the map as soon as the page loads,
including while the scan is still running.
The desktop scans folders with your account’s permissions. Opening a
map or choosing **Rescan** never requests administrator approval.

In the launch window, press Ctrl+O to browse, Tab to move between controls,
the arrow keys to select a row, Enter to open it and Escape to close the
window. Ready removable drives appear alongside fixed drives.

On a map, choose **Home** or press Ctrl+O to see Places in the same window.
Escape returns to the previous sheet with the selection intact. Choosing
the current folder returns to its map without restarting the scan. Use
**Open Folder…**, a drive or a recent folder to switch to a different root.
The current map stays open until the new one can take over. Cancelling the
picker or choosing an unavailable folder keeps the original scan. If the
folder already has its own window, that window comes forward. If you run
`maior open` for the current folder while another map is loading, the
window cancels the switch and returns to the current map. Each root keeps
its own marked items and exclusions.

On the map, **M** acts on the selection first. Press Escape to clear it
before marking the item under the pointer. In the folder menu, the focused
row has its own action. A folder and its only child can fill the same
rectangle. Check the path before marking either one.

At the top of a drive, you can mark ordinary folders owned by your account
directly. A folder installed for several users might belong to the
Administrators group, even if your account belongs to that group too.

For an eligible folder with a different owner, select it and press **M**
or choose **Mark anyway…** next to the lock or in the map menu. Check the full path, then
choose **Mark anyway** to add it to **To delete**. Cancel has initial
focus and leaves the list unchanged. Exclude individual items as usual.

This exception applies to one reviewed folder. You can request its removal
only from **To delete** in a session with removal enabled. The native
confirmation still appears. Atlas Maior checks that the folder and its owner
still match the review, uses your existing Windows permissions and never
takes ownership or requests elevation to remove files. A refusal leaves a
reason in the result. A failure inside a folder can leave it partly removed.

The option is unavailable for drive files, the scanned folder itself,
system locations, links and items whose identity or owner cannot be verified.

**Recent Folders** shows up to ten successful choices, newest first. Hover
to see the full path. **Clear** forgets this list without changing files or
review lists. A new interactive map allows requests for permanent removal.
Each item or reviewed list requires one native Windows confirmation.
Cancel keeps the files intact.

For a new review-only map, use `maior open . --json --wait` or
`AtlasMaior.exe -- C:\Work`. Opening a folder already on screen brings
its map to the front and preserves its permissions. To change them,
close the original window and reopen from Places or the CLI.
See [Local sessions](cli.md) and [the startup contract](desktop-session.md).

## Scan a local NTFS drive

The ordinary walk counts a file's allocated and logical bytes once per
scan. If a file has several names, they all remain in the file count.
The first visible path in case-sensitive UTF-8 component order carries
the sizes. The other names contribute zero bytes. Scanning a subfolder
on its own chooses the first name visible there. If Windows cannot
provide a usable file ID, each name is counted separately.

Removing one name can leave the data in place under another name. The
disk bar omits its projection for a set that includes an observed hard
link. When a deletion splits a group, the first surviving name gets
the size immediately. A background scan then checks for other changes.
Cancelling that scan leaves the size on the surviving name. Deleting a
whole group needs no extra scan. Links outside the scanned tree may still
exist.

The CLI also defaults to the regular walk. The optional reader can spend
time verifying access or listing folders again. Compare the two modes
on the same volume before drawing conclusions about scan speed.

Only an explicit `--reader mft` on a local `scan` or `serve` command
requests a read of the drive’s file table.

```powershell
maior scan --reader mft --files 1 --json 'C:/Work'
maior serve --reader mft 'C:/Work'
```

On an eligible drive Windows User Account Control (UAC) asks for
permission to start `maior-ntfs.exe` once. Check the program and source
before accepting. A development build can show an unknown publisher.
Approval grants no removal rights. Declining the prompt, a missing
reader, insufficient permissions or incomplete metadata all lead to
the regular scan.

The helper needs access to the master file table of the entire NTFS
volume. It reads the table into memory, opens folders as the requesting
user and returns only entry metadata for the chosen tree. It has no
removal operation. It exits after one request. The server and app stay
unprivileged. The helper does not save a copy of the table.

Only a local fixed NTFS drive can use this mode. The helper and CLI
must be from the same build and run under the same Windows account.
The CLI checks the helper's SHA-256 before it asks for permission.
A package from an untrusted source can replace both files. Verify the
package before installing. If Windows needs credentials for a different
account, Atlas Maior uses the regular scan. Changing accounts cannot
grant another account’s view to the map.

The app can switch to a regular scan if the helper exceeds three minutes.
A local [diagnostic comparison](cli.md#scan-diagnostics) can lift that time
limit for one scan.

For `serve`, the choice applies only to the first scan of a new map.
Reopening an existing session preserves its current map and permissions.
**Rescan** uses the regular walk.

An explicit `--reader walk` or `--reader mft` adds `reader` and `fallback`
to the scan summary in JSON. The reader is the one that actually ran.
A null fallback means the requested reader succeeded. A successful MFT scan
reports `approval_ms` separately within its total `elapsed_ms`. Compare the same
folder and permissions. Do not send personal paths or file names with
your results. See [the Windows comparison](../bench/windows/README.md)
for generated test data.

### When the regular scan takes over

The map is still usable. Hover over the scan label above the map for
a short explanation. The CLI reports one of these codes in `fallback`.
Include only the short code in a bug report. Do not send the full scan JSON.

| Code | Meaning |
| --- | --- |
| `unsupported_volume`, `unsupported_platform` | This location or system does not support a local NTFS scan. |
| `same_account_required`, `declined` | Approval was unavailable for this account or was declined. |
| `reader_missing`, `reader_mismatch` | Check the package and extract the matching CLI and helper together. |
| `private_channel`, `reader_unavailable` | The private helper could not start or connect. |
| `volume_unavailable`, `volume_changed` | The volume could not be opened or its metadata did not match. |
| `memory_limit` | The reader declined a large allocation on this machine. |
| `table_unavailable`, `index_unavailable` | The file table or its current update records could not be checked. |
| `scope_changed` | The folder or its visible contents could not be verified. |
| `reader_timeout`, `incomplete_metadata`, `reader_failed` | The reader stopped without returning a complete result. |

## Open an SSH host

Press **Ctrl+K**, choose **Open SSH host…**, select a name from your
OpenSSH config or enter `user@host`, and choose a remote folder. Leave
the folder blank to open the remote home. **Back to this computer** leaves
the host open. **Close** ends its connection.

Connecting can [install or update the bundled Linux helper](remote.md#what-connecting-installs).
Mac hosts require a matching manual installation. If the Windows client
is missing, add **OpenSSH Client** under **Optional features** in Windows
Settings. Verify the host fingerprint separately and configure key-based
login before connecting. The page never accepts passwords or host keys.

In a map opened from Places,
a single item or reviewed list on a host requires one Windows confirmation
naming the host and targets. A review-only local map opens hosts for viewing only.
A disconnected host cannot redirect a request to your local files.
See [SSH setup and recovery](remote.md#open-a-host-from-the-page).

## Runtime

The window needs a current [Microsoft Edge WebView2 Evergreen Runtime](https://developer.microsoft.com/microsoft-edge/webview2/).
If startup reports a missing or outdated runtime, use the Microsoft
installer or repair the existing installation. For an offline machine,
bring the x64 Evergreen Standalone Installer. Atlas Maior does not install
or download the runtime on launch. See Microsoft's
[runtime distribution guide](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution).
The portable ZIP contains `maior.exe` with its embedded browser page,
`maior-ntfs.exe`, instructions and licence notices. Extract the files
together into a new folder. Use `.\maior.exe scan .` or
`.\maior.exe serve .` even if WebView2 is unavailable.

The window uses a private WebView2 profile. Framework data is under
`%LOCALAPPDATA%\Atlas Maior\WebView2`. Only the map and its local API are
allowed in the view. An SSH map uses the local API too. The page shows the
host name and remote removal still needs local confirmation. Downloads,
new windows, external navigation and browser-to-host messages are blocked.
The launcher supplies Home with display names and paths. A direct click on
a Home link selects an entry in the current native list by number. The
launcher cancels that navigation before any request reaches the server.
The map cannot give the launcher an arbitrary path.

## Build the window

Use an x64 Visual Studio developer prompt from the repository root.
The default Windows build produces `maior.exe` and `maior-ntfs.exe`.
The desktop build below adds `AtlasMaior.exe` and places all three
executables in `build/win-desktop/src/`. Keep them together. The
standard scan can work without the NTFS helper.

```bat
cmake --preset release -B build/win-desktop -DMAIOR_WINDOWS_DESKTOP=ON
cmake --build build/win-desktop --parallel 3
ctest --test-dir build/win-desktop -j 3 -R desktop --output-on-failure
python tests/desktop/session_fixture.py --cli build/win-desktop/src/maior.exe --review
```

CMake pins [Microsoft.Web.WebView2 1.0.4443.33](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.4443.33)
by SHA-256. For an offline build, pass `-DMAIOR_WEBVIEW2_PACKAGE=<full-path-to-nupkg>`
alongside a prebuilt web distribution and a local Catch2 source directory.
The application links the loader and the C++ runtime statically. Include
`build/win-desktop/licenses/WebView2-LICENSE.txt` and
`WebView2-NOTICE.txt` with the release, along with the project and library
licenses. The WebView2 Runtime is a separate Microsoft component.

## Windows packages

The MSI installs `AtlasMaior.exe`, `maior.exe` and `maior-ntfs.exe` under
`%LOCALAPPDATA%\Programs\Atlas Maior`. It adds that directory to the
user PATH, so open a new terminal to run `maior --version`. It uses
[per-user installation](https://learn.microsoft.com/en-us/windows/win32/msi/allusers)
and Windows Installer's [PATH append](https://learn.microsoft.com/en-us/windows/win32/msi/environment-table).
It includes the Start menu entry and offers a desktop shortcut. Neither the
app nor the CLI needs a separate Visual C++ Redistributable.

To update, close open maps and run the newer MSI. The desktop shortcut
choice carries over. To uninstall, close the app and use **Settings →
Apps → Installed apps → Atlas Maior**. The installer owns its three
executables, notices, shortcuts, setup markers and PATH entry. It leaves
WebView2, its profile, personal settings and rule files alone. The portable
ZIP has no installer or PATH changes.

### Build packages

Use the x64 Visual Studio developer prompt. The packager needs 64-bit
Windows CPython 3.9 through 3.12. We recommend 3.12. The standard
[`msilib` module](https://docs.python.org/3.12/library/msilib.html) was
removed in 3.13. Python is only needed on the build and test machine.

```bat
set "VERSION=0.1.0-alpha.1"
cmake --preset release -B build/win-desktop -DMAIOR_WINDOWS_DESKTOP=ON -DMAIOR_VERSION=%VERSION%
cmake --build build/win-desktop --parallel 3
ctest --test-dir build/win-desktop -R desktop --output-on-failure
py -3.12 -B tests/desktop/windows_package_test.py
py -3.12 -B packaging/windows/build.py --version %VERSION%
```

For an existing build pass `--build <build-directory>` to the packager.
It checks all three executables and WebView2 licences. The tests use
`build/win-desktop` and its actual CLI version. The packager writes a
fresh `build/packages/windows-x64-<version>/` directory. For another build
of the same version use a fresh `--out` directory.

| Output | Contents |
| --- | --- |
| `AtlasMaior-<version>-windows-x64.msi` | Window, CLI, NTFS helper, embedded UI, icon, instructions and applicable licences |
| `maior-<version>-windows-x64.zip` | CLI, NTFS helper, embedded UI, instructions and applicable licences |
| `SHA256SUMS` | SHA-256 of both artifacts |
| `windows-x64.json` | Filenames, version, architecture, runtime, signing state and checksums |

The local packager creates unsigned files. Check their digests against a trusted
copy of `SHA256SUMS` before use. In PowerShell, run
`Get-FileHash -Algorithm SHA256 *.msi, *.zip` in the output directory.
The build never installs, signs, publishes or downloads a runtime.

Windows Installer compares the first three numeric fields of
[ProductVersion](https://learn.microsoft.com/en-us/windows/win32/msi/productversion).
For `major.minor.patch` the package uses `major.minor.(100 × patch + rank)`.
The rank is 1–49 for `alpha.1` through `alpha.49`, 50–74 for `beta.1`
through `beta.25`, 75–98 for `rc.1` through `rc.24`, and 99 for a final
release. Thus Windows sees `0.1.0-alpha.1` as `0.1.1`, the next alpha as
`0.1.2`, and the final `0.1.0` as `0.1.99`. The app and CLI keep the
original version. The packager rejects unsupported versions, including
build metadata, major or minor above 255 and patch above 654.

## Acceptance

The test executable creates its own data and a hidden native window. It
loads the embedded page in the real runtime when available. A skipped
runtime check is insufficient for release acceptance.
The Home tests use renderer input confined to that hidden view and a test
folder picker. They check cancellation, reuse, recovery from a failed
replacement and the return of a marked item after switching away and back.

The package test opens the MSI database read-only, validates its records,
extracts the embedded cabinet with Windows `expand.exe`, compares the
payload bytes and checks the ZIP. Each extracted CLI serves the embedded
page and assets over a private loopback session on generated files.
The test applies the records of two alpha packages to an in-memory model
of user settings, shortcuts and PATH. It also checks the destination and
component choices in a [restricted Windows Installer session](https://learn.microsoft.com/en-us/windows/win32/api/msi/nf-msi-msiopenpackageexw)
with `MSIOPENPACKAGEFLAGS_IGNOREMACHINESTATE`. Only the three costing actions
run. The test does not install software or create real shortcuts.

Before distribution use a separate clean standard-user account to verify
the actual Windows integration. Install the earlier alpha with the default
choices. Check Start, the absence of a desktop shortcut and `where.exe maior`
in a new terminal. Upgrade with the shortcut selected, then verify both
entry points and a single PATH entry. Check that installing the older
version is refused. Uninstall through Settings. In a new terminal verify
that unrelated PATH entries are unchanged. Repeat the runtime check on
an offline machine without WebView2, then with the standalone runtime.

On a clean user account, also check Places, the system picker, Cancel, the
actual window icon, monitor changes at 100%, 125% and 150%, Ctrl+K and
Escape, copying an item path, Reveal in Explorer and raising the existing
window from the CLI. On a disposable folder opened through Places,
check that a removal request shows one native confirmation. Choose Cancel
and verify the files remain intact. Close the map and reopen it from
the CLI to check review mode. Check that the host name stays visible
when using a configured test SSH host. After closing each window, inspect
`maior status --json` for unexpected sessions.
