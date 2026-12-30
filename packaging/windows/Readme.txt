Atlas Maior for Windows x64

The MSI installs for your account. Look in Start for Atlas Maior.
The desktop shortcut is optional. Open a new terminal to use maior.
In the portable ZIP, extract the files and run .\maior.exe instead.

  maior --version
  maior scan .
  maior open . --json --wait
  maior serve .

The GUI needs Microsoft Edge WebView2 Evergreen. If it is unavailable,
install or repair the runtime from Microsoft's WebView2 download page.
https://developer.microsoft.com/microsoft-edge/webview2/
For an offline machine, bring the x64 Evergreen Standalone Installer.
The CLI and browser page work without this runtime.

Choose Home, a disk or a recent folder in Places. Open Folder lets you
browse. Ctrl+O on a map opens Places again. Clear forgets the recent
folder list. It does not change your files or review lists.

The desktop scans without asking for administrator approval. Keep
maior-ntfs.exe beside maior.exe for the optional command-line reader.
Only an explicit --reader mft on maior scan or maior serve can ask
Windows for permission to read the drive's file table once. Declining
uses the regular scan. Rescan always uses the regular scan.

Use Find > Show recognized items to see descriptions for known paths.
Custom app locations may have no description. A match never adds items
to the review list or grants permission to remove anything.

When you connect to a trusted Linux host, Atlas Maior can copy or update
its bundled helper in ~/.local/share/maior/ssh/maior on that host.
It uses your SSH account and leaves manually installed copies alone.
Close all sessions before removing the managed helper.

New maps opened from Places allow removal requests. Each
local or SSH removal requires one Windows confirmation for the item or
reviewed list. Cancel keeps the files intact. Use maior open for a new
review-only map. Reopening an existing map keeps its permissions.

Close running maps before an update or uninstall. Run a newer MSI to
update. To uninstall, use Settings > Apps > Installed apps > Atlas Maior.
The portable ZIP needs no installer and leaves PATH unchanged.

This alpha is unsigned. Compare the SHA-256 digest before using it.
Do not disable Windows security checks.

For ordinary bugs use made-up files. Never post a startup URL, token,
personal path, host name, log or raw snapshot. For security concerns use
GitHub's private Report a vulnerability form on the official project
when available. Withhold details until you can verify the private route.
