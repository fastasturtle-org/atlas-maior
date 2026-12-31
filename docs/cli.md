# Local sessions

Build the [CLI](../DEVELOPMENT.md#build-and-test) and run it as an ordinary
user. The examples assume the executable is on your PATH. A desktop
window is optional on all three platforms.

```sh
maior open . --json --wait
maior status --json
maior status --tree l-0123456789abcdef --json
```

## Open

`maior open <directory> [--wait] [--timeout SECONDS] [--no-open] [--json]`
opens the exact directory. A relative path starts at the caller's working
directory. Symlinks in the chosen root resolve to its real directory. All
returned paths use forward slashes, including Windows paths such as
`C:/work/project`. A parent and its subfolder can have separate maps.

The first open starts the installed desktop application next to the CLI.
With just the CLI installed, it starts a background server and opens the
browser. Use `--no-open` to skip both the app and the browser. No display is
needed for a headless scan. A background server stops after 15 idle minutes,
counted from the last local command or page request. A running scan or open
SSH tree keeps it alive.

A second open of that root reuses the scan and asks an existing desktop
window for focus. Closing one window stops only its own server. Relaunching
a managed root does not change its server options.

A local `maior serve` normally registers a discoverable session.
`--standalone` and `--exit-on-eof` both skip registration. The latter
stops the server when standard input closes and is used by SSH.
The desktop app uses `--desktop` and registers its session.
See [Desktop sessions](desktop-session.md).

Without `--wait` open can return while the scan is in progress. Waiting
defaults to 300 seconds. A timeout does not cancel the scan.

An example of a successful response follows.

```json
{"schema":"maior.open/1","tree":"l-0123456789abcdef","root_path":"C:/work/project","mode":"desktop","state":"ready","scan_id":17,"revision":42,"review_enabled":true,"delete_enabled":false}
```

The stable local tree id is an opaque string. It identifies a root across
restarts. The scan id names a scan of one instance. A scan id can be null
until the first result is ready. A scan in progress can have a previous
result. Check `state` before using it. `delete_enabled` describes what the
user can do in the page with native confirmation. No session command
can confirm or start a deletion.

## Status

`maior status [--tree ID|ROOT] [--json]` lists only live local sessions
of the current user, ordered by root. The optional selector names one
tree id or its exact root. Status never starts a scan. If one open root
moves, other live sessions remain available. A request for the old
session ID is refused until the original root is back.

Relative names such as `h-project` are folders. To select a folder whose
name is itself a tree ID, include a path component, as in `./h-0123456789`.

```json
{"schema":"maior.status/1","sessions":[{"tree":"l-0123456789abcdef","root_path":"C:/work/project","mode":"desktop","state":"ready","scan_id":17,"revision":42,"review_enabled":true,"delete_enabled":false}]}
```

With no local session, unfiltered status returns an empty `sessions` array
and exits 3. Runner, remote and elevated sessions are excluded. The client
uses an owner-only local channel. On Unix it is a socket in a private
directory. On Windows it is a local named pipe with a user-only access
list. The registry holds no browser tokens. A sandbox that blocks local
IPC may be unable to see a session.

## Propose paths for review

Open the project first. In its working directory, take the id from the
`tree` field above. Replace the example paths with existing folders below
that root. These commands change the shared review list.

```sh
maior set add --tree l-0123456789abcdef --json -- ./build ./out
maior set list --tree l-0123456789abcdef --json
```

The commands work when `review_enabled` is true even if `delete_enabled`
is false. Neither starts a server or a scan. Without `--tree`, a list needs
exactly one live root. An add needs one root containing the whole batch.
If two roots match, select one explicitly.

The caller supplies 1 to 1,000 exact paths. The CLI limits the encoded JSON
request to 1 MB (1,000,000 bytes), before the local session adds its header.
Use `--` before names beginning with a dash. Relative paths start at the CLI
working directory. Use the spelling of the current scan. A parent component
(`..`) is refused. Links are never expanded into the target of a proposal.
An invalid item rejects the entire batch.

The session checks the current scan and review revision. A batch that adds
items changes the list once and adds one Undo step. A batch that changes
nothing returns the same revision. The open map sees a new revision on its
next status check.

The CLI never replays a proposal. Check the outcome before submitting another.

* Success returns the scan ID, the resulting revision and a result for each path.
* `request_not_sent` means the CLI could not deliver the proposal.
  `stale_session` means the owner or root changed. A refusal such as
  `stale_revision` leaves the proposal unapplied. Read the current list
  before deciding what to propose.
* `outcome_unknown` (exit 7) means the CLI sent the proposal but received
  no usable confirmation. The write may already have completed or may still
  finish. The JSON error includes the original `tree` and `scan_id`. Check
  `maior set list --tree ID --json` for the revision and the affected paths.
  A timeout does not cancel the write.

While a local review command is running, `status` and window focus remain
available. A concurrent `set list` or `set add` can return `review_busy`.
Wait for the running command to finish and check the list again.

```json
{"schema":"maior.set.add/1","tree":"l-0123456789abcdef","root_path":"C:/work/project","review_required":true,"scan_id":17,"revision":43,"results":[{"path":"C:/work/project/build","result":"added"},{"path":"C:/work/project/out","result":"added"}]}
```

| Result | Meaning |
| --- | --- |
| added | The item is now marked. |
| present | The item was already marked. |
| inside | A marked ancestor covers the item. |
| excluded | An exclusion protects the item and stays in place. |
| duplicate | The batch named this path more than once. |

`maior set list` returns the [review list](api.md#the-delete-set) with
`schema`, `tree`, `root_path` and the two capabilities. A member can have a
descriptive `rule`. When `hard_links` is true, the amount marked can exceed
the space that removal would free. A paused entry carries `paused_id` and
requires a new decision in the map. An empty list looks like this.

```json
{"schema":"maior.set.list/1","tree":"l-0123456789abcdef","root_path":"C:/work/project","scan_id":17,"revision":42,"review_enabled":true,"delete_enabled":false,"places":0,"present":0,"allocated":0,"files":0,"kept":0,"members":[],"warnings":[]}
```

On Windows, a person can use **Mark anyway…** for certain drive folders
owned by another user or group. Only the local map offers this review.
An agent cannot grant it through `maior set add`. A returned list can
identify such a folder with `owner_reviewed: true`. The identifiers used
to validate the review stay private.

## Errors

JSON mode writes one object on stdout. Clients should accept additional
fields in version 1. Errors include a stable code and readable message.

```json
{"schema":"maior.open/1","error":"not_found","message":"Cannot open this folder."}
```

| Exit | Meaning |
| --- | --- |
| 0 | Success |
| 1 | Launch, scan or server failure, undelivered request or busy review |
| 2 | Invalid arguments or ambiguous selection |
| 3 | No matching local session |
| 4 | Missing folder or path |
| 5 | Scan not ready, cancelled or timed out |
| 6 | Access refused or session changed |
| 7 | Proposal sent, outcome unknown. Check the review list. |

## Scan diagnostics

The desktop and CLI use the regular directory walk by default.
Only a local `maior scan --reader mft` or `maior serve --reader mft`
can request the [Windows file-table reader](windows-desktop.md#scan-a-local-ntfs-drive).
For a new server the choice applies to the first scan only.

`maior scan --diagnostics` prints one JSON object with timings, counts
and byte totals. It skips the normal summary, including paths, child
names, largest files, mount warnings and individual errors. Adding
`--json` gives the same report. Ordinary `scan --json` is unchanged and
can contain private paths.

To compare two readers for a fixed local NTFS volume, run each command
as an ordinary user. Use the same folder and file mode. The trailing
slash in the drive root matters.

```powershell
maior scan --diagnostics --reader walk --files 1 -- 'C:/'
maior scan --diagnostics --reader mft --no-mft-timeout --files 1 -- 'C:/'
```

`--files 1` collects file records as a desktop scan does. Diagnostics
skip the top-file report. These commands start fresh scans without
the app preview cache. Windows can still cache metadata between runs.
The second command asks Windows for approval for a separate, single-use
reader. Only `scan --diagnostics --reader mft` accepts
`--no-mft-timeout`. It removes the scan deadline after setup.
The normal access checks and cancellation remain in place.

Check `requested_reader`, `reader` and `fallback` first. Only a result with
`reader` set to `mft` measures a completed MFT scan. A fallback reports
the reason and includes the time of both attempts.

| Fields | Meaning |
| --- | --- |
| `elapsed_ms`, `approval_ms`, `active_ms` | Total scan time, time waiting for Windows approval, and time with that wait removed |
| `mft_ms`, `walk_ms` | MFT attempt excluding approval, and ordinary walk, including any fallback |
| `stage`, `table_ms`, `index_ms`, `scope_ms` | MFT stage and time spent reading the table, reconciling live entries and checking and transferring visible folders |
| `table_layout` | Simple table, resident or external attribute list, or the layout check that failed. No record numbers or device addresses. |
| `indexed_dirs`, `listed_dirs`, `denied_dirs` | Directory counts for the MFT attempt |
| `listing_reasons`, `multiple_reasons` | Counts by reason and number of live listings with more than one observed reason (MFT request only) |
| `listing_ms`, `listing_entries` | Time reading those directories within `scope_ms` and number of entries returned (MFT request only) |
| `no_mft_timeout`, `threads` | Whether the diagnostic deadline was lifted and, for an ordinary walk, its worker count |
| `root`, `error_count` | File count, subdirectory count, allocated and logical bytes, and number of scan errors |
| `system_slept`, `peak_memory_bytes` | Discard timings if the system slept. Peak memory, when available, covers the CLI process alone. |

The stage timings are part of the MFT time. Do not add them to the
total. Use the report from a successful scan (exit 0). An inaccessible
root returns `{"error":"scan_failed"}` and exit 1. Invalid diagnostic
options return `{"error":"usage"}` and exit 2.

### Why a directory needed a live listing

The reader checks access to each directory. It can use the catalogue for
some directories and ask Windows to list the children of others. For a
completed MFT scan, divide `listed_dirs` by `indexed_dirs + listed_dirs`
to get the share of accessible directories listed. The root is included.
Denied directories and any subsequent ordinary walk contribute no reasons.

`listing_reasons` omits unused keys. Each key has three directory counts.
`any` includes all directories with this reason, `only` counts those where
it was the sole reason observed, and `primary` assigns each listing to the
first observed reason in the order below. Only `primary` adds up to
`listed_dirs`. Each listing contributes its `entries` and `listing_ms`
once, to its primary reason. The time covers reading and building the
child list. Opening the directory, sorting and sending the list are
outside this timer.

| Reasons in priority order | Check |
| --- | --- |
| `dir_attribute_list`, `dir_reparse` | The directory record has an attribute list or a reparse point. |
| `child_attribute_list`, `child_extension`, `child_reparse` | A child has an attribute list, uses an extension record or is a reparse point. |
| `multiple_names` | A record has multiple names after skipping DOS-only names. |
| `dos_alias` | A record with link count two has one Win32 name and one DOS name under the same parent. |
| `other_link_count` | Another record with a link count above one and a single non-DOS name. |
| `incomplete_child` | A child lacks a required data stream, sequence or modification time. |
| `missing_row`, `usn_missing`, `usn_changed` | A live entry lacks a catalogue row or a positive update sequence number (USN), or its USN differs. |
| `id_changed`, `parent_changed`, `type_changed`, `name_changed` | A live entry disagrees with the catalogue on identity, parent, type or name. |
| `folder_identity`, `folder_modified` | The open directory cannot be matched to the record generation or modification time. |
| `unconfirmed_row`, `row_parent`, `row_limit`, `invalid_name` | An indexed child lacks confirmation, has a different parent, exceeds the child limit or cannot be represented safely. |

These are checks reached during the scan. A stale directory identity
discards the old record's reasons. A directory rejected before child
conversion skips the remaining checks. Removing one condition could
expose another, so the counts alone cannot predict a speedup.
