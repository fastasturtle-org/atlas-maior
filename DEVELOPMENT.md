# Building Atlas Maior

Build the C++23 command-line application first. It embeds the [web interface](web/README.md)
and serves a local map. A desktop build also adds a native window and folder picker.
For a first tour, see the [README](README.md). For local data and permission details,
see [Permissions and saved data](docs/permissions.md).

## Build and test

Use CMake 3.28 or newer, Ninja, a C++23 compiler, Node.js and pnpm.
Run commands from the repository root as an ordinary user. The first
configure downloads Catch2 for tests. The build installs web dependencies
from the frozen lockfile. See the [CI workflow](.github/workflows/ci.yml)
for the versions used in automation.

| Platform | Toolchain | Desktop build |
| --- | --- | --- |
| macOS | Xcode with Apple Clang and the command-line tools | [Apple silicon, macOS 15+](docs/macos-desktop.md#build-a-local-candidate) |
| Linux | GCC 14 or newer with C++23 support, including `<print>` | [Ubuntu, GTK 3 and WebKitGTK](docs/linux-desktop.md#build-from-source) |
| Windows x64 | Visual Studio 2022 17.10 or newer with MSVC, using an x64 developer prompt | [Windows and WebView2](docs/windows-desktop.md#build-the-window) |

Keep the checkout path short on Windows. The `release` preset produces
the CLI and tests. The desktop guides above describe the extra options
and platform dependencies for the windows.

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

Try a small folder, such as the source directory in this checkout.

```sh
build/release/src/maior scan src
build/release/src/maior serve src
```

In Windows PowerShell, use `.\build\release\src\maior.exe` in place of
`build/release/src/maior`. Keep `maior-ntfs.exe` alongside the Windows CLI
if you need the [optional NTFS reader](docs/windows-desktop.md#scan-a-local-ntfs-drive).
The default walk runs without elevation. Keep the startup URL private
and stop the foreground map with Ctrl+C.

### Build options

Pass these options to the configure command. Use a fresh build directory
when changing the compiler, platform or package configuration.

| Option | Effect |
| --- | --- |
| `-DMAIOR_BUILD_TESTS=OFF` | Skip test binaries and the Catch2 download. |
| `-DMAIOR_WEB_DIST=/absolute/path/to/web/dist` | Embed a prebuilt web UI. The native build can run without Node.js and pnpm. |
| `-DMAIOR_WEB=OFF` | Build the CLI and API with a placeholder page. Desktop builds require the UI. |
| `-DMAIOR_VERSION=1.2.0` | Set the version reported by `maior --version`. The default comes from `CMakeLists.txt`. |
| `-DMAIOR_STATIC_RUNTIME=ON` | Link libstdc++ and libgcc statically on Linux. |
| `-DMAIOR_STATIC=ON` | Link the full program statically on Linux. |
| `-DMAIOR_SSH_BUNDLE=AUTO` | Try to include Linux SSH helpers. This is the desktop default. CLI-only builds default to `OFF`. |
| `-DMAIOR_SSH_BUNDLE=REQUIRED` | Fail the build unless both Linux SSH architectures are available. Use this for release builds. |
| `-DMAIOR_SSH_LINUX_DIR=/path/to/linux-hosts` | Use a verified helper set from a trusted build of the same version and source revision. |

The `debug` preset builds without optimization. On macOS and Linux,
the `asan` preset checks address and undefined behavior errors, and
`tsan` checks threaded tests. Repeat the three CMake and CTest commands
above with the desired preset name. Platform-specific tests run only on
eligible systems.

### Linux SSH helpers

The desktop target builds the local CLI and can embed static Linux
executables for `x86_64` and `aarch64`. The helpers share the version
and compiled map of the local build. They contain no nested copies.
The [connection procedure](docs/remote.md#what-connecting-installs)
runs entirely from the installed application.

Automatic detection uses Python 3.9+, CMake 3.28+, Ninja and an installed
Linux GNU C++ toolchain (GCC 14+ with static libraries) per architecture.
On Linux it can use native G++ and a cross compiler. On Windows it can
use an existing Ubuntu installation in WSL. Choose a distribution with
`-DMAIOR_SSH_WSL=Ubuntu` or disable WSL with `-DMAIOR_SSH_WSL=OFF`.
Use `MAIOR_SSH_TOOLCHAIN_DIR` for an additional directory containing
the compilers. The build never installs a toolchain or starts Docker.
Without an image the build warns and the UI disables SSH. A partial set
supports only the included architectures for automatic installation.

To prepare a release set on Linux, select one version for all platforms.

```sh
cmake --preset release -B build/hosts -DMAIOR_BUILD_TESTS=OFF -DMAIOR_VERSION=0.1.0-alpha.9 -DMAIOR_SSH_BUNDLE=REQUIRED
cmake --build build/hosts --target maior-linux-hosts
```

From `build/hosts/linux-hosts` copy just `manifest.json`,
`maior-linux-x86_64` and `maior-linux-aarch64` to a trusted directory.
Use that directory with `MAIOR_SSH_LINUX_DIR` on Windows and Linux or
`--linux-hosts` with the Mac packager. Set the same version and require
both helpers. The importer checks ELF headers, architecture, static
linkage, the embedded UI, version and SHA-256 without running foreign
code. Verify the origin of the manifest separately.

### Web checks

```sh
cd web
pnpm install --frozen-lockfile
pnpm test
pnpm build
pnpm e2e
```

The last command needs Chrome. It uses generated data by default.
See [Browser checks](web/README.md#browser-checks). Run the remaining
examples in this guide from the repository root.

### Test support

Shared helpers in `tests/support/` cover disk fixtures, API checks and process control.

| File | What it gives |
| --- | --- |
| `temp_dir.h` | `TempDir` (removed at the end), `TempHome` (`$HOME` for a test) |
| `files.h` | write files of a size, scripts, file times; `run_command`; size on disk |
| `fixture.h` | a small tree of known sizes with a sparse file; `du_k` |
| `disk_tree.h` | real trees from presets with a manifest of what was made (below) |
| `sample_tree.h` | the small hand-made tree, `random_tree` and `find_child` (in memory) |
| `synthetic_tree.h` | a home-like tree of any size, in memory, the same for each seed |
| `delete_fakes.h` | a confirmation that answers without a dialog, scans that wait |
| `counting_memory.h` | a memory resource that counts, and one that fails |
| `wait.h` | `wait_until(condition)`: polls with a deadline, for files and processes |
| `json_body.h` | `json(response)`, `error_code(response)` with a clear failure |
| `ports.h`, `find_dir.h` | a free port; the directory of a scan at a path |

`DiskTree` creates disposable folders and a manifest with expected scan
totals. The presets include sparse files, links, deep trees, unusual names
and a synthetic home. To generate a fixture manually, choose a fresh
destination. The removal command accepts only folders the tool created.

```sh
build/release/tests/maior-maketree --list
build/release/tests/maior-maketree build/example-tree --preset random --seed 3 --files 20000
build/release/tests/maior-maketree --remove build/example-tree
```

`query_tests "[.bench]"` measures search, treemap and the breakdowns on 5 M
synthetic nodes (`MAIOR_BENCH_NODES` sets the size).

### Tree layouts

The [layout tests](tests/layout/) compare alternative in-memory layouts
with the product tree, checking each field and query. Use `layout-bench`
to measure a generated tree. A disk dump contains actual names and must
stay out of source control.

```sh
build/release/tests/layout-bench run synth:1000000:1
```

## Build and CI

The [CI workflow](.github/workflows/ci.yml) runs the web tests and
builds the interface. Pull requests also check formatting. A push to
`main` runs the Linux release build and tests. Documentation-only
changes are excluded by the workflow's path filters.

For a manual Linux and macOS check, choose `linux-macos` under **Actions →
CI → Run workflow**. Both platforms share one web build. This target checks
desktop navigation policies and type-checks the Swift app. Window tests
and packaging have separate instructions in the platform guides.

The other choices are `linux`, `macos`, `asan`, `tsan` and `all`.
CI omits the slow layout tests under ASan. Run the Linux tests under an
ordinary account to exercise permission failures.

Use clang-format 20.1.7. From a POSIX shell in a Git checkout, check
the first-party C++ sources with the following command.

```sh
git ls-files -z -- '*.cpp' '*.h' ':!:third_party/**' | xargs -0 clang-format --dry-run --Werror
```

## Releases

This repository provides source and packaging tools. See
[package status](docs/downloads.md) for distribution information.
Build desktop packages on [Windows](docs/windows-desktop.md#windows-packages),
[Ubuntu](docs/linux-desktop.md#private-ubuntu-candidate) or
[macOS](docs/macos-desktop.md#verification-on-a-mac).
[Check matching artifacts offline](docs/private-packages.md) before
testing those files on clean systems.

The [manual CLI archive workflow](.github/workflows/release.yml) builds
test archives for Linux x86-64, Linux arm64 and macOS arm64. It has read-only
repository access and no publication step. Its macOS CLI has no Developer
ID signature or notarization. See [the portable CLI guide](docs/portable-cli.md).

For SSH, see [automatic setup and manual installations](docs/remote.md).

## Commands

Use `maior --help` for the command list and `maior <command> --help` for its options.
`maior --version` prints the version.

### Local sessions

```
maior open . --json --wait
maior status --json
```

Open brings an existing local map to the front or starts a session for
the exact folder. Use `--no-open` to skip the window and browser. Status
lists the current user's local sessions without a new scan. See
[Local sessions](docs/cli.md) for the JSON format, lifecycle and exit codes.

To propose items for review in a running local session, use its `tree` id.
The map picks up the changes. Only a person can confirm removal.

```
maior set add --tree l-0123456789abcdef --json -- ./build ./out
maior set list --tree l-0123456789abcdef --json
```

### scan

```
maior scan [OPTIONS] <PATH>
```

| Option | Effect |
| --- | --- |
| `--json` | Print the summary as JSON. |
| `--threads <N>` | Set worker threads. The default uses the performance core count, capped at eight. |
| `--files <N>` | Collect file records and list the N largest files. |
| `--diagnostics` | Print [aggregate scan timings and counters](docs/cli.md#scan-diagnostics). |
| `--reader walk`, `--reader mft` | Choose the ordinary walk or request a read of the local NTFS file table on Windows. |

The summary has totals for the path and each direct child, the errors (say, a
directory without read permission), wall time and CPU time.

### serve

```
maior serve [OPTIONS] <PATH>
```

| Option | Effect |
| --- | --- |
| `--no-cache` | Skip reading and saving the last scan preview for this run. |
| `--standalone` | Run a separate server outside local session discovery. |
| `--no-open` | Leave the browser closed. |
| `--threads <N>` | Set the worker count as for `scan`. |
| `--port <N>` | Select a port on `127.0.0.1`. By default the system chooses a free port. |
| `--public-url <URL>` | Accept the address of a local proxy and print that address. |
| `--token-file <FILE>` | Read or create a private token file for a stable URL. |
| `--allow-delete` | Allow requests for permanent removal after native confirmation on macOS and Windows. |
| `--reader mft` | Request the Windows NTFS reader for the first local scan. Rescans use the ordinary walk. |
| `--exit-on-eof` | Stop when standard input closes. SSH uses this mode. |

The server prints its loopback URL first. Treat this URL as a credential.
A browser command line can expose it to other users of a shared computer.
Use `--no-open` to keep it out of the browser launch command. Stop a
foreground session with Ctrl+C.

The first scan can display a pale preview of the previous map. This
preview contains block sizes and nesting, timestamps and salted path
hashes, without file names. The scanner can look up matching names
again on disk. **Forget the last scan** removes the saved preview for
this folder. The next scan can save another one.

To disable preview caching, add the following to `~/.config/maior/settings.toml`.

```toml
[cache]
last_scan = false
```

An existing preview remains until forgotten. Scan estimates are stored
separately. For SSH maps, the remote host stores the settings and previews.
See [saved data](docs/permissions.md#saved-data) for all locations.

On Windows, the API uses forward slashes and the interface shows native
paths. Use `maior serve C:/` for the entire C drive. A bare `C:` selects
the current directory on that drive. Both `serve` and `scan` warn about this.
Settings default to the account profile. The scanner skips traversal
through reparse points, including junctions and mounted volumes.

On Linux, `xdg-open` needs a graphical display. For a terminal-only host
use `--no-open` or connect over SSH. Standalone Linux sessions support
review without permanent removal.

### Mounted volumes

Use `--cross <DIR>` once per additional mount point with `scan`, `serve`,
`ssh`, `runner scan` or `runner serve`. A relative directory starts below
the scanned folder. A nested mount needs its own option.

On Linux and macOS, select a skipped mount in Partial map to read just
that folder and add it to the current map. This also works on an SSH host.
The map keeps its original root. Rescans in the same session include the
added mounts. A new session starts with the command-line options again.
System mounts stay excluded. See [the map API](docs/api.md) for the
status and cancellation behavior.

The disk bar reports space on the original volume. The map can include
bytes from several volumes. Removal stays on the original file system.

On Linux, kernels before 5.8 can miss bind mounts on the same filesystem.
Windows reparse points stay outside the scan even with `--cross`.

### ssh

```
maior ssh [OPTIONS] <HOST> [PATH]
```

| Option | Effect |
| --- | --- |
| `--no-open` | do not open the browser |
| `--port <N>` | local port on `127.0.0.1` (default: a free one) |
| `--public-url <URL>` | address of a local proxy in front of the local port |
| `--threads <N>` | scan threads on the host |
| `--token-file <FILE>` | token file on the host, as for `serve` |

The remote server scans the chosen directory or the remote home folder
when no path is supplied. The local client prints and opens the forwarded
URL. Ctrl+C ends the connection. For host installation, access and
optional remote removal, see [SSH](docs/remote.md).

### runner

```
maior runner probe [--json]
maior runner scan <PATH> [--json] [--threads <N>] [--files <N>]
maior runner bench <PATH> [--runs <N>] [--cold] [--tool <NAME>] [--threads <N>]
maior runner serve <PATH> [--no-open] [--threads <N>] [--port <N>]
                            [--public-url <URL>] [--token-file <FILE>] [--allow-delete]
```

Each form also takes `--timeout <SECS>`. See Runner below.

### maior-bench

```
maior-bench <PATH> [OPTIONS]
maior-bench --list-tools
```

| Option | Effect |
| --- | --- |
| `--runs <N>` | measured rounds after one warm-up run of each tool (default 5) |
| `--cold` | Measure a single run without warm-up. Requires `--tool`. |
| `--tool <NAME>` | only this tool: `maior`, `maior-files`, `du`, `gdu`, `dua` or `pdu` |
| `--threads <N>` | worker threads of maior |
| `--maior <FILE>` | measure this maior build; given more than once, the builds run in the same rounds as `maior@A`, `maior@B`, ... |
| `--out-dir <DIR>` | directory for the report (default `bench/results`) |
| `--runner` | let the signed runner do the run, with its Full Disk Access |
| `--timeout <S>` | time limit for `--runner` in seconds (default 21600) |
| `--list-tools` | print which tools are present and exit |

On macOS and Linux, `maior-bench` measures elapsed time, memory and CPU
usage in interleaved rounds. Unavailable tools are skipped. The Markdown
report includes the selected path and commands. Keep reports private
unless you have reviewed and removed identifying information.

See [Windows scan comparisons](bench/windows/README.md) for the NTFS test tools.

## Delete

CLI sessions default to review. Where enabled, removal bypasses the
Trash or Recycle Bin. The server requires native confirmation for a single
item or the entire reviewed list. The prompt names the remote host when
applicable. Cancel is the default.

The server checks scan and item identity, the boundaries of the scanned
folder and protected system locations. In a Windows drive map, a person
can [review an eligible folder with a different owner](docs/windows-desktop.md).
An exception applies only through the reviewed list. Neither the shortcut
nor an agent proposal can grant the exception on its own.

After removal a partial result can require a rescan. Surviving hard links
can keep data allocated. Read [permissions and saved data](docs/permissions.md)
and the [map API](docs/api.md#the-delete-set) before changing this code.

## Code layout

| Module | Role |
| --- | --- |
| `util` | JSON writer and reader, UTF-8, case folding, number parsing, Unix time, file descriptors |
| `scan` | the parallel directory walk: totals, errors, file records, hard links |
| `os` | Platform-specific operations declared in `src/scan/os.h`, including directory reads and native confirmation |
| `tree` | the scanned tree as flat read-only node arrays, built once per scan; prune after a delete |
| `treemap` | the squarified layout of a list of sizes in a box |
| `query` | node, children, path, treemap, breakdown, search and file type groups of a subtree; age classes |
| `rules` | the rule file format, the catalog of groups, the compiled rule set and the walk that matches it |
| `api` | request to response, no sockets: the route table, parameters, JSON bodies, access checks |
| `http` | the HTTP transport on `127.0.0.1` |
| `removal` | delete: protected items, the check of a target, the walk that removes, the dialog text, the To delete list |
| `server` | scan state, rescan, delete jobs, the To delete list file, rule work, state files, the embedded page |
| `cli` | Command-line parsing, local sessions, review proposals and scan, serve, SSH and runner commands |
| `bench` | the benchmark of `maior-bench` |
| `runner` | the client and the signed runner app: request and result files, the lock, probe, serve |

The `maior` executable joins the modules in `src/cli/main.cpp`. Tests are grouped by module under `tests/`.

## Runner

This optional macOS development tool is separate from the desktop app.
Ordinary scans need no runner. Access to protected data requires explicit
authorization. The runner is a separate app that can probe, scan, benchmark
and serve under its own permissions.

```
maior runner probe
maior runner scan ~
maior runner serve ~
build/release/src/maior-bench ~ --runner
```

See [setup, use and removal](docs/runner.md). The optional runner is
intended for developers who understand the scope of Full Disk Access.

See [licences and third-party notices](THIRD_PARTY_NOTICES.md) for
the libraries used by the build.
