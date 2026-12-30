# Atlas Maior on macOS

Build the app on Apple silicon (arm64) for macOS 15.0 or later.
It uses AppKit, SwiftUI, Foundation and WebKit. The adjacent C++ CLI
contains the production web UI. The built app runs without Node.js,
pnpm or the optional developer runner. See [SSH host setup](remote.md).

## Build a local candidate

Use an ordinary account with a graphical login, Xcode 26.4.1, CMake
3.28 or newer, Ninja, Python 3.9 or newer, Node.js 22.14.0 and pnpm
11.14.0. Run the command below from the repository root.
Leave the screen unlocked during the window test, which brings two
generated maps to the front.

```sh
python3 packaging/macos/build.py --check
```

To include automatic Linux host setup without a local Linux toolchain,
pass `--linux-hosts /path/to/linux-hosts` and the matching `--version`.
For a release, include `--require-linux-ssh`. Notarization also requires
both Linux images. See [building the helpers](../DEVELOPMENT.md#linux-ssh-helpers).

The `--check` run also tests packaging, web code and the native test
suite, including the no-download thread policy. It runs the private
package checker on the app, manifest and DMG before reporting success. It downloads missing
build dependencies. The [iCloud placeholder check](icloud-check.md)
requires two disposable files in a signed-in iCloud Drive. The automated
test cannot verify what that provider does.

The defaults are version `0.1.0-alpha.4` and build number `4`. The build
uses the frozen web lockfile. It compiles the CLI and Swift
window with the same deployment target. It creates a new directory
`build/macos/AtlasMaior-0.1.0-alpha.4-macos-arm64/` with the app, a
read-only DMG, a SHA-256 file for the final image and a JSON manifest.
Use a fresh `--out` directory or increment the version for another run.
Nothing is installed or published. The default signature is ad hoc.
Downloaded ad hoc builds can fail Gatekeeper. Leave system protections on.

Run `python3 tests/desktop/macos/package_test.py` on any platform for
the portable tests. Check a DMG on a clean standard-user account before
distribution.

The [macOS desktop workflow](../.github/workflows/macos-desktop.yml)
uses manual dispatch. In **Actions → macOS desktop → Run workflow**,
choose a branch to run the portable tests and native build checks.
The workflow has read-only repository access. It has no signing
credentials or release step.
It prints the manifest with the version, architecture, digest, signing
mode, stapling status and local Gatekeeper assessment.

## Install and open

1. Check the digest from the directory containing the DMG.

   ```sh
   shasum -a 256 -c AtlasMaior-0.1.0-alpha.4-macos-arm64.dmg.sha256
   ```

2. Open the image in Finder, drag Atlas Maior to Applications and eject
   the image. An ordinary user can install in `~/Applications` instead.
3. Launch the installed copy. **Places** lists **Home**, **System disk**
   (`/`) and visible local disks mounted under `/Volumes`. Choose a place,
   a recent folder or **Open Folder…** to browse. Return or ⌘O opens the
   picker. Cancel returns to the welcome window without starting a helper.
4. From a map, choose **Home** in the rail or **File → Open Folder…** (⌘O).
   The same places and recent folders appear in the map window. Escape
   returns to the previous sheet. Choosing the current folder returns to
   **Disk** with its scan, selection and marks intact.
5. Choose another folder to replace the map in the same window. The old
   map stays available if you cancel, the new map fails to start or
   another window already owns the folder. Reopening a previous folder
   restores its own marks and exclusions. Wait for any deletion to finish
   before switching folders.
6. In a map opened from the welcome window or Home, confirm each permanent
   removal in the macOS dialog. This applies to one item or a reviewed
   list. For SSH, the dialog on this Mac names the host. Cancel leaves
   the files intact. A new map started by `maior open` or `-- /path`
   permits review only. Reopening an existing map preserves its permissions.
7. Stop Scan leaves the window open. Close Window (⌘W) ends its helper.
   Quit (⌘Q) closes all windows of that application instance.

When you choose your home folder or `/` in either list, review access
before the scan. **Back** returns to the list without scanning.
**Privacy & Security…** opens System Settings. **Scan with current access**
starts the scan. macOS can still ask about protected folders or your media
library during the scan. You can decline and review any skipped items.
Opening an explicit path from the CLI bypasses this screen.

**Recent Folders** shows up to ten paths, one per line. Hover over a
shortened path to see it in full.
**Clear** forgets these paths without changing any files. Launching with
a path from the CLI skips the welcome window and leaves the list alone.

For the CLI, use the installed path, adjusting it for a per-user install.

```sh
cli="/Applications/Atlas Maior.app/Contents/MacOS/maior"
"$cli" --version
"$cli" open . --json --wait
"$cli" status --json
```

The CLI can also be symlinked into an existing directory on your PATH.
Keep the two executables together in the bundle. See [Local sessions](cli.md)
and [Desktop sessions](desktop-session.md).

Full Disk Access is optional. Start with a chosen folder. For broader
access, select the installed Atlas Maior app in System Settings →
Privacy & Security → Full Disk Access. Check coverage after reopening the app.
An independent Terminal session has its own access context.

## Developer ID and notarization

To sign a distribution build, use a [Developer ID Application
identity](https://developer.apple.com/help/account/certificates/create-developer-id-certificates/).
The package signs the helper first, then the app with hardened runtime,
then the DMG. `--identity` enables signing. Only `--notary-profile`
submits the image to Apple. Use an existing [notarytool Keychain
profile](https://developer.apple.com/documentation/technotes/tn3147-migrating-to-the-latest-notarization-tool).

```sh
python3 packaging/macos/build.py --check --version 0.1.0-alpha.2 --build-number 2 \
  --identity "Developer ID Application: Example (TEAMID)" \
  --notary-profile maior
```

The script requires acceptance before stapling and checks the ticket,
the mounted app and the disk image. The DMG is the distribution artifact.
Keep the stable identifier `io.github.fastasturtle.atlasmaior`, signing
team and installation path for updates. Check permissions again after
the update. Ad hoc signatures may require new approval.

## Verification on a Mac

For a quick check of launch arguments, events and Home links, run the
following from the repository root with Xcode selected. This test needs
no window, scan, signing identity or web build.

```sh
work=$(mktemp -d)
xcrun --sdk macosx swiftc -swift-version 5 -parse-as-library -O \
  -target arm64-apple-macosx15.0 desktop/macos/Protocol.swift \
  tests/desktop/macos/PolicyTests.swift -o "$work/policy-tests" &&
  "$work/policy-tests"
```

For the full check, use a fresh output directory for each build.

```sh
python3 packaging/macos/build.py --check --out "$(mktemp -d)"
```

The automated `--check` run mounts the image read-only, copies the app
twice into a disposable Applications folder and verifies the metadata,
signatures, architecture, library paths, version and CLI. It tests the
pipe protocol and a separate driver compiled from the same window and
picker sources. The driver uses an isolated HOME and generated folders.
It checks recent paths and both launch modes, cancels a real picker,
opens Home, checks CLI focus without reloading and launches the installed
app on the same folder to check reuse. With a second map open it checks
that a scripted click cannot clear history, cancels an access review,
tries a missing folder and a folder owned by the first window, then
opens a new folder in the same window. It clears the isolated history,
closes the second map, cancels a rescan and quits. The fixture also
verifies that review proposals leave generated files intact. No removal
is performed.

Before sharing a downloaded candidate, verify these remaining steps on
a clean standard-user account. Record the OS, versions, checksum, signing
state and observed results.

- Install the DMG via Finder. Confirm the expected publisher and launch
  from Applications. Choose **Open Folder…**, cancel the picker and check
  that the welcome window remains open and no session starts.
- Open a generated folder, mark a file, choose ⌘O and cancel **Open Folder…**.
  Return to Disk and check the selection and marks. Open another generated
  folder through Home. Check that the window stays in place and the first
  mark is absent. Reopen the first folder from history and verify the mark.
- Open a second generated folder via the installed command. Reopen one
  via the command, check that its selection and scan survive, and close
  the windows independently.
- Quit. Replace the installed app with a later build at the same path.
  Verify its version and any grants you explicitly made. Reopen a test folder.
- Quit and move the application to Trash. Remove any symlink you created
  and revoke any optional grant. Session data, settings and user-authored
  rules outside the app are not erased by moving the bundle.
