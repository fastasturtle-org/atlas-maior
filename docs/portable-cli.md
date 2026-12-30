# Atlas Maior command line

This archive contains the `maior` command, its browser map and the
licence texts. Check the archive's SHA-256 against the trusted manifest
for its version and architecture before using it. If the digest differs
or your operating system blocks launch, stop. Keep security checks on.

## First map

Extract the archive into a new folder. From that folder, check the
version and map the extracted files as your ordinary account.

```sh
./maior --version
./maior scan .
./maior serve .
```

The scan prints a summary. The server opens a browser map on a graphical
desktop. Each rectangle represents a file or folder. Its area shows space
on disk. Use Find to search and Rescan to refresh. Replace the final dot
with a folder you want to inspect. Unreadable folders and other volumes
may be missing.

The local map works offline. On a headless computer use `./maior scan .`
or `./maior serve --no-open .`. Keep the printed address private. It grants
access to the map. Stop a foreground server with Ctrl+C.

## Access and cleanup

Removal is off by default. Review marks do not remove files. Permanent
removal on a supported client requires an explicit opt-in and a native
system confirmation. It bypasses Trash. Linux cannot display that dialog.

Close running sessions before upgrading or uninstalling. Replace the
extracted copy with a verified newer version or remove the extracted
folder and any shortcut you added. Your settings and rules can remain in
`~/.config/maior/`, scan estimates and review history in
`~/.local/state/maior/`, and previews in `~/.cache/maior/last-scan/`.
Inspect these locations separately and save any rules you want to keep.

## Reports and licences

Use invented names and files when reporting an ordinary bug. Never post
a startup address, personal path, host name, token, log or raw scan.
For a security concern, use GitHub's private **Report a vulnerability**
form on the official project when available. If you cannot verify a
private route, withhold the details.

See `LICENSE`, `licenses/cpp-httplib.txt` and `licenses/tomlplusplus.txt`
inside this archive.
