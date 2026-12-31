# Atlas Maior web UI

The browser and native windows show the same TypeScript and Canvas 2D
interface. The C++ server supplies the tree, rectangle layout, names,
sizes and review state. The browser handles drawing and interaction.

## Commands

Use Node.js and pnpm. Run these commands in `web/`.

```sh
pnpm install --frozen-lockfile
pnpm test
pnpm typecheck
pnpm build
pnpm dev
```

Open the local address printed by Vite with `/?token=dev` to use a generated
tree. Stop the development server with Ctrl+C. The token in this example
selects a fixture. Never put a real session credential in a public URL,
test report or screenshot.

A standalone `pnpm build` writes `dist/`. The [CMake build](../DEVELOPMENT.md#build-and-test)
normally builds the UI inside the build tree and embeds it in the CLI.
To reuse an existing build, configure CMake with
`-DMAIOR_WEB_DIST=/absolute/path/to/web/dist`.

### Mock scenarios

Each token selects a separate mock server. Visit `/?token=first-map` for a
sample media library. [The scenario definitions](mock/scenarios.ts) list
the available trees. With the mock server running, `GET /__mock/scenarios`
lists them and `POST /__mock/reset` resets their state. The mock API and
these routes are development tools.

| Scenario | What to try |
| --- | --- |
| `first-scan-short`, `first-scan-shape-short` | Watch the first map appear with and without a saved preview. |
| `first-scan-live-fast`, `rescan-live-fast` | Compare a live scan with the final map. |
| `partial-windows`, `partial-linux`, `partial-mac` | Read about skipped paths and retry the scan. |
| `review-only`, `delete-off` | Compare the available actions when permissions differ. |
| `delete-cancel`, `delete-partial` | Exercise a cancelled removal or a partial result. |
| `delete-log-error` | Check the removal result and the warning when the deletion log cannot be written. |
| `drive-marks`, `drive-review-only`, `drive-protected` | Check Windows ownership, explicit review and a protected item without a review offer. |
| `named-places-dense`, `long-names`, `hostile-names` | Inspect overlapping labels, path length and unusual characters. |
| `ssh-local`, `ssh-missing` | Open the simulated host picker and handle a missing remote helper. |
| `ssh-sheets`, `ssh-mount` | Switch between five maps with separate marks, or add a skipped mount to a remote root. |

Use `PORT` to select a port. A busy port fails the launch.
`MOCK_SCENARIO` sets the initial state for `dev`. Other inputs include
`MOCK_NODES`, `MOCK_SPREAD`, `MOCK_SCAN_MS` and `MOCK_ROOT`.
For slower replies append `+slow` to a scenario token. The suffix `+x4`
accelerates a simulated scan by a factor of four.

### Connect to a local build

Launch `maior serve --no-open` on a disposable directory. Set
`MAIOR_API=http://127.0.0.1:<port>` to the server's origin before starting
Vite. The development proxy forwards `/api` requests and sets the upstream
Host and Origin. Open the Vite address with the startup fragment from
the local map. Clear the variable before using mock scenarios again.
Keep both processes local and stop them after the test.

## Finding your way around the disk

The scanned folder stays in the header. Select its path to return to the
start. The parent button and `../` row move up a folder. The footer follows
the pointer while the side panel continues to describe the selection.
When the pointer leaves the map and its list, the footer returns to the
selection or current folder.

**Home** opens above the active map. The scan can finish in the background.
Escape returns to the previous sheet with its zoom, selection and review
list intact. A desktop window can replace the map with another root and
restore that root's marks. A plain browser stays within the served scan.
See [Desktop sessions](../docs/desktop-session.md#return-to-home).

### An incomplete first scan

**Partial map** shows the read error count and a limited sample of paths.
Folders skipped at filesystem boundaries have a separate count. If the
first scan fails, choose **Folder access** for guidance or **Rescan** to
try again. The scanner determines the path format and file manager label.
The browser's platform determines keyboard shortcuts.

## Scan progress

The server supplies counts and, when available, an estimate of the number
of items. The estimate can use an earlier scan of the same root or the
volume's used file nodes. Stop cancels the scan while leaving the session
open. A cancelled rescan keeps the last completed map.

### The pale map of the last scan

The client can draw a saved layout while the first scan runs. The preview
does not accept input. Its block IDs identify only preview rectangles.
The scanner can recover names from disk. **Forget the last scan** clears
the saved preview for the active root.

### The live map of the scan

The live view uses the scan's map revision to request updated cells. The
finished map uses the same frame and controls. See [the API](../docs/api.md#endpoints)
for `status`, `shape`, `scan/map` and `scan/folder`.

## Place and Age

**Place** groups blocks by folder. The renderer uses related colours for
nested folders and prefers distinct colours for neighbours. **Age** uses
the latest change within each block. Point to a swatch to check the time
range or click to focus it. Empty space on the volume appears in the disk
bar together with used space inside and outside the current view.

### Names and the index

**On this map** lists printed names with sizes and shares. Children are
indented beneath a visible ancestor. Their sizes contribute to the parent
total. Hiding the lettering leaves the list available. Use **Find →
Browse all items in this folder** for the complete child list.

### Rules

Ordinary files and folders keep their names. [Recognition rules](../docs/rules.md)
can add explanations or supply a caption for an opaque name such as a
cache hash. The underlying path stays visible. **Find → Show recognized
items** groups matches by tool or application. Nested matches can overlap.
**Manage rules** changes which descriptions are shown. **Reload rules**
reads the current files. Both preserve the review list.

## Keys and pointer actions

Use Cmd on macOS and Ctrl elsewhere for `Mod`. The shortcut definitions
are in [keys.ts](src/views/keys.ts). Text fields and focused lists handle
their own input.

| Key | Action |
| --- | --- |
| `H`, `1`, `2` | Open Home, Disk or To delete. |
| `Mod+K` | Find an item or run a command. |
| `Left` or `Alt+Up` | Move to a parent. |
| `Up` and `Down` | Widen the selection to an ancestor or return along its trail. |
| `Right` | Go one level deeper toward the target. |
| `Enter` | Open the selected folder or the folder containing the selected file. |
| `R`, `C` | Reveal in the local file manager where available, or copy the path. |
| `Shift+R` | Rescan. |
| `P`, `T`, `A`, `L` | Toggle the panel, theme, colour mode or map lettering. |
| `M` | Mark, unmark or exclude the target, or ask to review an eligible Windows folder. |
| `Mod+Z` | Undo the last review edit. |
| `Mod+Backspace` | Request immediate removal when available. The system asks for confirmation. |
| `Escape` | Close the current overlay, return from Home or clear the selection. |

Click to select. Double-click to enter a folder. Ctrl or Cmd with the
wheel zooms around the pointer up to 16×. Drag a zoomed map to pan.
Use **Reset** next to the path to return to the full extent.

### Folders above a block

Right-click a map block or long-press it on a touch screen. Each folder
in the chain has a row. A parent and its only child can fill the same
rectangle. The menu's labelled actions target the clicked item. A row's
own action affects that row. The focused row also receives its shortcuts.
Use the copy button beside a row to copy that folder's full path.

### Search

**Find** combines commands, immediate children and matching names in
the scan. Search across the scan starts at two characters. Opening a
file result shows its parent and selects the file. The client discards
responses to superseded queries.

## To delete

When review is enabled, `M` on the map gives a selection priority over
the item under the pointer. Within a marked folder, exclude an item to
keep it and the directories leading to it. **To delete** shows the review
list and warnings. Review edits can be undone. Permanent removal cannot.

On a local Windows drive, an eligible folder belonging to another user or
group can offer **Mark anyway…**. Pressing `M` with that folder selected
opens a separate review with Cancel focused. Only an explicit confirmation
adds the folder to the list. The [Windows guide](../docs/windows-desktop.md)
describes the restrictions.

The server checks the displayed scan and list revision before accepting
a removal request. A stale list must be reviewed again. On a
removal-enabled map a native dialog asks for final confirmation. Use
generated fixtures to test these paths. See [permissions and saved data](../docs/permissions.md).

If Atlas Maior cannot write to the deletion log, the map shows a warning
alongside the result of the removal. The warning stays through rescans
until you dismiss it or start another removal. Dismissing it only closes
the message.

## SSH hosts

**SSH** and **Find → Open SSH host…** accept a host alias and optional path.
Each local or remote source has its own **Disk** and **To delete** sheets.
On phones, the source picker sits next to the sheet buttons. Switching
sources loads a fresh page for that tree. Back and Forward keep their own
addresses. The tab can restore a folder by its map instance, scan and node
IDs. Selections and pending actions never carry over to another source.
**Back to this computer** leaves the connection available. **Close** ends
the selected connection.
For transport, installation and troubleshooting, see [remote use over SSH](../docs/remote.md).

## Security

The production page removes the startup credential from the URL fragment
and stores it in the tab's session storage for reloads. Calls send it in
`X-Maior-Token`. A forbidden session clears the map, results, route,
dialogs and token. A temporary outage preserves the map and retries.
An unavailable removal capability leaves the session open.

The production build enforces a Content Security Policy. File names
are rendered as text. Use a disposable folder for integration checks.
Never include a live startup URL or a real map in a report.

## Layout by window size

| Window | Panel |
| --- | --- |
| Under 700 px wide | Bottom sheet with peek, half and full positions. |
| At least 700 px wide and either under 1200 px wide or under 480 px high | Drawer over the map. |
| At least 1200 px wide and 480 px high | Resizable dock on the right. |

The window size also controls label placement. Hover, hit testing and the
index use the visible rectangles. The renderer keeps the previous map on
screen while the next layout loads. Discard late results after navigation.

## Layout of the code

| Folder | Responsibility |
| --- | --- |
| [`src/api`](src/api/) | Typed client, credentials, per-scan node cache and response decoding. |
| [`src/app`](src/app/) | Navigation, polling, review edits, search, host sessions and build changes. |
| [`src/model`](src/model/) | Layout arrays, visible names, camera, review state and keyboard targets. |
| [`src/state`](src/state/) | Application state, subscriptions and URL routing. |
| [`src/views`](src/views/) | Map, controls, lists, menus, focus handling and dialogs. |
| [`src/render`](src/render/), [`src/hit`](src/hit/) | Canvas drawing, seams, labels and pointer targets. |
| [`src/colors`](src/colors/), [`src/theme`](src/theme/), [`src/styles`](src/styles/) | Colour calculation, theme inputs and responsive layout. |
| [`src/format`](src/format/) | Sizes, dates, path presentation and safe display of names. |

## Browser checks

Install Chrome or set `CHROME` to a compatible executable. These checks
run independently of Vitest. By default the runner starts a local Vite
server with generated data and an isolated browser profile.

```sh
pnpm e2e
node e2e/run.mjs home drive-marks drive-review
node e2e/run.mjs layout zoom nav matches --out ../build/map-checks
node e2e/run.mjs --help
```

The runner writes screenshots, individual results and `report.json` under
`--out` or a new temporary directory. Use `--headed` for a visible browser.
Each check has a 300-second timeout, adjustable with `--timeout <seconds>`.
A test failure exits with code 1. A timeout exits with code 124.

Use `node e2e/run.mjs firstmap --out ../build/first-run` to generate a
sample map from test data. The optional `shots` and `styles` checks record
screenshots or computed styles. `node e2e/stylediff.mjs <before> <after>`
compares two recorded styles files.

## Performance

Use `pnpm perf --url "<local test URL>"` only with a disposable test
server on a trusted machine. The URL can appear in the process list.
The performance runner measures resizing, panel dragging, pointer
movement, navigation and label placement. Options include `--dpr 1,2`,
`--labels on,off`, `--only a,c` and `--out report.md`. Treat the results
as private until checked for paths and other identifying details.
