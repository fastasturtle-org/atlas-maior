# Map server API, version 1

`maior serve` starts an HTTP/1.1 server on `127.0.0.1`. The system chooses a
port unless you set `--port`. Requests use GET for reads and POST for
actions. Pass parameters in the query string. Responses use UTF-8 JSON.
Examples containing `..` or vertical bars describe response shapes and
alternatives. Paths and credentials in examples are illustrative.

## Error codes

Errors include `error` and `message`. A stale scan also returns the current
`scan_id`. See the [route table](../src/api/api.cpp) for available methods.

- Data routes include `node`, `children`, `treemap`, `resolve`, `breakdown` and `search`.
- Set routes include `set` and all paths below `set/`. The local Windows
  `set/mark-drive-folder` route also uses the errors listed for `set/add`.
- Rules routes cover `rules` and the paths below `rules/`.

| `error` | Status | Meaning | Routes |
|---|---|---|---|
| `bad_parameter` | 400 | a parameter is missing, not a number, out of range, or of a wrong kind (`path` not absolute, `q` not 2 to 256 bytes, unknown `metric` or places parameter) | every route with parameters |
| `forbidden` | 403 | wrong or missing token, `Host` or `Origin` | every request, also the page |
| `delete_off` | 403 | this action needs review or delete permission | `delete` (both methods), set routes, `treemap` with `set=1` |
| `not_found` | 404 | no such route, node, path, place, kept item, rule or entry | any `/api/` path; `scan/mount`, `node`, `children`, `treemap`, `breakdown`, `reveal`, `delete`, `set/add`, `set/keep`, `rules` and `rules/groups` with `id`, `rules/places` (node); `resolve` (path); `set/remove`, `set/unkeep` (entry); `rules/rule` (rule) |
| `no_rules` | 404 | the server has no rules | rules routes and `treemap` with `places=1` |
| `method_not_allowed` | 405 | the route exists for another method; the page takes only GET and HEAD | any path |
| `stale_scan` | 409 | `scan` is not the current ready scan; `scan_id` is the current one | data routes with `scan`, rule listings with `scan`, `scan/mount`, `reveal`, `delete`, `set/add`, `set/keep`, `set/delete` |
| `scan_running` | 409 | a scan runs or a mount is being added | `rescan`, `scan/mount`, `delete` (POST), `set/delete` (POST); `set/add`, `set/keep`, `set/remove`, `set/unkeep`, `set/clear`, `set/undo` while replacing the ready tree |
| `no_shape` | 404 | the server keeps no shape of the last scan | `shape` |
| `no_scan_map` | 404 | no scan with a live map runs | `scan/map`, `scan/folder` |
| `not_read` | 404 | the item is not a folder that the walk has read all of | `scan/folder` |
| `too_large` | 413 | the folder has more than 200,000 files and folders: no inner map | `scan/folder` |
| `forget_failed` | 500 | cannot remove the saved scan | `cache/forget` |
| `not_mount` | 409 | the node is not a skipped mount in the ready tree | `scan/mount` |
| `protected_mount` | 409 | the selected mount is reserved for the system | `scan/mount` |
| `no_scan` | 409 | no scan runs | `scan/cancel` |
| `delete_running` | 409 | a delete runs | `rescan`, `scan/mount`, `delete` (POST), `set/delete` (POST), `set/add`, `set/keep`, `set/remove`, `set/unkeep`, `set/clear`, `set/undo` |
| `protected` | 409 | the item is protected and cannot be deleted | `delete` (POST), `set/add`, `set/delete` (POST) |
| `changed` | 409 | the item is not on disk as the tree has it, or cannot be opened for delete | `delete` (POST), `set/add` |
| `not_in_set` | 409 | the item to keep is not inside a place of the set | `set/keep` |
| `set_full` | 409 | the set or its state file is full | set edits |
| `set_empty` | 409 | no place of the set is in the tree | `set/delete` (POST) |
| `stale_revision` | 409 | the displayed revision is out of date | set edits, `set/delete` (POST) |
| `set_unavailable` | 503 | the server could not read or save the review list | set routes |
| `nothing_to_undo` | 409 | no change of the set is kept for undo | `set/undo` |
| `rules_pending` | 409 | the rules have not matched the current tree yet; try again soon | `rules/places` |
| `write_failed` | 500 | the settings file could not be locked, read or updated | `rules/rule` |
| `reveal_failed` | 500 | The file manager could not show the item. | `reveal` |
| `not_supported` | 501 | Reveal is unavailable on Linux and for host trees. A server started with `--exit-on-eof` opens no hosts. Windows skips reparse points. | `scan/mount`, `reveal`, `trees/<id>/reveal`, `sources/open` |
| `not_ready` | 503 | the first scan has not finished | data routes, `scan/mount`, `reveal`, `delete` (POST), `set/add`, `set/keep`, `set/delete` (POST), `rules` or `rules/groups` with `id` or `scan`, `rules/places` |
| `busy` | 503 | 4 inner maps are being laid out; the header `Retry-After: 1` | `scan/folder` |
| `bad_host` | 400 | the host is not 1 to 255 of `A-Z a-z 0-9 . _ : @ -`, has two `@` or starts with `-` | `sources/open` |
| `no_tree` | 404 | no open host tree has this id | `trees/<id>/…`, `sources/close` |
| `too_many` | 409 | 4 hosts are open | `sources/open` |
| `connected` | 409 | the host is connecting or connected; only a failed host, or one that waits to try again, can connect again | `trees/<id>/reconnect` |
| `open_failed` | 500 | the server has no home folder, or no private folder for the socket | `sources/open` |
| `remote_down` | 502 | the host is not connected, or the connection closed | tree routes of a host |
| `remote_timeout` | 502 | the host gave no answer in 30 s | tree routes of a host |
| `remote_bad_answer` | 502 | the host answered with another type than JSON, or more than 64 MiB | tree routes of a host |

A path that is not under `/api/` and is not a file of the page answers 404
with the plain text `not found`, not JSON.

## Access

- At start the server makes a random 256-bit token and prints
  `http://127.0.0.1:<port>/#token=<token>`. The fragment stays out of the initial HTTP request.
  With `--token-file <FILE>` the
  token comes from the file; if there is no file, the server writes a new token
  to it with mode 0600. A token from a file has 32 to 256 letters, digits, `-`
  or `_`, and the file must not be open to other users.
- Each `/api/` request needs the header `X-Maior-Token: <token>`; else 403.
- `Host` must be `127.0.0.1:<port>` or `localhost:<port>`; else 403. An
  `Origin` header, if present, must be `http://127.0.0.1:<port>` or
  `http://localhost:<port>`; else 403. These two checks apply to every path.
- With `--public-url <URL>` (a local proxy in front of the server, such as
  `http://maior.localhost:1355`), the `Host` and `Origin` of that URL are
  accepted too, and the printed URL starts with it. The URL is only a scheme
  (`http` or `https`), a host and a port. Without the option no other host is
  accepted.
- The static files need no token and hold no scan data. The response CSP
  restricts scripts, styles and connections to the same origin. It prevents
  framing, base changes and form submission. The UI sends the token in
  the API header, so a trusted proxy should also keep this header out of logs.

## Common rules

- The home folder (`$HOME` below, `~` in rules and in the dialog) is one
  folder for the rule files, the settings, the state files and the
  protection: `$HOME` when it is an absolute path without an empty, `.` or
  `..` part, else the home of the user database. The home of the user
  database and its `Library` stay protected also when `$HOME` names another
  folder. On Windows `$HOME` counts only with a drive (`C:/Users/demo`); else
  the home is the profile folder.
- Paths use `/` on every system. On Windows a path starts with its drive:
  `C:/Users/demo`; `resolve` takes such a path, not one with `\`.

- Node ids are integers, valid inside one scan only. The root is 0. Each data
  response has `scan_id`.
- A data request may send `scan=<scan_id>`. If that is not the current ready
  scan: 409 `{"error":"stale_scan","message":..,"scan_id":<current>}`.
- Errors: `{"error":"<code>","message":"<text>"}`.
- The routes are one fixed table (`Api::routes()`): a path that is not in it
  gets 404, a known path with another method gets 405. Nothing else runs.

The codes are in the table "Error codes" at the top of this file.

- Limits: `limit` 0..1000, `max_rects` 1..100000, `w` and `h` 1..16384,
  `min_px` 0..16384, `label_w` and `label_h` 0..16384, `collapse`, `places` and `entities` 0
  or 1.
  Numbers are plain decimals (`w` and `h` may have a fraction).
- Sizes are bytes. `allocated` is the space on disk (hard links count once,
  at the link with the first path; the other links have size 0), `logical` the
  file length. On macOS, distinct files in the scan with the same confirmed
  full APFS data stream divide its allocated bytes equally. The lowest file
  IDs receive any remainder one byte at a time. Other forks count separately.
  Partial clones may still share blocks. The totals do not predict free space
  after deletion.
- `metric` (treemap and children) is `allocated` (default), `logical` or
  `files`: the number of files in the subtree, where a file counts 1.
- `kind`: 0 file, 1 directory, 2 "other" (small items of one directory joined
  into one block; treemap only).
- Times are whole seconds since the Unix epoch (UTC), or `null` when the scan
  could not get them. `created` is the birth time of the file or directory.
  `modified` of a file is its modification time; of a directory, the newest
  modification time of all files in its subtree, at any depth (files without a
  time do not count). A directory without such a file has its own
  modification time. A time before 1970 is 0; the largest time is
  4294967294 (year 2106). A file time more than one day after the start of
  the scan does not count for its directories (the file keeps it).
- Age class: the age is the scan finish time (`finished_unix_ms` of `status`)
  minus `modified`. Class 0 is under 7 days, 1 under 30 days, 2 under 182
  days, 3 under 365 days, 4 under 1095 days, 5 for 1095 days or more; an age
  on a step is in the older class. A time after the scan end is class 0; no
  time is -1. The finish time of a tree stays after a delete, so the classes
  of one tree never change.

## Endpoints

`GET /api/v1/status`

A local `maior serve --reader mft` request adds `ready.reader`
(`mft` or `walk`) and `ready.fallback` (null or a short reason code) to
the first completed map. For ordinary launches and subsequent rescans the
fields may be absent. The map uses the reader that actually finished.
HTTP cannot request elevation or change reader selection.

```
{"state":"scanning"|"ready"|"failed"|"cancelled","root_path":"/Users/demo",
 "system":"macOS"|"Windows"|"Linux","scan_id":7|null,
 "scanning":{"files":..,"dirs":..,"allocated":..,"elapsed_ms":..,
             "expected":{"items":..,"source":"last_scan"|"volume"}|null,
             "map":{"revision":..,"final":false}|null}|null,
 "ready":{"files":..,"dirs":..,"allocated":..,"logical":..,"errors":..,
          "elapsed_ms":..,"finished_unix_ms":..,
          "not_entered":{"count":..,"items":[{"id":..,"path":".."}]},
          "read_errors":[{"path":"..","kind":"read_dir"|"entry","denied":true|false}]}|null,
 "error":"<text>"|null,"cancelled":false,
 "volume":{"total":..,"free":..}|null,
 "build":"0f3a9c21d84be706",
 "reveal_enabled":true,"delete_enabled":false,"review_enabled":true,"delete_state":"idle",
 "set":{"revision":..,"places":..}|null,"set_delete_state":"idle",
 "rules":{"revision":..,"state":"matching"|"ready","errors":0}|null,
 "shape":{"finished_unix_ms":..,"named":true}|null,"last_scan_saved":true,
 "ssh_sources":true}
```

`ssh_sources` is true when the server can open SSH hosts (`sources/open`)
on macOS, Linux and Windows. A server started with `--exit-on-eof` (the
host end of `maior ssh` or of another server) reports false. A local
build without a bundled Linux helper also reports `ssh_bundle_missing`
as true so the page can explain the disabled control.

`build` is the id of the page files built into the server: 16 hex digits of
FNV-1a over each file's path and bytes, computed once at start. The same
binary gives the same id in every start; other page files give another id
(without the web UI, the placeholder page gives its own). The page keeps the
first `build` it sees and reloads itself once when a later answer has another.

`scanning.expected` is how many items (files + dirs) the running scan will
likely count, or null. The first source, `last_scan`, uses counts for the same
root from the tree in memory, the saved shape or
`$HOME/.local/state/maior/scans.json`. The fallback, `volume`, uses the file
nodes in use on the volume (`f_files - f_ffree` from `statfs`) only when the
root is a mount point. For `/` it also counts `/System/Volumes/Data`. The volume count is
a little high (about 9 % on a whole-disk scan). It is null in the first moment
of a scan, before the server has read its sources.

After each finished scan in the original scope the server tries to save the root, counts and
finish time for the 50 newest roots in `scans.json` (mode 0600, directory
0700 on POSIX). It skips this update if another writer holds the lock for
250 ms. A broken or untrusted estimates file is ignored and can be
replaced without following links.

`system` identifies the machine that reads the tree. For a remote tree this
is the host system. File manager actions also require `reveal_enabled`.
API paths keep forward slashes. The UI displays Windows paths with backslashes.

`ready.shared_clones` is true when the scan divided shared data between
full APFS clones. Older servers and scans without such groups omit it.

`ready.errors` counts all read errors. Optional `ready.access_denied` counts
permission failures across the entire scan, including paths outside the sample.
Optional `ready.read_errors` gives
the first complete paths in path order, up to 20 entries and 4,096 bytes
of UTF-8 paths in total. The sample ends before a path that would overflow
either limit. An empty sample is omitted. A `read_dir` error means a
directory listing failed, possibly partway through. An `entry` error
means the scanner could not read an item's metadata. `denied` is true for
permission errors. A failed rescan leaves the previous ready sample intact.
This sample stays with the ready scan in memory. It is absent from the
saved preview and from the agent's session status.

`ready.not_entered` lists the folders of the tree that are mount points of
another file system that the scan did not enter:
`count` of all, and `items` with the node id and path of the first 100, sorted
by path. Such a folder is in the tree as an empty folder (size 0, no
children), with `"not_entered":true` in `node` and `children`.

Optional `ready.crossed_mounts` is a list of `{"path":"/home/me/work","allocated":1234}`
for mounts entered through `--cross` or `scan/mount`. The server omits it when
no mount was entered. Each size includes the entire subtree. When the list
contains nested mounts, count only the outermost ones when summing their
sizes. The combined map can be larger than the disk that holds the root.

`volume` is the volume that holds the root path (`statfs`), read at each
request: `total` bytes and `free` bytes that the user of the server can use
(blocks free for non-root users). It is null until a tree is ready, and when
the call fails.

`reveal_enabled` is false on Linux. Its `reveal` endpoint answers 501.
On Windows it is true: `reveal` opens Explorer.
`delete_enabled` requires `--allow-delete`. `review_enabled` allows reading and
editing marks. A local session may allow review while delete is off. Both
flags are false while a rescan shows the old map as a picture.
`delete_state` is the state of the last delete: `idle` (none since the start),
`confirming`, `removing`, `done`, `cancelled` or `failed`. `set` holds
the revision and number of places in the review list. It is null on a
server with no review capability. `set_delete_state` is the state of the last delete of
the set, with the same values. `rules` is null on a server without rules; its
`revision` changes with every new result and every change of the rule files or
the settings, `errors` counts the load errors (see the rules below).

`shape` is there while the server keeps the shape of the last scan for the
pale map of its first scan: from the start until its first tree is ready, or
until `cache/forget`. `finished_unix_ms` is the time of that scan; `named` is
true once the guided pass has ended (the names of `shape` then come with the
next request). `last_scan_saved` is true when the server read or wrote a
shape file of its key and did not forget it. Treat scan ids as opaque
integers, even across a server restart.

`map_instance` is an opaque public identifier of the serving map. A new
helper gets a new identifier even when it uses the same port, token and
build. The page echoes the value from status as a `map_instance` query
parameter on requests to that map. A mismatch returns 409 `map_replaced`
before the action runs. A mismatch on a deletion POST means that request
was refused. A mismatch on a later GET cannot establish what the old
helper did. Show an unknown outcome and ask the user to rescan.
Discard the old view and read status again. Never replay an interrupted
action. For an SSH map the remote helper
checks its own identifier. Host management stays local. This check is
independent of authentication and is optional for clients of older APIs.

`GET /api/v1/shape?w=1600&h=900&label_w=60&label_h=18`

```
{"finished_unix_ms":..,"w":1600,"h":900,
 "rects":[[id,parent_id,depth,kind,-1,x,y,w,h,-1],...],
 "labels":{"3":"Library"}}
```

- The shape of the last scan, squarified in the `w` x `h` box as `treemap`
  (the same rect format, edges rounded the same way). The server lays it
  out: the page has no layout code.
- `id` is the index of a block of the shape, never a node id: no other
  route takes it. The first rect is block 0, the root, `parent_id` -1; a
  folder comes before its children. `kind` is 0 file, 1 folder; group and
  age are always -1.
- The part of a folder that the shape does not keep stays empty. A block
  under 2 px on a side is left out with its children.
- `labels`: only the names that the guided pass found, for rects of at least
  `label_w` x `label_h` (as `treemap`; none without both parameters).
- 404 `no_shape` when the server keeps no shape (none read, its first tree
  is ready, or it was forgotten). It works while no tree is ready.

The shape file (`~/.cache/maior/last-scan/<key>.shape`, mode 0600 in a 0700
folder): an 80-byte header (magic `DIRSHAPE`, version 1, block count, key,
128-bit salt, files, folders, total size, scan time, FNV-1a checksum) and
24-byte blocks (SipHash-2-4 of the path below the root keyed with the salt,
or 0 inside a protected folder; size; parent index; kind). At most 1 MB:
43,687 blocks, the largest of the tree. The key is FNV-1a of the runner flag,
the root and the `--cross` paths. See [saved data](permissions.md#saved-data).

`GET /api/v1/scan/map`

```
{"revision":3,"final":false,"before":true,"total":null,
 "cells":[{"id":12,"parent":0,"kind":1,"size":..,"counted":..,"state":1,"count":340,"group":-1,"name":"Users"},
          {"id":67108871,"parent":12,"kind":1,"size":..,"counted":..,"state":1,"count":12,"group":-1},
          {"id":-14,"parent":12,"kind":2,"size":..,"counted":..,"state":1,"count":3,"group":-1},..]}
```

- The live map of the running scan (change `add-live-scan-map`): the cells of
  the scan at any depth, a parent before its children, no layout. The page lays
  them out. It is a picture: `id` is a cell of this scan, never a node id; no
  other route but `scan/folder` takes it.
- `before`: the cells come from a tree before (the shape of the last scan, or of
  the ready tree in a rescan); false in a first run. The page lays out the top
  cells by their sizes then, and by the entry counts of the quick pass else.
- A cell is a folder (`kind` 1), a file (0) or the rest of a folder (2). A split
  folder has cells as children; the others are leaves. `parent` is 0 for a top
  cell.
- Which folders are split: with a tree before (the shape of the last scan in the
  first scan, the shape of the ready tree in a rescan), its blocks from the
  root, largest first, while a block is at least 1/150 of the root, up to 1,500
  cells and 199 children of a folder (the largest; files too). In a first run,
  the root and the top folders, and a folder of depth 2 to 4 whose listing is a
  chain link (a folder and at most 4 entries) or rich in folders (at least 4,
  and at least a quarter of its entries), with at most 199 folders and while
  they take at most a quarter of the tracks left (8,192 in all). Cells reach
  depth 5 then.
- With a tree before, the walk reads the folder cells with the largest old size
  first, at any depth (change `walk-largest-first`), so the large cells get
  their ink early; below the cells the order is that of the file system.
- `id`: with a tree before, the index of the cell's block in it; else a new id
  from 67,108,864 (2^26) on. Ids stay for the scan. The rest of a folder is one
  cell with the id -2 minus the folder's id (-2 for the root): its own files and
  its folders without a cell (with a tree before, a folder new since then).
- At most 40 top cells and 200 children of a folder, the largest; the rest in
  the rest cell, which comes last among them.
- `size`: the old size until the walk is in the cell, then the larger of the old
  size and `counted`, and the real total once read. `counted`: the bytes the
  walk found below it so far; a folder counts when its listing is read, so a
  cell counts by parts before all of it is read. `state`: 0 not reached, 1 its
  listing is read, 2 all of it is read (a file: its folder is listed).
  `count`: entries the quick pass of a first run found (a top folder: its own
  and those of its folders; a second-level folder: its own), else the entries
  of its own listing once read, else 0; for a rest, its entries without a cell.
  `group`: the file group of a file, -1 for a folder and a rest. `name`: top
  cells only.
- Files are cells only with a tree before (the files among the cells, the 200
  largest of each split folder that the walk saw) and in the root of a first
  run; other files are in the rest of their folder.
- The top cells come from the root listing of the walk, which is in at once;
  before it, from the tree before (no names) or from the quick pass. The
  children of a split folder are those of the tree before until the walk lists
  it, then those of its listing; a cell of the tree before that a listed folder
  no longer has is gone.
- A file with more than one link has size 0 while the walk runs, as in the
  counters of its folder.
- `final`: the walk has ended and the sizes are those of the scan result (hard
  links count as in the tree: one link of a file has its size, the others 0). `total`: the used bytes of the volume when the
  root is a volume root, else null.
- The quick pass (a first run only, beside the walk): the root, then the top
  folders, then their folders, for at most 150 ms. As the walk it does not
  enter another volume or a mount point (nor one named with `--cross`), and it
  opens each folder from the one above, never by path. `scan/map` waits for it
  at most 200 ms from the scan start, once.
- `status.scanning.map.revision` grows when a size, a counted size, a state or
  a cell changed;
  the server reads the counters of the walk at most every 500 ms, when a client
  asks (at once while the root is not listed, and at the end of the walk).
- 404 `no_scan_map` without a live map: no scan runs, or the tree of the scan
  is ready.

`GET /api/v1/scan/folder?id=12&w=320&h=200`

```
{"id":12,"w":320,"h":200,"rects":[[id,parent_id,depth,kind,group,x,y,w,h,-1],...]}
```

- The inner map of a folder cell that the walk has read all of, while the scan
  runs: the rects of its subtree in a `w` x `h` box by the
  rules of `treemap` (`min_px` 3, at most 4,000 rects, no labels). The ids are
  of this answer only; the folder itself is the first rect.
- Laid out from the records of the walk, at most 4 at a time; a request past
  those does not wait. At most 200,000 files and folders in the folder (about
  20 ms and 25 MB for the largest). Files with more than one link have size 0
  here (the walk gives their size after it ends).
- 400 `bad_parameter` without `id`, `w` or `h`; 404 `no_scan_map` without a
  live map; 404 `not_read` when the id is not a folder cell of the last answer,
  is not read yet, or the walk has ended; 413 `too_large` past 200,000 entries
  (the page keeps the cell flat); 503 `busy` with `Retry-After: 1` when 4 are
  being laid out (the page asks again on its next beat).

`POST /api/v1/cache/forget` removes the shape file of this server and drops a
shape kept for the pale map; 204 even if the file was absent. A scan already
started in this server cannot put the file back. A later scan saves again.

During a rescan or a mount addition, `state` is `scanning` and `ready` still
describes the old tree, which stays readable. While either operation runs,
`delete_enabled` is false from its start and the changes of the delete set
are refused with `scan_running`.
After a failed rescan the old tree stays too.

`cancelled` is true when the last scan was stopped by `scan/cancel`; it is
false again when the next scan starts. A stopped rescan leaves the old tree
in use: `state` is `ready` (not `failed`) and `error` is null. A stopped first
scan leaves no tree: `state` is `cancelled` until the next scan. A stopped scan
is not saved in `scans.json`. A scan that ends whole in the moment of the stop
counts as a normal scan.

`POST /api/v1/rescan`: 202 `{"started":true}`, or 409 `scan_running`, or 409
`delete_running`.

`POST /api/v1/scan/mount?scan=7&id=12`

Supply `scan` and `id` exactly once each. The server takes the path from the
skipped node of that scan. A path parameter is rejected. For a host tree use
`POST /api/v1/trees/<id>/scan/mount` with the same parameters.

A 202 response with `{"started":true}` starts a scan of that folder alone.
Follow `status`. While it runs, `scanning.mount` contains the previous
`id` and `path`, progress counts describe only the addition, and
`scanning.map` and `scanning.expected` are null. The previous map remains
readable. While `scanning.mount` is present, `scan_id` and `ready` still refer
to that previous map. A successful scan replaces its empty folder with the
new subtree and publishes a new `scan_id` under the original root as it
clears `scanning`. Resolve paths again
before using node ids. Other skipped folders, including newly discovered
nested mounts, remain available for separate requests.

If the folder or a parent changed, the mount is already represented, or the
server cannot read its root, `status` reports `failed` and `error` with the
previous ready tree and scan id. Cancelling leaves the previous tree ready
with `cancelled:true`. Read errors below the selected root count toward the
combined scan's error total and sample. Subsequent rescans in this session
include each added mount while its original path and identity still match.
The server leaves the original saved preview and estimate untouched.
An entered mount remains protected from removal.

`POST /api/v1/scan/cancel` asks the running scan (including a mount addition)
to stop. 202 `{"stopping":true}`; the scan
ends soon after (the walk stops between two folders), and `status` tells the
result. Cancellation returns 409 `no_scan` when no scan is running or when
the result is already committed. This includes the final handover of a
mount addition and the time spent saving estimates after a full scan.
Server stop (Ctrl-C) stops a running scan the same way.

`GET /api/v1/node?id=N`

```
{"scan_id":7,"id":N,"name":"src","path":"/Users/demo/dev/src","kind":1,
 "allocated":..,"logical":..,"files":..,"dirs":..,
 "created":1700000000|null,"modified":1733000000|null,
 "deletable":false,"protected":"the scanned folder"|null,
 "ancestors":[{"id":0,"name":"/Users/demo"},{"id":12,"name":"dev"}],
 "rules_state":"ready"|"matching"|"none",
 "rule":{"id":"developer-tools/node-modules","group":"developer-tools",
         "group_title":"Developer tools","draft":false,"title":"..",
         "label":"auto","entity":false,"probe":null,"explain":"..",
         "source":"builtin","file":"developer-tools.toml"}|null,
 "inside":{"id":N,"rule":"<rule id>","title":".."}|null,
 "places":[{"id":N,"rule":"<rule id>","title":"..","label":"auto",
            "allocated":..,"files":..,
            "entity":{"name":"Bazel output · wt1","key":"..","total":..,"places":1,
                      "family":"..","unit":"..",
                      "probe":{"kind":"line-file"|"json-key",
                               "state":"ready"|"failed"|"skipped","text":"..",
                               "exists":true|false|null}|null}}]}
```

`not_entered` is there, and true, only for a folder on another file system that
the scan did not enter (see `status`); it is then `protected`: "a mount point
of another file system". `ancestors` starts at the root and leaves out the
node itself. `protected` says why the item itself cannot be deleted (see
`delete`), or is null.
An explicitly entered mount and its descendants remain visible but
`protected`. These items have no `not_entered` flag. After `scan/mount`, any
folder containing the added mount also returns `deletable:false` and a
`protected` reason, including in `children`. The server refuses direct
deletion, new marks, exclusions and agent proposals targeting the mount,
its contents or a containing folder. This applies on subsequent rescans
of the same session. Other branches remain available. The server still
verifies the current mount boundaries on disk before removal.
`deletable` is true when immediate removal is enabled and `protected` is null.
In a local Windows session, `node` and `resolve` can return
`"can_review_owner":true` for an eligible drive folder. The folder stays
protected from ordinary marking and immediate removal. Use the
[explicit review flow](#the-delete-set) for this case.

`rule` describes the node itself. `inside` identifies the nearest matched
ancestor. Both are null when no rule applies or the current scan has no
match result yet. `rules_state` is `matching` until the result is ready and
`none` on a server without rules. `places` are
the places at and above the node, from the outermost to the node itself (the
last item is the node when it is a place), each with its rule, the `label` of
the rule (see [rules.md](rules.md)) and its size: the page names an item by
them. A place of a rule with `entity` (a named place, see [rules.md](rules.md))
has `entity`: its `name`, the `key` of its thing, `total` (the bytes of all
places of the key, a place inside another of the same key counted once) and
`places` (their number), `family` and `unit` when the rule has a family, and
`probe`: null for a rule without a probe, else its `kind`, `state`, `text`
(the fact, cleaned, at most 200 bytes: the path that the file named) and
`exists` (whether that path exists; null when it was not checked: a path
outside the home folder, a path that cleaning changed, a link or another file
system on the way, or a read that failed). A tree with more than 5,000 named
places names only the 5,000 largest. The remaining places still show their
rule. The `places` array stays empty until `rules_state` is `ready`.

Every object with a rule `title` (here, in `treemap` `place_rules`, in
`rules`, `rules/places` and the members of `set`) also has
`"untitled":true` when the rule has no title of its own: `title` is then the
title of the rule it names with `title_from` ("App caches (per user)" for
`macos/app-cache`), and the page names each place of the rule by its folder
name (see
[rules.md](rules.md#rules-without-a-title)). The key is absent for a rule with
a title.

`GET /api/v1/resolve?path=<absolute path>`: the node of a path in the ready
tree, with the body of `node`. 404 if the path is not in the tree.

`GET /api/v1/children?id=N&offset=0&limit=200&metric=allocated`: children,
largest first by `metric`; equal values keep the order by `allocated`.

```
{"scan_id":7,"id":N,"total":5321,"offset":0,
 "items":[{"id":..,"name":"..","kind":0|1,"allocated":..,"logical":..,"files":..,
           "created":..|null,"modified":..|null,"group":3,"not_entered":true,
           "deletable":false,"protected":"a top-level folder of the disk"}]}
```

`not_entered` is only on a folder that the scan did not enter (see `status`).
`deletable` and `protected` are the same as in `node`: `deletable` is in every
item; `protected` only on an item that may never be deleted, with the reason.
The check is on the path in memory, with no access to the disk.

`GET /api/v1/treemap?id=N&w=1600&h=900&min_px=2&max_rects=50000&metric=allocated&collapse=0`

```
{"scan_id":7,"id":N,"w":1600,"h":900,"truncated":false,
 "rects":[[id,parent_id,depth,kind,group,x,y,w,h,age],...],
 "labels":{"12":"dev","40":"node_modules"},
 "values":{"12":123456,"40":98765},
 "chains":{"12":[13,14]}}
```

- The subtree of N in a `w` x `h` box, all levels, squarified.
- Order: largest rect first. A directory always comes before its children.
  The first rect is N, depth 0, `parent_id` -1.
- The children of a directory fill its whole box: no border, no header.
- `collapse=1` (default 0): a chain of directories, where each has exactly one
  child and that child is a directory, is one rect. Its `id` is the top
  directory of the chain; the children of the deepest member have `parent_id`
  = that id. `chains` maps the top id to the further members, top to deepest.
  `depth` stays the tree depth below N, also under a chain: the children of
  the chain `12 -> 13 -> 14` at depth 1 have depth 4. Without `collapse`,
  `chains` is `{}`.
- `labels`: names by id. Without `label_w` and `label_h`: none. With one or
  both (whole numbers 0..16384, the missing one is 0): every rect, file or
  directory, with `w >= label_w` and `h >= label_h`, and every member of the
  chains of the response. In rect order; chain members follow their top.
- `values`: the `metric` value of each id in `labels`.
- Children smaller than `min_px` on a side are joined into one rect: `kind` 2,
  `id` -1, `parent_id` the directory. An "other" rect can be smaller than
  `min_px`.
- `max_rects`: when the limit is reached, the smallest rects are left out, so
  the map keeps the same detail everywhere, and `truncated` is true. A
  directory can then have a gap where its smallest children were.
- `x`, `y`, `w`, `h` have at most one decimal. The edges are rounded, not the
  sizes, so two rects that touch share the edge exactly (`x + w` of one is `x`
  of the other). The same tree and request give the same rects, also after a
  new scan of the same files.
- `group` is the file type group of a file, -1 for directories and "other".
- `age` is the age class of the rect: of its `modified` (for a directory, its
  newest file), and for "other" of the newest item it joins (a time more than
  a day after the scan end does not count). It is always sent, so a page can
  switch between Place and Age without a new request.
- `places=1` (default 0): the body gets `places`, an object from the id of
  each rect (file or directory, not "other") and each chain member that is a
  place of the rules result to an index into `place_rules`, and `place_rules`,
  one item per rule of those places:
  `{"rule":"<rule id>","title":"..","label":"auto"|"name"|"title"|"both"}`.
  The `rules` object gives `state` (`ready` or `matching`) and `revision`.
  During a new match, places come from the last result for this scan.
  Before the first result, `places` is `{}` and `place_rules` is empty.
  The ten fields of each rectangle remain unchanged. A server without
  rules answers 404 `no_rules`.
- `entities=1` (default 0, only with `places=1`): the body also gets
  `entities`, an object from the id of each rect and chain member that is a
  named place to `{"name":..,"key":..,"total":..,"places":..}` plus `family`
  and `unit` when its rule has a family (as `entity` of `node`, without
  `probe`). Before the first result of the tree it is `{}`. Without it the
  response does not change.
- `set=1` (default 0, only with review enabled, else 403 `delete_off`):
  the map of only the delete set. Areas and `values` count the branches
  the set would remove, in allocated bytes, logical bytes or files according
  to `metric`. Kept items contribute nothing. A folder that stays to hold
  a kept item contributes only the removable branches inside it, excluding
  its own blocks. This includes the marked folder itself. Folders above
  members show the sum of the members in them. Hard links keep the scan's
  charges, so the allocated bytes need not equal the space freed on disk.
  The body includes `"set":{"revision":R,"hidden":N,"hidden_allocated":B}`.
  R identifies the set revision. N counts members at or below the requested
  node that are in the tree and have no rect of their own (too small, in an
  "other" rect, cut by `max_rects`, or all kept). B counts their removable
  allocated bytes for every `metric`. A member in a chain has a rect.
  Missing members do not count. The chains of `collapse=1` follow the
  folders of the tree, but a chain does not go into a folder that has no
  size on this map. With the other parameters (`metric`, `rules`, `places`,
  labels) the map works as without `set`. Without `set` the response does
  not change.
- The rects have no times: ask `node` or `children` for them.
- For the UI at about 1260 x 930: `min_px=3` and
  `max_rects=50000`. On a tree of 5.3 M files that is 38 700 rects, 1.8 MB,
  33 ms, not truncated.

`GET /api/v1/breakdown?id=N` sums files by type group (all groups, sorted by
group id) and the subtree by age class (0 to 5, then -1).

```
{"scan_id":7,"id":N,
 "groups":[{"group":0,"allocated":..,"logical":..,"files":..},...],
 "ages":[{"age":0,"allocated":..,"logical":..,"files":..},...,{"age":-1,...}]}
```

In `ages` a file counts in its class, and the own size of a directory in the
class of the directory, so the `allocated` values sum to the `allocated` of
N. They need no table: the walk reads the times.
The first call after a scan makes a table with the group of each node (1 byte
per node, about 0.35 s for 6.4 M nodes). Later calls only sum: about 15 ms for
the root of a tree of 5.3 M files. Directories add nothing, so the sum of
`allocated` can be smaller than the `allocated` of N.

`GET /api/v1/search?q=<text>&limit=50&under=0`: items of the subtree of
`under` (default the root; not `under` itself) whose name holds every word of
`q`.

```
{"scan_id":7,"total":1234,"truncated":true,
 "items":[{"id":..,"name":"notes.txt","kind":0,"parent_id":..,
           "parent_path":"/Users/demo/dev","allocated":..,"modified":..|null}]}
```

- `q` is split into words at spaces. A word matches anywhere in the name, not
  in the path. Case is ignored for ASCII, Latin-1 Supplement, Latin
  Extended-A and B, Greek and Cyrillic letters (U+0080..U+052F), and a letter
  typed as one character equals the same letter stored as base letter plus
  combining mark (`й` and `и` U+0306, `é` and `e` U+0301), in both
  directions. A word does not end inside a letter: `e` does not match `é`,
  `и` does not match `й`. Other letters match only themselves (no folding
  for Vietnamese, Greek Extended, CJK). Bytes that are not valid UTF-8 match
  only themselves.
- Order: names equal to the words joined by one space, then names that start
  with the first word, then the rest; in each group the larger `allocated`
  first, then the lower id.
- `total` is the exact number of matches; `truncated` is true when it is
  larger than the number of items.
- `q` needs at least 2 characters after the spaces are trimmed and at most
  256 bytes, `limit` is 1..200: else 400. An `under` that is not in the tree:
  404.
- One pass over the nodes of the subtree, on up to 8 threads (one per 256 K
  nodes), with no index. On a tree of 6.45 M nodes: about 35 ms for 3
  letters, 26 ms for a query with no match (M3 Max, through HTTP). A name
  of ASCII bytes only is not folded; a query word with a non-ASCII letter
  skips such a name at once.

`GET /api/v1/groups`: `{"groups":[{"id":0,"name":"other"},{"id":1,"name":"images"},...]}`.
Twelve groups, by id: other, images, audio and video, archives, documents,
source code, build output, applications and binaries, disk images and VM,
data and databases, caches and indexes, packages and dependencies. The ids are
valid for one server build only: a client maps the names, and nothing saves an
id. A fixed table gives the group by file extension (`src/query/groups.cpp`).
A name without an extension goes by the exact name (`Makefile`,
`multi-pack-index`) or by its directory: `bin` and `MacOS` hold programs; a
content-addressed store (`xx/<hash>`, a name of 32 or more hex characters)
is caches and indexes, except a loose Git object (38 hex characters), which is
data; a `*cache*` directory holds caches and indexes, and `.git` holds data.
Git pack files (`pack`, `idx`, `rev`, `bitmap`) are data; downloaded
dependencies (`jar`, `whl`, `crate`, ...) are packages; `raw` (as
`Docker.raw`) is a disk image.

`POST /api/v1/reveal?id=N`: shows N in Finder (`open -R` with the path from
the tree; on Windows `explorer /select,` in Explorer). 204, 404, 500 `reveal_failed`, or 501 `not_supported` on Linux.

`POST /api/v1/delete?id=N&scan=S` requests permanent removal of the
selected node, including its contents. The service uses the node and scan
IDs to find the path. On Windows and macOS, the native confirmation dialog
shows the target, size on disk and file count. For SSH, the dialog on the
client identifies the remote host. Only **Delete forever** approves the
operation. Cancel, closing the dialog or a timeout after 120 seconds leaves
the files intact. No request parameter can supply that confirmation.

Both deletion POSTs accept an optional `attempt`, a fresh integer from 1 to
9007199254740991 chosen by the client. The matching progress GET returns
the number for the last accepted job, including after it ends. A refusal
leaves the previous job unchanged. The optional `busy: true` covers either
kind of deletion, including checks before a job becomes visible.

If a reply is lost, poll the corresponding GET. Only a matching attempt
identifies your result. An idle response or a different attempt leaves
the outcome unknown. Check the current map and marks before deciding
what to do. Never replay a POST. The number cannot authorize deletion
or prevent a duplicate request.

The server checks these conditions before asking for confirmation.

| Status | `error` | When |
|---|---|---|
| 403 | `delete_off` | the server runs without `--allow-delete` |
| 409 | `delete_running` | another delete has not ended |
| 409 | `scan_running` | a scan runs |
| 503 | `not_ready` | no ready tree |
| 409 | `stale_scan` | `scan` is not the current ready scan |
| 404 | `not_found` | no node N |
| 409 | `protected` | the item is protected (below) |
| 409 | `changed` | the item on disk is not the one in the tree |

Supply both `id` and `scan` or receive 400 `bad_parameter`. The server
protects the scan root, volume root, home directory and its ancestors,
the home Library, the macOS data volume and mount points. The checks
also cover protected identities reached through another spelling.
On Unix, direct children of the volume root are protected. On Windows,
ordinary drive folders verified as belonging to the current account
can be marked or removed. Files in the drive root and reserved system
folders remain protected. The server refuses removal at or below a mount
inside the scan root, including a same-device Linux bind mount, even when
the scan used `--cross`. It checks the path without following links before
asking for confirmation. A mark at or below a mount stops the set request
before the dialog. If a mount appears during the dialog, the server skips
the affected member.
The scan root, intermediate folders and any final directory must have the
same device and file ID as in the scan. A missing identity also results in
`changed`. The same check applies to set members and their exclusions.
For files the server compares kind, size and modification time. After
the dialog it checks the path and target identity again before removal.

A 202 response with `{"started":true}` means the request was accepted.
Removal runs on its own thread. The service walks directories through
open handles and removes the link itself when it encounters a symbolic
link. Mount points and their contents remain on disk. A failure can
leave a partially removed folder. Check the result before retrying.

After a removal without errors the tree drops the item and subtracts its sizes
and counts from all ancestors; `scan_id` changes and `result` gives the new
scan and the folder that held the item. Node ids of the new scan are new. The
`modified` time of the ancestors stays as it was. After a removal with errors
the server starts a full rescan.

On Windows the pruned tree immediately assigns a file's bytes to its first
surviving name in component order. When a file has both removed and surviving
names, a follow-up scan checks for changes on disk such as renames. Stopping
that scan keeps the pruned totals. Removing all visible names of every
affected file needs no rescan. The same rule applies to a delete set after
exclusions and skipped items.

`GET /api/v1/delete`: the progress of the last delete (403 `delete_off`
without `--allow-delete`):

```
{"state":"idle"|"confirming"|"removing"|"done"|"cancelled"|"failed",
 "id":N|null,"scan_id":S|null,"path":"/Users/demo/dev/build"|null,
 "total":{"files":..,"bytes":..},"removed":{"files":..,"bytes":..},
 "current":"obj"|null,"errors":0,
 "causes":{"permission_denied":0,"locked":0,"other":0},"messages":["<path>: <error>",...],
 "problem":"<text>"|null,"log_error":"<text>"|null,
 "result":{"scan_id":..,"parent_id":..}|null,
 "rescan":false,"elapsed_ms":..}
```

`total` is from the tree; `removed` counts what is gone so far (`bytes` is the
size on disk). `current` is the name of the top-level entry that is being
removed. `errors` counts the entries (files and folders) that could not be
removed; a folder that cannot be opened is one error, whatever it holds, so the
files left can be more than the errors (the estimate in `total` minus `removed`
tells them; the server has no exact count). `causes` splits the errors:
`permission_denied` (no permission, also after the server gave the owner write
permission on the folder, or a folder of another user), `locked` (a lock flag
on the entry or on its folder: `uchg`, Finder's "Locked", or `uappnd`, `schg`,
`sappnd`), `other` the rest; the three add up to `errors`. `messages` keeps the first 20 errors. `problem` says why the job
failed as a whole (`state` is then `failed`): the item changed during the
dialog, or the server failed (an exception, no memory) before or after the
removal started. `rescan` is true when errors or a failure after the removal
started began a full rescan. No failure in a delete, a scan or a match of the
rules ends the server. `log_error` gives a separate reason if the log
write failed. The terminal response includes that outcome for both single
and list operations. Use `state` and the removal counts to report what
happened. The map shows a path-free warning because the diagnostic may
include a private path on this computer or the remote host. A log failure
never triggers another submission.

The delete log: each delete that got past the dialog adds one line per place
to `$HOME/.local/state/maior/deletes.log` (a set delete one line per place of
the set, a single delete one line), right after the removal and before the
job ends. A cancelled dialog adds nothing. The file has mode 0600 (directory
0700) and is opened with `O_APPEND`; a link, a file that is not regular or one
open to other users is not written. When it has 1 MiB or more, it is first
renamed to `deletes.log.1` (over an older one). Each line is one JSON object:

```
{"time":"2026-01-01T12:00:01Z","path":"/Users/demo/dev/build","bytes":4096,"files":2,
 "result":"done","set_places":3}
```

`time` is UTC. `bytes` (on disk) and `files` count what was removed of the
place. `result` is `done`, `partial: [<why it ended early>; ]X of Y files
removed, errors: N`, or `skipped: <reason>` (the place changed since the scan,
or was not reached). `set_places` is only in lines of a set delete: the number
of places of that delete. Only the path of the place is logged, never the
names inside it.

### Local agent review

The [local session protocol](cli.md#propose-paths-for-review) checks the
account, live instance and selected tree before forwarding a command.
It uses a local socket or named pipe. It carries no browser credentials,
permanent removal commands, configuration changes or confirmation replies.
Standalone, runner and SSH sessions are excluded from local discovery.

- `{"op":"set.list"}` reads the current list. It returns the fields of
  `GET set` plus `review_enabled` and `delete_enabled`. The latter describes
  the owner's session. An agent has no permission to delete in either case.
- `{"op":"set.add","scan_id":7,"revision":42,"paths":["/work/build","/work/out"]}`
  proposes 1–1,000 exact absolute UTF-8 paths, using `/` as separator, including
  on Windows. The local channel allows 1 MiB (1,048,576 bytes) for the
  instance ID, newline and JSON together. The CLI limits the JSON itself
  to 1,000,000 bytes. No additional fields are accepted.
  The scan and revision must come from the same list. The scan root, aliases,
  links, mount points, protected items, relative paths, dot parts, absent
  items and changed files are refused. On Windows, an ordinary drive
  folder owned by the current account can pass the checks. An agent
  cannot request an exception for a different owner.

One invalid path rejects the entire batch. A success returns `scan_id`,
`revision` and `results` in input order. Each result contains `path` and
`result`, one of `added`, `duplicate`, `present`, `inside` or `excluded`.
Parents cover descendants regardless of input order. Exclusions stay in
place. The owner can undo a changed batch in one step. A no-op keeps both
the revision and Undo history.

Errors contain `error` and `message`. A path error can include `path` and
`stale_scan` includes the current `scan_id`. `review_off` means the session
does not accept proposals. `bad_request` means malformed input or an unknown
operation. Other codes match the set errors above. Refresh before deciding
what to propose after a conflict.

### The delete set

The server keeps one set of marks per scan root. The page can read and edit
it when `review_enabled` is true. Both methods of `set/delete` and `delete`
require `--allow-delete`. A missing permission gives 403 `delete_off`.
See [Local agent review](#local-agent-review) for the separate agent protocol.
The set is kept by path in `$HOME/.local/state/maior/delete-set.json`
(mode 0600, directory 0700 on POSIX). If the file is missing, the server
starts with empty lists. For a malformed document, an unsupported format
or an unsafe file (including a link), the server returns 503
`set_unavailable` with a reason.
This blocks reads and edits for all roots and preserves the file.
For an unsupported format, try a compatible version of Atlas Maior.
To recover from corruption, stop all maps and background sessions
sharing this profile and restore a private backup. To start over
explicitly, rename the file to keep a private copy before reopening
the map. This resets the lists for every root.

The file holds up to 50 nonempty sets and 4 MiB. A change that would
exceed either limit fails with `set_full`.
The server locks a sibling file across processes, checks the saved generation
and paths for this root and keeps the other roots. An empty set retains its
generation. A temporary file left by an interrupted write is ignored.
A failed save leaves the marks and Undo history unchanged. The set stays
after a reload, a rescan and a restart. A place that is not in the current
tree stays in the set with `id` null and is skipped during removal.
Each new mark saves its original kind (`file` or `folder`) along with its path.
Changes to size or contents leave the mark in place. Exclusions follow the
excluded path even if a file there becomes a folder or vice versa.
On load, the server checks the recorded spelling, scan boundaries,
protection and each exclusion. Invalid entries are left out with a
message in `warnings`. A successful edit writes back the valid list and
clears the warnings.

The page names a place by node id and scan id (`id`, `scan`), never by path;
the server turns them into paths. Changes of the set are refused with 409
`delete_running` while any delete runs. Each edit requires `revision=R`
from this server's displayed list. The revision changes whenever this server
edits the set or sees a newer version from another process. A change to this
root from another process drops the obsolete Undo history. On 409
`stale_revision`, read the list again and let the owner decide what to do.
A missing revision gives 400 `bad_parameter` once list editing is enabled.

`GET /api/v1/set[?check=1]`:

```
{"scan_id":S|null,"revision":..,"places":3,"present":2,
 "allocated":..,"files":..,"kept":1,
 "members":[{"entry":1,"path":"/Users/demo/dev/build","id":N|null,"kind":1|0|null,
             "allocated":..,"files":..,"kept_allocated":..,"changed":"<text>"|null,
             "rule":{"id":"<rule id>","title":".."}|null,
             "kept":[{"entry":2,"path":"/Users/demo/dev/build/keep","id":N|null,
                      "allocated":..,"files":..,"changed":"<text>"|null,
                      "unsure":"<text>"|null}]}],
 "warnings":["<path> was left out of the delete set: <why>"]}
```

An optional `"hard_links":true` means that at least one marked name, after
exclusions, belongs to a file with multiple hard links. Linux and macOS
use the file's link count, even when another name lies outside the scan
or in an unreadable folder. Windows detects names seen together in the
scan. The disk bar omits its free-space projection for that set because
an unmarked link can keep the data on disk.

A member with `paused_id` needs a fresh choice. This happens when the
item changed kind, an older mark has no recorded kind, or a previous
mark would now cover a mount added by `scan/mount` or any of its contents.
An existing child exclusion or drive ownership review identifies an older folder mark.
The current node's `paused_id` opens it on Disk. The ordinary `id` and
`kind` are null, `changed` explains the pause even without `check=1`, and
the entry contributes nothing to `present`, byte totals or the marked map.
The server refuses the entire `set/delete` request with 409 `changed`
before confirmation while any member is paused, including on an SSH host.

For a mount pause, unmark the entry in To delete before marking individual
items on the original disk. The server keeps the entry number and existing
exclusions and leaves the set revision unchanged when the mount is added.
If an exclusion already covers the entire added mount, the containing
mark can stay active with that branch excluded. Removing the exclusion
would expose the mount, so the owner must unmark the containing folder
first. Direct deletion still refuses that folder because it ignores set
exclusions. The additional pause for containing folders does not apply
to skipped mounts or those selected at startup with `--cross`.

For a kind change, the owner can unmark the paused entry or explicitly
mark its replacement on Disk. A new `set/add` for that exact node and the current scan and revision
rechecks the item and records the new kind in one undoable edit. When a
file replaces a folder with exclusions, the owner must unmark that folder
first. Marking a parent or child cannot resume the entry. Local agent
proposals that overlap a paused mark fail with `changed`.

Places come largest first, places that are gone last. `allocated` and `files`
of a place are what the delete would take: they leave out its kept items (only
those strictly inside it) and the own size of the folders that stay because
they hold one, the place itself among them. The totals count the places in the
tree; the dialog shows the same sizes.
`id` is a node of `scan_id`. `rule` is the rule of the place itself (as
`rule` of `node`: the full id and title),
from the last rules result for `scan_id`, including during a new match.
It is null when that result is missing, the member is gone or no rule
matches. A match explains the item. It does not identify who marked it.
With `check=1` the server also checks each place
on disk as the delete would (`changed` says why it would be skipped). For a
place that passes, it checks its kept items in the tree the same way, read
only: a kept item that is gone, renamed or changed on disk gets `changed`, and
so does its place, as the delete skips the whole place then. A kept item that
is not in the tree (`id` null) is not checked: the delete leaves an item of
that name if one comes back.
`unsure` (with or without `check`) says why the delete cannot hold a kept item
by its names below its place: its path is not a plain path strictly inside the
place, or the tree has the item under another path. The delete then skips the
whole place; with `check=1` the place also gets `changed`.

`POST /api/v1/set/add?id=N&scan=S&revision=R`: `{"result":"added"|"present"|"inside",
"absorbed":K,"revision":R}`. `inside`: a place of the set holds the item, and
nothing changes. A folder that holds places of the set takes their place
(`absorbed`), and their kept items stay. Refused like a delete before the
dialog: 409 `protected`, `changed`, `stale_scan`; 404 `not_found`; 409
`set_full` at 10,000 entries.

#### Review a Windows drive folder

`POST /api/v1/set/mark-drive-folder?id=N&scan=S&revision=R` is a separate
local action. Use it only after the user checks the full path and explicitly
chooses **Mark anyway** on an eligible Windows folder. Supply exactly these
three parameters. A missing, extra or duplicate field returns 400.
The service derives the path from the tree and verifies the folder's
identity, owner and current scan. A stale or ineligible request cannot
create an exception. The success response has the same shape as `set/add`.

A reviewed member can include `"owner_reviewed":true` in `GET set`.
The saved list binds the review to the folder ID, volume, creation time,
account and owner. Security identifiers stay out of responses. The service
rechecks the binding on reload, undo and removal. Only `set/delete` can use
this review. The operating system still checks permissions, and native
confirmation is required. The route is unavailable to SSH trees and
the local agent protocol.

#### Exclusions and list edits

`POST /api/v1/set/keep?id=N&scan=S&revision=R`: marks an item strictly inside a place as
kept (`result` `kept`, or `present` when it or a folder above it is kept); the
delete leaves it, the folders on the way to it and the place itself. 409
`not_in_set` when no place holds the item.

`POST /api/v1/set/remove` unmarks selected places and their exclusions in one
undoable change. Files stay on disk. Supply the reviewed `revision` and
exactly one of `entry` or `selection`. The response
`{"removed":K,"revision":R}` gives the number of unmarked places and the
new revision. A stale revision gives 409 `stale_revision`.

- `entry=E[,E2,...]` accepts 1 to 1,000 positive entry numbers separated by
  commas without spaces. A repeated number counts once. Numbers outside
  the top-level members are skipped. If none match, the response is
  404 `not_found`.
- `selection=N-hex` is the compact form for large groups. `N` is the
  total number of top-level members in that revision, from 1 to 10,000
  without leading zeros. Sort all members by ascending numeric `entry`,
  including gone and paused members. Exclusions have no positions.
  Encode each group of four positions with one lowercase hexadecimal
  digit, in order. The first position has weight 1, then 2, 4 and 8.
  For instance, `selection=5-91` selects positions 0, 3 and 4. Supply
  exactly ⌈N/4⌉ digits, with at least one selected position and all
  unused high bits zero. At 10,000 members the whole value is 2,506
  characters. A member count that no longer matches the list gives
  409 `stale_revision`.

Malformed parameters give 400 `bad_parameter`. A rejected request leaves
both the list and its Undo history unchanged.

`POST /api/v1/set/unkeep?entry=E&revision=R`, `POST /api/v1/set/clear?revision=R`:
`{"revision":R}`; 404 `not_found` for an unknown entry.

`POST /api/v1/set/undo?revision=R`: puts back the set as it was before its
newest change, when `R` is the current revision: `{"revision":R2}`, a new
revision. The server keeps, in memory only, the places and kept items by path
as they were before each of the last 20 changes of the set: an add, keep,
remove, unkeep or a batch proposal that changed the set, and a clear of a set that was
not empty. An undo takes the newest of them (an undo is not itself kept, so
there is no redo). An undo changes only the set and its file; it writes the
file, gives the places back their entry numbers, and a place that is not in
the tree now comes back with `id` null. It deletes nothing and starts nothing.
The kept states are dropped by a set delete that went past the dialog (also
one that stopped or had errors), by a single delete that changes the set, and
by a restart (the scan root of a server never changes). A cancelled or timed
out dialog keeps them. 409 `stale_revision` when `R` is not the current
revision (nothing changes), 409 `nothing_to_undo` when no state is kept, 409
`delete_running` while a delete runs. The route takes no path and no node.

`POST /api/v1/set/delete?scan=S&revision=R` starts the delete of the
reviewed places in the tree. Send both fields from the same `GET set` response.
Only `attempt` is optional. Missing required fields, duplicates and extra
fields give 400 `bad_parameter`. A changed scan or set gives
409 `stale_scan` or `stale_revision` before any dialog. Refresh with
`GET set?check=1` and review again. Never resubmit automatically, including
after an SSH reconnect. A delete reserves that root across servers until the
job ends. Other roots remain editable. On acceptance the response is
202 `{"started":true}`. The same refusals as `POST /api/v1/delete` apply,
plus 409 `set_empty` when no place is in the tree. The server asks in one
system dialog: "Delete N items forever?", the total size and file count
(without the kept items), the 3 largest paths, "and M more", the folders that
hold all places ("In these folders:", one line `<folder> — K items` per
folder, the home folder as `~`) and the final warning that the files cannot
be restored. With more than 8 folders, crowded branches merge
into a common folder shown as `<folder>/…` (deepest first, most places first),
so at most 8 lines show; a place counts in exactly one line, the deepest that
holds it, and a folder with few places keeps its own line. Paths longer than
120 characters are cut in the middle. Control characters, direction marks,
invisible characters and slash look-alikes in a path show as `?`. Cancel is the default; no answer in
120 s is Cancel. Then it removes the places one by one,
largest first. Right before each place it checks it as the single delete
checks its item, and checks each kept item of it from the open place, one
folder at a time, by its exact name (a rename that only changes case does not
match): it must be there, of the same kind and, for a file, of the same size
and time as in the tree. A place that fails is `skipped` whole and stays in
the set; nothing of it is removed. A place with an `unsure` kept item is not in
the dialog and is `skipped` with the reason from the start (409 `set_empty`
when no other place is left). A
place with an error is `failed`; the others go on. Removed places leave the
set.

After a delete without errors the tree drops all removed parts in one new
tree (kept items stay, with the sums of their folders), and `result` gives
the new scan. With any error the server starts a full rescan.

`GET /api/v1/set/delete`:

```
{"state":"idle"|"confirming"|"removing"|"done"|"cancelled"|"failed","scan_id":S|null,
 "total":{"places":..,"files":..,"bytes":..},"removed":{"files":..,"bytes":..},
 "current":index|null,
 "members":[{"path":"..","state":"waiting"|"removing"|"removed"|"skipped"|"failed"|"not_reached",
             "reason":"<text>"|null,"estimate":{"files":..,"bytes":..},
             "removed":{"files":..,"bytes":..},"errors":0,
             "causes":{"permission_denied":0,"locked":0,"other":0},"messages":[..]}],
 "errors":0,"causes":{"permission_denied":0,"locked":0,"other":0},"problem":"<text>"|null,"log_error":"<text>"|null,
 "result":{"scan_id":..}|null,"rescan":false,
 "elapsed_ms":..}
```

`problem`, `log_error`, `errors` and `causes` are as in `GET /api/v1/delete`;
the `errors` and `causes` of the job are the sums of the members. `estimate` is from the tree, `removed` from the removal; `current` is the
index of the place that is being removed. `not_reached`: the server stopped
before that place.

### Rules

A match describes a file or folder and its source. Matching, listing and
changing rules leave the review list untouched. The original name and
path remain available for navigation. See [the rule format](rules.md).

#### Groups and rules

`GET /api/v1/rules/groups` and `GET /api/v1/rules` return the same catalog.
The optional `id` selects a folder, including its descendants. It defaults
to the scan root. Pass `scan` to pin the request to that scan.

```json
{
  "revision": 3,
  "state": "ready",
  "scan_id": 7,
  "current": true,
  "folder": {"id": 0, "path": "/work"},
  "match_ms": 8,
  "groups": [{
    "id": "project",
    "title": "Project",
    "description": "Folders used by this project.",
    "draft": false,
    "builtin": false,
    "source": "user",
    "replaces_builtin": false,
    "file": "project.toml",
    "places": 1,
    "rules": [{
      "id": "project/output",
      "title": "Compiler output",
      "label": "title",
      "entity": false,
      "probe": null,
      "off": false,
      "places": 1,
      "allocated": 4096,
      "explain": "The project compiler writes its object files here."
    }]
  }],
  "errors": [],
  "settings_error": null
}
```

`current` is true when the result matches the ready scan and the current
rules. The catalog is available before the first result, with `scan_id`
and `folder` null before a scan is ready. A whole-tree listing can show
counts from the previous result while a new match runs. Check `current`
before using these counts. Invalid files appear in `errors`, each with
`file`, `line`, `column`, `key` and `message`. `settings_error` has the same
shape or is null.

`places` counts all matches, including nested ones. The allocated bytes of a
rule count the outermost matches of that rule in the selected folder. Two
different rules can describe overlapping subtrees. Their byte counts are
not additive. A group reports only its place count.

#### Recognized places

`GET /api/v1/rules/places` lists matches in descending order of allocated
size. Its optional parameters are `scan`, `id` (folder), `group` (group id),
`offset` (default 0) and `limit` (1 to 1000, default 100). A different scan
gives 409 `stale_scan`. Before this scan has a match result the server
returns 409 `rules_pending`. A group without matches has zero items.

```json
{
  "scan_id": 7,
  "revision": 3,
  "folder": {"id": 0, "path": "/work"},
  "total": 1,
  "offset": 0,
  "items": [{
    "id": 12,
    "path": "/work/out",
    "name": "out",
    "dir": true,
    "allocated": 4096,
    "files": 2,
    "rule": {
      "id": "project/output",
      "group": "project",
      "group_title": "Project",
      "draft": false,
      "title": "Compiler output",
      "label": "title",
      "entity": false,
      "probe": null,
      "explain": "The project compiler writes its object files here.",
      "source": "user",
      "file": "project.toml"
    }
  }]
}
```

The optional item field `entity` has the same shape as in `node.places`,
including its probe fact. The rule's `entity` field is a boolean. `label`
is `auto`, `name`, `title` or `both`. A rule with a title borrowed through
`title_from` also has `untitled: true`.

#### Reload and switch a rule

`POST /api/v1/rules/reload` rereads the rule and settings files.
`POST /api/v1/rules/rule?rule=<full id>&off=0|1` updates one switch in the
latest [settings file](rules.md#settings) under a writer lock. A failure
returns 500 `write_failed` and leaves the window's settings unchanged.
On success both routes return
`{"revision":R}` and work without delete permission. The match runs in the
background. These are the only POST routes for rules.

### SSH hosts

A local server can open trees on SSH hosts next to its own tree
([remote.md](remote.md), "Open a host from the page"). Its own tree keeps its
routes at `/api/v1/<route>`; a host tree has its routes under
`/api/v1/trees/<id>/`. Every route below has the `Host`, `Origin` and token
checks of all routes. The id of a host tree is `h-` and 10 hex digits: the top
40 bits of FNV-1a 64 over the host, a zero byte and the path as given.

`GET /api/v1/sources`: the local tree first, then each open host in the order
opened.

```
{"sources":[{"id":"local","kind":"local","root_path":"/Users/demo"},
            {"id":"h-52133d3958","kind":"ssh","host":"box","root_path":"~/work",
             "state":"connecting"|"checking"|"ready"|"failed",
             "problem":null|"client_missing"|"missing"|"version"|"auth"|"host_key"|"unreachable"|"timeout"|"dropped"}]}
```

`POST /api/v1/sources/open?kind=ssh&host=<host>&path=<path>` starts `ssh` and
answers at once, 200 `{"id":"h-…","created":true}`; a host and path that are
open give their id with `"created":false`. `kind` must be `ssh` (else 400
`bad_parameter`). `host`: 1 to 255 bytes of `A-Z a-z 0-9 . _ : @ -`, at most
one `@`, not starting with `-` (else 400 `bad_host`). `path` (default `~`):
`~`, `~/…` or `/…`, at most 4096 bytes, no control character (else 400
`bad_parameter`). At most 4 hosts (409 `too_many`). A server without hosts
(`ssh_sources` false) answers 501 `not_supported` and starts nothing.

`POST /api/v1/sources/close?source=<id>` closes SSH input and waits up to 5 s
for the child. Unix clients then send SIGTERM and remove the private socket.
Windows closes the job that owns the connection and its descendants. The
answer is 204, or 404 `no_tree` for a closed or unknown source.

`GET /api/v1/ssh/hosts`: the names of the `Host` lines of `~/.ssh/config` and
of its `Include` files inside `~/.ssh`, in the order found, each once; no
pattern (`*`, `?`, `!`) and nothing that fails the host check; at most 200
names, at most 1 MiB read, no other file. Windows uses the OpenSSH profile
folder and skips reparse points along each include path. A server without hosts answers
`{"hosts":[]}`.

```
{"hosts":[{"name":"build-host","from":"config"}]}
```

`/api/v1/trees/<id>/<route>` requires a valid tree id and a supported
route and method. The local-only paths `sources`, `sources/…`,
`ssh/hosts` and `set/mark-drive-folder` are unavailable through this prefix.
Invalid paths return 404, and a wrong method returns 405. A missing
connection gives 404 `no_tree`. The client handles `groups` locally and
rejects `reveal` with 501 `not_supported`. Other requests go to the
selected host using the same method and decoded parameters (names of `a-z` and `_`
only, at most 32 parameters and 8 KiB, else 400 `bad_parameter`). On Unix
the server sets `Host: 127.0.0.1:<remote port>` and the host token. Windows
uses a [private stream](remote.md#private-windows-transport) with no listener
or token exchange. The stream rejects `token`, `confirm` and `allow_delete`
parameters. No remote request ever falls back to the local tree. The status
code and a JSON body (or an empty body, as 204) come back as they are, with
the header `Retry-After`; no other header. Another content type or more than
64 MiB: 502 `remote_bad_answer`; no answer in 30 s: 502 `remote_timeout`; a
host that is not ready or a closed tunnel: 502 `remote_down`.

`GET /api/v1/trees/<id>/status` always has `remote`. Until the state is
`ready` the answer is only the local `build` and `remote`; then it is the
status of the server on the host with `build` of this server and `remote`
added.

```
{"build":"0f3a9c21d84be706",
 "remote":{"host":"box","path":"~/work","state":"connecting"|"installing"|"checking"|"ready"|"failed",
           "problem":null|"client_missing"|"missing"|"version"|"auth"|"host_key"|"unreachable"|"timeout"|"dropped",
           "message":null|"<text>","local_version":"maior 0.1.0",
           "command":null|"ssh box"|"ssh -a box"}}
```

The state is `connecting` until the remote URL or Windows stream handshake
arrives, then `checking` until host status answers. A working connection is
`ready`. A `failed` connection includes one of the following problems.

| Problem | Meaning |
| --- | --- |
| `client_missing` | Windows OpenSSH Client is absent. The page points to Optional features on this computer. |
| `missing` | The host helper is absent or cannot run (126 or 127). |
| `version` | The installed helper has another version (125) or an incompatible stream protocol. |
| `auth` | The host needs a key or local agent that works without a prompt. |
| `host_key` | The SSH host key is unknown or has changed. Check its fingerprint before trusting it in a terminal. |
| `unreachable` | The connection failed. Windows shows a fixed message and discards child output. Unix clients show the sanitized last line. |
| `timeout` | Startup or the initial status request took more than 30 s. The child is stopped. |
| `dropped` | SSH ended after reaching `ready` and reconnect attempts failed. |

During an explicit connection, a missing or incompatible executable can
trigger `installing` once. Atlas sends only a [bundled Linux helper](remote.md#what-connecting-installs)
and returns to `connecting` after a successful transfer. A failed transfer
reports `missing` or `version` with a message and no command. A host key failure offers
`ssh -a <host>` on Windows and `ssh <host>` on Unix. The page runs neither
command and accepts no passwords or keys.

When a `ready` host drops, the
server tries again by itself after 2, 4 and 8 s. In the waits and the tries
`state` is `connecting` (then `checking` after the URL or handshake), `problem` is null,
and tree routes answer 502 `remote_down`. A try that gets to `ready` starts
the count again. When the third try has failed too, `state` is `failed` with
the problem of that try if it is `client_missing`, `missing`, `version`, `auth` or `host_key`,
else `dropped`.

`POST /api/v1/trees/<id>/reconnect`: starts a failed host again, or during a
wait to try again starts the try at once; 202 `{"started":true}`. 409
`connected` while it connects (a try runs) or is connected; 404 `no_tree`.
