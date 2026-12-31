# Linux window

The Ubuntu 26.04 amd64 launcher uses Python 3, PyGObject, GTK 3 and
WebKitGTK with the WebKit2 4.1 API. Install `python3`, `python3-gi`,
`gir1.2-gtk-3.0` and `gir1.2-webkit2-4.1`. The CLI works by itself on a
headless server. See [Build from source](#build-from-source) below.

## Open a folder

Launch `build/linux-desktop/src/atlas-maior` from your build. A local
desktop installation can also start from the application menu.
The welcome window opens before scanning.
Select **Home**, **File system** (`/`), a mounted local disk or a recent
folder to open its map. **Open Folder…** shows the system chooser.
Choose a folder and press **Open map**. Cancel returns to Places.

With a map open, use **Home** above **Disk**, the window menu or Ctrl+O.
Home shows the current map, Places and recent folders in the same window.
The scan can continue in the background. Escape returns to the previous
sheet. Choosing the current folder returns to Disk without a new scan.

A different folder replaces the map in the same window once its local
server and page are ready. Cancel or a failed start leaves the current map
available. If a folder is already open in another window, that window gets
a focus request and the first map stays open. Each root keeps its own
review and exclusions. Reopen that folder to review its saved items.

**Recent Folders** shows up to ten successful selections from Places,
newest first. The Linux app stores their paths in
`~/.local/state/maior/recent-folders.json` for the current account.
**Clear** removes only that list. Maps, scan estimates, review lists and
files stay intact. If a folder is no longer available, choose another or
mount its disk. The app does not open saved folders to populate the list.

| Shortcut | Action |
| --- | --- |
| Ctrl+O | Open Home from a map or browse from the initial Places window |
| Enter | Open the focused item or browse when Open Folder has focus |
| Ctrl+W | Close this window |
| Ctrl+Q | Close the windows of this app process |
| Ctrl+K | Find an item or command |
| Escape | Return from Home, close the initial Places window or dismiss the active panel or dialog |
| T | Switch the map between day and night |

The map accepts marks for review. The Linux window cannot authorize
deletion. Its helper never requests removal rights. The [desktop
contract](desktop-session.md) keeps the startup URL on private pipes.
Each web view uses temporary storage and connects directly to its local
server. File links, foreign navigation, popups and downloads are blocked.
Home receives display names and paths in a JSON snapshot. Native folder
actions require a user-activated link from the current local page. The
launcher checks the generation and looks up the chosen row in its own list.
Links carry no filesystem paths. The old server stays alive until the new
page has a scan in progress or a ready result and switching is still safe.

On a graphical desktop, `maior open /absolute/project` uses the launcher
next to the CLI. Reopening the same folder requests focus and returns to
Disk with the same scan. GTK selects the display backend. A Wayland
compositor may refuse the activation request.

## Build from source

Use the [regular Linux toolchain](../DEVELOPMENT.md#build-and-test) with the embedded map.
The desktop option places the executable script beside the CLI.

```sh
cmake -S . -B build/linux-desktop -DCMAKE_BUILD_TYPE=Release -DMAIOR_LINUX_DESKTOP=ON
cmake --build build/linux-desktop --parallel 3
build/linux-desktop/src/atlas-maior
```

With a prebuilt map add `-DMAIOR_WEB_DIST=/absolute/path/to/web/dist`.
The launcher accepts only `-- /absolute/folder` as a shortcut past
Places. This leaves Recent Folders unchanged. An absent display or
missing runtime produces a diagnostic.
Use `maior scan /path` or `maior serve --no-open /path` on a headless host.
With a display, `maior serve /path` can open the map through `xdg-open`.
If the launcher fails, the map stays available at the private address
printed in the terminal. Ctrl+C stops the server even while the launcher
is still running.
The CLI can also serve the remote end of [an SSH connection](remote.md).

## Checks

Run the navigation and handover tests without GTK, a display or a helper
on a development machine with Python 3.10 or later.

```sh
python3 -IB tests/desktop/linux_test.py desktop/linux/atlas-maior --policy
```

The tests use disposable homes and generated folders. The window test
starts its own Xvfb display and D-Bus session. It needs `xvfb`, `xauth`
and `dbus-run-session`. The menu entry check needs `desktop-file-utils`.

```sh
desktop-file-validate desktop/linux/atlas-maior.desktop
ctest --test-dir build/linux-desktop -R linux_desktop --output-on-failure
python3 tests/desktop/session_fixture.py --cli build/linux-desktop/src/maior --review
python3 tests/desktop/linux_test.py build/linux-desktop/src/atlas-maior --xvfb --shots build/linux-shots
```

The X11 test uses software rendering at scale factors 1 and 2.
It exercises Places, recent
folders, day and night, a narrow window, a larger system font, the real
picker, map, clipboard, shortcuts, CLI reopen, duplicate launch, independent
windows and shutdown on startup failure. The headless check covers a
missing runtime, a CLI scan and the SSH server command with no browser.

The Home test also checks native link activation, cancellation and a
failed replacement. It opens a second root with a different saved review,
checks the exclusion, then returns through history to the first root.
Check these steps in the actual GTK window before release.

## Private Ubuntu candidate

See the [installation and upgrade guide](linux-install.md) for users.
Build on Ubuntu 26.04 amd64 as an ordinary user. Use the default dynamic
link settings. Packaging needs `dpkg-dev`, `binutils`, `desktop-file-utils`
and the system Python 3. The tests need the graphical packages listed above.

```sh
cmake -S . -B build/linux-desktop -DCMAKE_BUILD_TYPE=Release \
  -DMAIOR_LINUX_DESKTOP=ON -DMAIOR_VERSION=0.1.0-alpha.1
cmake --build build/linux-desktop --target maior --parallel 3
python3 scripts/package-linux.py --bin build/linux-desktop/src --out build/linux-candidate
python3 tests/desktop/linux_package_test.py build/linux-candidate
```

Use an unused output directory for each run. Set `SOURCE_DATE_EPOCH` to
the release commit time if available. The default timestamp is 2024-01-01
UTC. The package version `0.1.0~alpha.1` sorts before the final `0.1.0`.
For a custom contact, pass `--maintainer 'Name <address>'`.
The default noreply address does not accept mail.

The script writes `atlas-maior_0.1.0~alpha.1_amd64.deb`,
`maior-0.1.0-alpha.1-ubuntu26.04-amd64.tar.gz` and `SHA256SUMS` locally. The package includes the licence notices.
The system provides the C and C++ libraries, Python and desktop runtime.
The package records the library minimums reported by `dpkg-shlibdeps`.

The check extracts both artifacts without installing them, compares
their CLIs and notices, checks the menu and icons, runs the window tests
and talks to the SSH host command over loopback and private pipes. An archived CLI session
must reject a replaced directory and its descendants without changing marks.
A test double observes the browser handoff. A second packaging pass must produce byte-identical
files. To simulate an upgrade, add `--upgrade-from /path/to/old.deb` with
a trusted earlier package. The check compares the Debian versions and
the files after extracting the later build over the earlier one.
Before a public release, verify installation through Ubuntu's
package manager, menu launch, upgrade and removal on a disposable machine.
