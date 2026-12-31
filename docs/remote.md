# Remote use over SSH

Use `maior ssh <host> [path]` to view a folder on a trusted Linux or macOS
host in a local browser. The desktop map can also [open an SSH host](#open-a-host-from-the-page).
Clients run on Windows, Linux or macOS. Verify the host key before
connecting. Both ends use the same version of `maior`.

```
                 this machine                         |   <host>
browser --> 127.0.0.1:<local port> --ssh -L-->  127.0.0.1:<remote port>  maior serve
```

## What connecting installs

When you choose **Connect** or run `maior ssh`, Atlas Maior checks
`~/.local/share/maior/bin/maior` first. A compatible manual installation
takes priority and stays untouched. Next it checks its own copy at
`~/.local/share/maior/ssh/maior`. A matching version starts immediately.

If neither works, Atlas Maior can copy a prebuilt Linux executable from
the local app over a separate SSH connection. The app selects the image
for the host processor (`x86_64` or `aarch64`). The host needs a trusted
SSH key, non-interactive login, a writable home, `flock` and standard
Linux file tools including `sha256sum` and `timeout`. The transfer needs
no network access beyond SSH, no compiler and no elevated privileges.

The helper directory must be private to the SSH account (mode `0700`).
The installer refuses symlinked directories and paths open to other
writers. It checks the SHA-256 digest and version of the temporary file
before atomically replacing its own copy. A short transfer leaves the
previous file in place. Sessions using it can finish normally. Atlas
keeps one managed copy and retries startup once after installation.
To uninstall it, close the sessions and remove only that managed file.

If the host OS or processor has no matching image, setup stops. For a
macOS host use a [matching Mac build](macos-desktop.md#build-a-local-candidate)
at the manual path above. Builds without any Linux images disable
**Open SSH host** in the UI. The command line can still use an existing
matching installation. [How to include Linux helpers](../DEVELOPMENT.md#linux-ssh-helpers).
See [permissions and saved data](permissions.md) for runtime files.

## Use

```
maior ssh <host>                     # the home folder on the host
maior ssh <host> /srv/data --no-open
maior ssh <host> --threads 16
```

The first line is the local URL with a private token in the fragment.
Use `--no-open` to leave the browser closed. Other output, including SSH
errors, goes to standard error. Ctrl+C ends the remote session.

When using a local proxy, specify its origin and an available loopback port.
For example, configure your proxy to forward the local name below to port 8123.

```sh
maior ssh studio --no-open --port 8123 --public-url http://maior.localhost:1355
```

The server on the host accepts the Host and Origin of that URL. For a URL that
stays the same after a restart, keep the same port and use
`--token-file` with a private path on the remote machine. Keep any startup
URL out of logs, screenshots and bug reports.

## Delete on the host

```
maior ssh <host> --allow-delete
```

The page can then delete items on the host. Each delete asks in the native
dialog on this machine, with the line "On <host>:" first, where `<host>` is
the name you typed. The client can be macOS or Windows. Only "Delete forever"
allows removal on the remote Mac or Linux host. Cancel, closing the dialog,
loss of the connection before approval or no answer in 120 s keeps everything.
A Linux client refuses `--allow-delete` with exit code 2 before starting SSH.
Without `--allow-delete` the server on the host has no delete.

With OpenSSH on Windows, for example, run `maior ssh --allow-delete build-host /srv/builds`.
A Windows client can display the dialog. A Windows server refuses
`--confirm-remote` and cannot receive permission over standard input.

## Open a host from the page

On a local map, choose **SSH** next to the sheets or **Find → Open SSH host…**.
Enter an alias or `user@host` and a folder on that machine. Leave the folder
empty for the remote home. Opening two folders on the same host gives each
one its own **Disk** and **To delete** sheets. Check the host and folder
beside the sheets and at the top of the review list before acting.

On a phone, choose the source in the bottom panel. The **1** and **2** keys
select sheets within the active source. Switching sources leaves the other
connections open. The tab restores the previous folder when the same scan
is still available. A new scan starts at its root. **Close** ends the
selected connection. Use **Connect again** to retry a failed connection.
In the desktop app, opening a different local folder replaces the session
and closes its SSH connections.

To include a second disk in the same map, open **Partial map**, expand the
folders on other file systems, and click the row marked **Scan & add**.
For example, if you opened `/` and your work folder is a separate mount,
this reads the work folder and adds it to the current map. You can stop
the addition and keep the previous map. **Rescan** includes successful
additions for this session. The disk bar still describes the original
volume. Added volumes are read-only.

For each host, the page posts `sources/open?kind=ssh&host=<host>&path=<path>`
([api.md](api.md), "SSH hosts"), and the routes of that tree are under
`/api/v1/trees/<id>/`. The host needs the same `maior` as for `maior ssh`
(above). At most 4 hosts are open at a time. A server started with
`--exit-on-eof` (the host end of a connection) opens no further host.

### macOS and Linux transport

The local server starts a child with the following options.

```
ssh -T -o BatchMode=yes -o StrictHostKeyChecking=yes -o ConnectTimeout=10
    -o ServerAliveInterval=15 -o ServerAliveCountMax=3 -o ExitOnForwardFailure=yes
    -o ControlPath=none -o ForwardAgent=no -o ForwardX11=no -o PermitLocalCommand=no
    -o StreamLocalBindUnlink=yes
    -L <socket>:127.0.0.1:<remote port> -- <host> <command>
```

- `ssh` is `$MAIOR_SSH`, else `/usr/bin/ssh` when it exists, else `ssh` from
  `PATH`. Your `~/.ssh/config` applies (names, ports, users, keys, jump hosts).
- `BatchMode=yes`: nobody can type a password or a passphrase, so the host must
  take a key or an agent that asks nothing. A host that wants a password fails
  with the problem `auth`.
- `StrictHostKeyChecking=yes` requires an existing trusted host key.
  If the connection fails with `host_key`, check the fingerprint with
  the host administrator before accepting it through your SSH client.
- The command on the host is the one of `maior ssh`, without `--public-url`:
  `maior serve --no-open --exit-on-eof --port <remote port> -- <path>`, and
  `--allow-delete --confirm-remote` only when the local server runs with
  `--allow-delete`. The remote port is random in 20000–32767, with 5 tries.
- Each forward has its own Unix socket at
  `~/.local/state/maior/run/<id>.<pid>.<serial>.sock`. If that path exceeds
  100 bytes, the socket goes in `/tmp/maior-<uid>/`. The server checks that
  the directory belongs to this user, has mode 0700 and is not a link.
  Reopening a host keeps the tree ID and gets a new serial, so the previous
  connection can finish closing and remove only its own socket.
- The server reads the output of `ssh`. The URL line of the server on the host
  gives its token, which stays in the memory of the local server: it is never
  in an answer, a log line, a file or a command line. Each request to the host
  carries it in `X-Maior-Token`, with `Host: 127.0.0.1:<remote port>`. Other
  lines (the log of the host, ssh errors) go to the log of the local server
  (stderr), with control characters replaced; a line that holds the token is
  left out.
- Startup goes through `connecting`, optionally `installing`, then
  `checking` and `ready`. The `failed` state reports `missing`, `version`,
  `auth`, `host_key`, `unreachable`, `timeout` or `dropped`.
  Once setup or the second launch fails, **Connect again** posts
  `reconnect`.
- When a `ready` host drops, the server tries again by itself after 2, 4 and
  8 s; the state is `connecting` (or `checking`) all that time, and tree
  requests get 502 `remote_down`. A try that gets to `ready` starts the count
  again. After the third failed try the state is `failed`, with the problem of
  that try when it is `missing`, `version`, `auth` or `host_key`, else
  `dropped`. `reconnect` during a wait tries at once.
- Close (`sources/close`), and a stop of the local server, close the input of
  `ssh`; the server on the host ends with its input; after 5 s `ssh` gets
  SIGTERM, after 2 s more SIGKILL. A process that `ssh` left with the output
  open is not waited for more than 2 s. A wait to try again ends at once. When
  the local server is killed (SIGKILL), the pipe closes all the same, and the
  host and `ssh` end.

### Private Windows transport

The Windows host transport uses the system OpenSSH client in
`System32/OpenSSH`. It offers names from `%USERPROFILE%/.ssh/config` and
its includes inside `.ssh`. The picker skips wildcards, comments, links and
junctions. The desktop window and browser page use the same local API.

- If OpenSSH Client is missing, add it in **Optional features** in Windows Settings.
- For an unknown or changed host key, verify the fingerprint with the host
  owner before trusting it in a terminal. You can check the connection with
  `ssh -a <host>`. The page cannot accept a key.
- For login failures, configure a key or local agent that works without
  prompts. For connection failures, check the host name, network and SSH config.
- If setup stops, check the [host and account requirements](#what-connecting-installs).

One SSH connection carries tree requests and native
confirmation through private pipes. It inherits only those pipes. Strict
host key checks and batch mode apply. Agent, X11 and port forwarding, local
commands, automatic updates to known hosts and connection sharing are off.

The remote command checks the installed version and starts
`maior serve --ssh-stdio --no-open --exit-on-eof -- <path>`. This internal
mode accepts pipes or socket pairs on Linux and macOS. It opens no listener
and registers no desktop or agent session. The host checks API access inside
its own process. Its API key stays there. Only the local server receives
the browser's headers. Login banners and diagnostics are discarded after
checking for specific startup failures.

The server checks a fresh challenge, protocol version, access mode and
host status before it accepts requests. Up to 32 calls may be outstanding,
each with a distinct id and a 30-second timeout. The host accepts tree API
routes only. A malformed message, timeout or lost connection closes the
session and cancels pending calls and confirmation. A new session never
repeats a write. Closing a tree closes the SSH input. After at most five
seconds the Windows job ends any remaining child processes of that
connection. Unrelated SSH sessions are independent.

When deletion is enabled, `--allow-delete --confirm-remote` are both
required. Each question or cancellation line carries a
`maior-event <request-id>` prefix. Only an accepted delete of the
matching type can prompt the owner. Only the local confirmation channel
can send its answer.

### Delete on a host from the page

With `maior serve --allow-delete` on macOS or Windows, every host opened
from the page gets `--allow-delete --confirm-remote`. Each question appears
in the native dialog on this computer with the line "On <host>:" and the
name you typed. Local and remote requests share a single dialog. A second
question waits until the first is closed.

The dialog covers one item or the reviewed list. A stale list needs another
review. A disconnected host never falls back to local files. Without
`--allow-delete`, remote deletion is off. Linux has no local confirmation
dialog, so a Linux client can only view remote trees.

### Security of hosts in the page

- Only the page with the token of the local server can open a host. The host
  name passes a strict check (no `-` at the start, no space, no shell
  character) and comes right after `--`; the path is quoted for the shell of
  the host. No other part of the `ssh` call comes from the page.
- The page talks only to the local server. A Unix socket and its token stay
  in that server. On Windows the remote API key stays in the remote process.
- Requests to the host are built again from a fixed route table and the
  decoded parameters; a route that is not in the table never reaches the
  host. Answers must be JSON of at most 64 MiB.
- `ForwardAgent=no` and `ForwardX11=no`: the host does not get the use of your
  keys. `ControlPath=none`: no shared connection outlives the source.

## What is off on Linux

- A Linux client cannot approve local or remote removal. The CLI
  refuses `serve --allow-delete` and `ssh --allow-delete`. A Linux
  host can receive a removal request after confirmation on a Mac
  or Windows client.
- Reveal is unavailable. The API returns 501.
- The developer runner is for macOS.
- The CLI opens a browser with `xdg-open` only when `DISPLAY` or
  `WAYLAND_DISPLAY` is set.

Scans skip mounted filesystems by default. To include a mount under the
chosen folder, use `--cross` with the mount path. Relative arguments start
at the scanned folder. Linux kernels before 5.8 can miss bind mounts on
the same filesystem, which can count entries twice. For removal, a
Linux host must report mount roots or mount IDs through `statx`
so the server can check each step below the scan root.
Keep [rule files](rules.md#files) private and avoid group write access.

## How it works

- `ssh -T -o ExitOnForwardFailure=yes -o ServerAliveInterval=15
  -o ControlPath=none -o ForwardAgent=no -o ForwardX11=no
  -L 127.0.0.1:<local>:127.0.0.1:<remote> -- <host> <command>`.
  A matching helper needs one connection. Setup uses a separate non-interactive connection.
- The remote command checks `--version` at the manual and managed paths,
  then runs `maior serve --no-open --exit-on-eof --port <remote>
  --public-url <local origin> -- <path>`.
- The remote port is random in 20000–32767; when it is in use, the command
  tries another one (5 tries).
- `ssh` reads confirmation answers from a pipe. On Ctrl+C or SIGTERM the
  local command closes the pipe so the server on the host can stop. It
  waits up to five seconds for its SSH child to exit, requests termination
  and forces the child to stop after two more seconds if necessary. When
  SSH exits on its own, the command drains its last messages for up to two
  seconds even if another process still holds the output open.

### The confirmation channel

With `--allow-delete` the command on the host adds
`--allow-delete --confirm-remote` to `serve`. `serve` takes
`--confirm-remote` only with `--allow-delete --exit-on-eof --no-open`
(else exit code 2), on macOS and Linux. Then each delete asks through the
standard streams of the server:

- Question, one line on its standard output:
  `maior-confirm <id> <JSON>`. The id is 16 random hex digits, new for each
  question. The JSON has only numbers and paths, no text of the dialog: for
  one item `{"kind":"item","path":..,"dir":..,"allocated":..,"files":..}`,
  for a set `{"kind":"set","places":..,"allocated":..,"files":..,
  "largest":[{"path":..,"allocated":..}],"folders":[{"path":..,"places":..,
  "below":..}],"kept":..}`.
- Answer, one line on its standard input: `confirm <id> remove` or
  `confirm <id> keep`. Only `remove` with the id of the open question starts
  the removal. Another id, another word, an answer that came before the
  question and any other line count as nothing.
- `keep`, no answer in 130 s, a stop of the server or the end of its input
  keep everything; the server then writes `maior-confirm-end <id>`. The end
  of the input still stops the server.

Here `maior ssh` takes a `maior-confirm` line only after the URL line. It
checks it (at most 64 KiB, only the known fields, counts in range, at most 3
largest places and 8 folders, paths of at most 16 KiB), puts in the host
name that you typed, makes the text of the dialog here and writes the answer
to the input of `ssh`. A line that fails the check, or a question while a
dialog is open, gets `keep` at once. `maior-confirm-end` closes the open
dialog. Without `--allow-delete` a question gets no answer. The lines of the
channel never go to the terminal.

## Security of the standalone port forward

The remote server listens on loopback. Another user on that host can
connect to the port, so every API request requires the session token.
The token protects the local port too. Treat a startup URL like a password.
A browser launcher can expose it in the local process list. Use `--no-open`
on shared machines. A persistent token file on the host must be a regular
file owned by the account with mode 0600.

Only connect to hosts you trust. When removal is enabled, verify the
host name and target paths in the native dialog before approving.
A remote host can request a dialog about its files. The local client
builds the prompt and sends the decision over SSH. Cancel if any detail
is unexpected. Close the session if its startup URL was exposed and
replace any reusable token file.
