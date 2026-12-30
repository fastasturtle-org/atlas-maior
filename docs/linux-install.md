# Atlas Maior on Ubuntu 26.04 amd64

This private alpha includes an unsigned desktop package and a separate CLI
archive. Both carry the same `maior` binary with its web UI. The release
target is Ubuntu 26.04 on 64-bit x86. Other distributions, earlier Ubuntu
releases, ARM and native Wayland sessions have not been verified.

## Verify the files

Obtain the two files and `SHA256SUMS` from the trusted release source.
In that directory run `sha256sum --check SHA256SUMS`. Expect both lines to
say OK. If you have only one artifact, compare its `sha256sum` with that
file's entry in the trusted manifest. A checksum detects changes to a file.
The manifest and packages do not have a publisher signature.

## Desktop

Open the `.deb` with Ubuntu's package installer and review its dependencies
before installing. A system installation needs administrator authorization.
An administrator can also use `apt install ./atlas-maior_0.1.0~alpha.1_amd64.deb`
from the download directory. Substitute the actual filename for a later build.

Start **Atlas Maior** from the applications menu as your regular user.
In **Places**, select **Home**, **File system** (`/`), a mounted local disk
or a recent folder to start scanning. To browse, choose **Open Folder…**
and press **Open map** in the chooser. Cancel returns to Places.
Ctrl+O from a map shows Places again. The window menu also copies the
scanned root. Ctrl+W closes the active window. Closing a map stops its
server. The Linux window supports review marks. Deletion is off.

The app remembers the last ten folders opened through Places in
`~/.local/state/maior/recent-folders.json`. Choose **Clear** beside
**Recent Folders** to forget those paths. This leaves files, review lists
and scan estimates unchanged.

The package installs `/usr/bin/atlas-maior` and `/usr/bin/maior` together.
It relies on Ubuntu's Python 3, PyGObject, GTK 3 and WebKitGTK 4.1.
It includes the menu entry and icons. For the browser workflow run
`maior serve /absolute/folder` in a graphical session with a default browser.
Ubuntu's `xdg-utils` handles the browser launch. Outgoing SSH connections
need the OpenSSH client.

To upgrade, close all windows and servers and install the new package
in the same way. To uninstall, use Ubuntu's package manager to remove
`atlas-maior`, or have an administrator run `apt remove atlas-maior`.
The package has no scripts to edit or erase files in user homes.
Local scan history, rules and marks may remain.

## CLI or SSH host

The CLI archive needs Ubuntu's `libc6`, `libgcc-s1` and `libstdc++6` from
the target release. It runs without a browser, Python, GTK or WebKitGTK.
Extract it in a new directory and use the binary from its top-level folder.

```sh
./maior --version
./maior scan --json /absolute/folder
./maior serve --no-open /absolute/folder
```

The last command prints a private loopback URL. Keep it out of logs.
Ctrl+C stops the server. When connecting to Linux, the client can install
or update its bundled helper at `~/.local/share/maior/ssh/maior`. To use
a manual copy instead, put the verified binary at
`~/.local/share/maior/bin/maior` for the SSH account,
with execute permission for that account. The same version is required at
both ends. The remote host needs a working SSH service. The command on the
other end is `maior ssh host-alias /absolute/folder`.

To upgrade the CLI, stop the related session and replace its binary with
the newly verified version. To remove it, remove only the extracted copy
and any binary you installed at that path. The archive has no installer.

## Licenses and contact

Atlas Maior, cpp-httplib and toml++ use the MIT license. The Debian package
ships their notices in `/usr/share/doc/atlas-maior/copyright`. The archive
includes `LICENSE` and `licenses/`. Ubuntu supplies its own shared libraries
and desktop runtime under their respective licenses.

The Debian maintainer address does not accept mail. For an ordinary
bug, use a made-up example. Keep private URLs, host names, personal paths,
tokens, logs and raw snapshots out of reports.

For security concerns, use GitHub's private **Report a vulnerability**
form on the official project when available. If you cannot verify a
private route, withhold the details. Never post them publicly.
