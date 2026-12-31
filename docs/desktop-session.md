# Desktop sessions

This is the shared startup contract for the Windows, macOS and Linux apps and
the separately usable `maior` command.

## Start a window

Launch without arguments to show **Places**. Choose Home, a local disk
or one of the ten most recent interactive folders. **Open Folder…** opens
the system picker. Cancel returns to Places without starting a server.
Windows maps use the regular walk without asking for administrator approval.
On macOS, choosing Home or `/` opens an access review before scanning.

## Return to Home

The house above **Disk** opens **Home**. The
page stays connected to the active scan. Escape returns to the previous
sheet. Returning to the current map keeps the same session and permissions.

Choosing another folder starts a second helper in the background.
The active window keeps its map until
the new page has contacted its helper and the current page can leave.
Mark edits must finish first. A pending removal prevents switching.
Cancel or a failed start leaves the current map available. After a successful
switch, the new map takes over and the window closes its previous helper.
The review list belongs to the scanned folder and loads again when reopened.

During a folder switch, the shell reads `data-home-state` on the staged
page’s `#app`. An absent value or `waiting` means the page is starting.
`ready` means the scan is running or a map is available. The shell checks
`data-home-open` and `data-switch-safe` on the previous page again before
switching. A failed or cancelled first scan reports `failed`. The shell
discards that candidate immediately and shows the error on Home. On the
first launch there is no previous map, so the page itself offers recovery.

## Launch a folder

When called with `-- <absolute directory>`, open that
directory without asking again. The installed executables are siblings of
the real CLI executable, after resolving symlinks.

| Platform | Window | CLI |
| --- | --- | --- |
| Windows | AtlasMaior.exe | maior.exe |
| macOS | Contents/MacOS/AtlasMaior | Contents/MacOS/maior |
| Linux | atlas-maior | maior |

Use the installed sibling directly. Never search the current directory or
PATH for the helper. Launch it without a shell or console window, with private
pipes for stdin and stdout. Drain stderr separately. Keep the stdin writer
open for the window's lifetime. Pass each argument separately.

```
maior serve --desktop [--allow-delete] -- <absolute directory>
```

On macOS and Windows, selecting a folder in the app starts the helper with
`--allow-delete`. A single item or a reviewed list still requires one native
confirmation for each operation, including on an SSH host. Launching with
an explicit path from the CLI always omits the flag. Reuse preserves the
original session permissions. Do not pass a token file, a proxy URL, a port,
`--from-runner`, `--confirm-remote` or `--exit-on-eof`.

On Windows the shell may put its top-level window handle in the helper's
environment as `MAIOR_DESKTOP_OWNER_HWND`, an unsigned decimal uintptr value.
Set it only for this child. The helper accepts it only in desktop mode and
checks the owning process against the live parent. The window need not be
visible during startup. Check that the handle still belongs to the same
parent and that the window is visible and enabled before showing a dialog.
If the checks fail, use an unowned system dialog. The value never comes
from the page, a request or a CLI option and cannot answer the question.

## Read events

Stdout is one UTF-8 JSON object per line, terminated by LF. The first object
is one of these two shapes. The URL shown below is illustrative.

```json
{"event":"ready","tree":"l-0123456789abcdef","root_path":"C:/Work","url":"http://127.0.0.1:12345/#token=REDACTED"}
{"event":"reused","tree":"l-0123456789abcdef","root_path":"C:/Work"}
```

* `ready` means the window owns this child and its local server. The first scan
  may still be running. Use the actual root in `root_path` for the title.
  Navigate once to the supplied URL in a private web view.
* `reused` means an existing session received the request. The helper exits
  with code 0. Close an initial provisional window or discard its pending
  replacement. Leave the existing sessions alone.
* A failed start returns nonzero. If no valid event arrives, present the
  failure and close the input pipe. Do not echo raw output or the URL.
* Later `{"event":"focus"}` messages request that the existing window
  come to the front. Return to Disk with the current scan, selection and
  review list intact.

An independent CLI request for an unopened root can still create a
separate window. A folder choice from Home reuses the active window.
Each active local root has its own server.
A normal foreground `serve` retains its browser or headless presentation.

## Boundaries and shutdown

Accept only HTTP on 127.0.0.1 with the exact startup port, no userinfo, and
the embedded page at /. Retain same-origin navigation and fragments. The
page removes its startup fragment. Do not persist web data, log the
fragment, save it in app settings or pass it to another program. Block
downloads, popups, file URLs and host scripting bridges. A separate external
link needs an explicit user action, an allowed HTTP(S) destination and no
session data. Never forward the startup URL externally.

Let the embedded page handle map shortcuts, search, Escape, clipboard and
editing. Keep application quit and close shortcuts native. Only the server
can ask for permanent removal. Its native dialog is the only confirmation,
including for an SSH host. The remote token stays in the server. SSH trees
never enter local CLI discovery.

Cancel Scan uses the page's ordinary action. It leaves the session alive.
On window close, app quit or web view initialization failure, close the
child's stdin and wait for it to clean up. A timeout may terminate only
that child by its retained process handle. Never kill a process by name,
a PID from a registry or another window's server.

## Shared checks

Use a fresh temporary home and two generated folders. Start the shell with
the first path and verify the actual root. Issue `maior open <path> --json
--wait` and check for the same tree and scan, plus focus without reloading.
Open the second folder and verify that closing its window leaves the first
session alive. Cancel the picker and an active scan separately. Exit the
first window and verify that both sessions have disappeared. The test
fixture exercises the same pipe protocol without showing a window.

Run `python tests/desktop/session_fixture.py --cli <installed-maior>` for the
pipe checks. Add `--review` to propose two relative paths from the generated
folder and verify the revision and the files. For the actual window, add
`--driver <platform-test-executable>`.
The window driver opens A as an interactive choice and B as a command-line
path. The fixture checks that a CLI reopen leaves A's permissions intact
and that B remains review-only. It never requests deletion.
The driver inherits the fixture's temporary HOME. It reads JSON lines and
replies with `{"ok":true}` only after observing each requested result. A
failure returns `{"ok":false}`. Never include the page URL in a reply.

| Action | Driver operation |
| --- | --- |
| cancel_picker | Open and cancel a real picker without starting a server. |
| open | Launch the window named by `window` on `root_path` and verify the path. |
| focus | Check that the CLI brought that window to the front. |
| close | Close only the named window. |
| cancel_scan | Start and cancel a rescan of the named window in a test tree. |
| exit | Quit the app, report the outcome and stop. |

For example, the first window request has the shape
`{"action":"open","window":"a","root_path":"C:/Temp/generated-tree"}`.
The test driver owns the windows it opens and closes them on EOF.

Run `node tests/desktop/page.mjs <installed-maior>` with `CHROME` pointing
at a Chrome executable to check the real embedded page in a disposable
headless browser. This checks startup, removal of the credential from the
address, CLI focus without a page reload and reload in the same tab.
