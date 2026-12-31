# Rules

A rule describes a file or folder in a scan. For example, a folder named
`build` next to `build.gradle.kts` can be Gradle output. A folder with the same
name inside a collection of photographs may have a different purpose.

Atlas Maior calls a matched item a **place**. Each place keeps its real name,
path and node ID. A rule adds a title, an explanation and the source of the
match. Some rules also give a place a descriptive name. Matching a rule
leaves files, review marks and exclusions unchanged.

## A first group

Save the following UTF-8 TOML file as `~/.config/maior/rules/workshop.toml`.
The group ID comes from the file contents. The full ID of the first rule is
`workshop/gradle-build`.

```toml
[group]
id = "workshop"
title = "Workshop"
description = "Project environments, build output and disk images."

[[rule]]
id = "gradle-build"
title = "Gradle build output"
kind = "folder"
name = "build"
next_to = ["build.gradle*"]
not_ancestor_name = ["node_modules"]
explain = "This project writes compiled classes and other Gradle artifacts here."

[[rule]]
id = "venv"
title = "Python virtual environment"
kind = "folder"
name = [".venv", "venv"]
inside = ["pyvenv.cfg"]
explain = "A Python environment with its own interpreter settings and packages."

[[rule]]
id = "images"
title = "Downloaded disk image"
kind = "file"
path = "~/Downloads/*.dmg"
explain = "A disk image in the Downloads folder."
```

With this file, `~/work/app/build` matches when `~/work/app/build.gradle.kts`
exists in the scan. The rule skips a `build` folder below `node_modules`.
The second rule matches either directory name only when it contains
`pyvenv.cfg`. The last rule matches files directly under Downloads.

Reload the rules or rescan to see changes. To check a match, open its
folder and inspect the rule title, explanation and source. The
[API reference](api.md#rules) covers the catalog, the list of recognized
places and navigation by node ID.

## Files

The server reads groups at startup, on each rescan and when rules are
reloaded. It reads `*.toml` files directly inside `~/.config/maior/rules/`
in filename order. A user group with the same ID as a built-in group
replaces that entire group. If two valid user files declare one group ID,
the first wins and the server reports the second as a duplicate.

The [built-in groups](../src/rules/builtin/) ship in the binary.

| Group ID | Data it describes |
| --- | --- |
| `macos` | On macOS, application data, logs, caches, device backups and development tools |
| [`linux`](#linux) | System software, possible swap files, package data, logs, desktop Trash, browser profiles and development tools |
| [`windows`](#windows) | System locations, temporary files, applications, browser profiles, graphics and build caches, JetBrains data and virtual disks |
| `developer-tools` | Checkouts, dependencies, environments and build directories |
| `claude` | Claude Code settings, transcripts, file history and desktop app data |
| `jetbrains` | IDE systems, settings, plugins, JetBrains Client and Toolbox |
| `jetbrains-internal` | Tools, workspaces and build data associated with the IntelliJ monorepo |

Each platform has its own group and the four common groups.
Built-in groups can also have files named
`<group>.<part>.toml` containing additional `[[rule]]` tables. Each user
file is a complete group.

### Group fields

A group file contains one `[group]` table, its `[[rule]]` entries and
optional `[lookup.<part>]` tables.

| Key | Required | Meaning |
| --- | --- | --- |
| `id` | Yes | A group ID of 1–64 lowercase ASCII letters, digits or hyphens |
| `title` | Yes | Display name of the group |
| `description` | No | Description of the data covered by this group |
| `draft` | No | A boolean indicating that the group is a draft |

### Rule fields

| Key | Required | Meaning |
| --- | --- | --- |
| `id` | Yes | Same syntax as a group ID, unique within this group |
| `title` | One of `title` or `title_from` | A short description of the place |
| `title_from` | See above | Local ID of a titled rule in this file, used in lists |
| `explain` | Yes | What the data represents and which tool uses it |
| `kind` | No | `file` or `folder`. Omit to match either |
| `home_child` | No | Allow `inside` or `next_to` rules to match a direct child of the home folder |
| `label` | No | Caption hint, one of `auto` (default), `name`, `title` or `both` |
| `entity` | No | `true`, `false` or a table defining a [named place](#named-places) |

Every rule also needs `name`, `path` or at least one exact name in
`inside`. An enabled `entity` and an explicit `label` cannot appear on the
same rule.

### Conditions

All conditions on a rule must hold. Most take a string or a nonempty
array of strings. The table describes how each condition treats an array.

| Key | Values | Match |
| --- | --- | --- |
| `name` | Names or globs | The item's name matches any value, at any depth |
| `path` | Absolute path patterns | The item's full path matches any pattern |
| `inside` | Names or globs | Each value matches a direct child of the folder |
| `not_inside` | Names or globs | No direct child matches any value |
| `next_to` | Names or globs | Each value matches a sibling of the item |
| `not_next_to` | Names or globs | No sibling matches any value |
| `folder_holds` | Pairs of exact names in the form `child/name` | Each `child` exists and is either a file or a directory containing `name` |
| `ancestor_has` | Exact names | One ancestor contains direct children with all these names |
| `ancestor_name` | Exact names | An ancestor has any of these names |
| `not_ancestor_name` | Exact names | No ancestor has any of these names |
| `ancestor_path` | One path pattern, as a string | An ancestor matches the pattern |

User rules compare names byte for byte, including case. Among built-in
rules only the Windows group's paths ignore case. A name cannot contain
`/`. In a glob, `*` matches zero or more bytes and `?` matches one byte.
A path uses `/` as its separator, including on Windows. It starts at `/`,
at a drive such as `C:/` on Windows, or at the user's home with `~/`.
A lone `~` names the home folder. Each component may contain globs.
A whole component `**` after a prefix matches any number of directories,
including none. For example, `~/work/**/out` matches both `~/work/out`
and `~/work/app/out`. Empty interior components, `.` and `..` are invalid.

The matcher knows the names and paths of folders above the scan root.
It cannot test the children of those folders, so `ancestor_has` requires
an ancestor in the scan. By default, a rule with `inside` or `next_to`
skips direct children of the home folder. This prevents a stray
`~/settings.gradle` from turning `~/.gradle` into a project match.

The built-in `developer-tools/git-checkout` rule uses `inside = [".git"]`,
`folder_holds = [".git/HEAD"]` and `home_child = true`. It recognizes a
checkout with a `.git` directory containing `HEAD` and a linked worktree
with a `.git` file. An empty `.git` directory does not qualify.

## Precedence

A node has at most one winning rule. Disabled rules take no part. For
each remaining candidate the matcher applies these tests in order.

1. User rules precede built-in rules.
2. A rule whose paths are all literal precedes one with wildcard paths.
   Both precede rules without a path.
3. More literal bytes win. For each path pattern, count the bytes other
   than `*` and `?`. The matcher uses the largest count. If the rule has
   no paths, it uses the name patterns instead.
4. More conditions win. Each of `name`, `path` and `kind` contributes
   one when present, as does each other condition key.
5. The earlier rule wins the remaining tie. Built-in groups follow the
   order in [Files](#files), with only the applicable OS group. User files
   follow filename order. Within a file, rules keep their written order.

A parent and child can both match. For example, a project may contain
`node_modules`, which in turn contains a second project and another
`node_modules`. Both appear in the list of places. A rule's place count
includes both matches. Its byte count includes the outer one only, so the
same bytes are counted once. Selecting just the inner project gives that
folder its own count. Different rules may cover overlapping data, so
their sizes cannot be added to find a disk total.

## Rules without a title

Some places are clearest under their original names. A rule with
`title_from` borrows a title for lists while each matched folder keeps
its own name. This complete group gives the children of `~/Lab/Projects`
a shared heading.

```toml
[group]
id = "lab-projects"
title = "Lab projects"

[[rule]]
id = "projects"
title = "Project directories"
kind = "folder"
path = "~/Lab/Projects"
explain = "Projects opened by the lab tools."

[[rule]]
id = "project"
title_from = "projects"
kind = "folder"
path = "~/Lab/Projects/*"
explain = "Files for the project named by this directory."
```

The referenced rule must have its own title and belong to this file.
A missing reference, a chain of references, or both a title and a
reference cause a load error. A title empty after text normalization
counts as absent. The API reports the borrowed `title` and
`"untitled": true`. Such rules accept only `auto` and `name` as label
hints. An untitled rule can define a named place if its `entity` table
provides an explicit `name`.

## Map names

The map and its index prefer the real folder name. A generated identifier
or hash can use an entity name or rule title for context. A path such as
`1/ult` can retain both components of a collapsed chain to distinguish it
from `2/ult`. The caption is separate from the path and node ID used to
open the item. The `label` field is a hint, and a match leaves the map's
type and age colours unchanged.

## Named places

Use `entity = true` to name a place with the rule title. An entity table
can derive a caption from the folder name or a small metadata file. Each
example below is a complete group.

| Entity key | Meaning |
| --- | --- |
| `name` | Caption template. Defaults to the rule title |
| `fallback` | Caption when a needed value is missing. Uses only `{folder}` and `{parent}` and defaults to `{folder}` |
| `split` | Pattern that divides the entire folder name into named parts |
| `key` | Template grouping places that describe the same thing. By default each place has its own key |
| `family` | A name shared by related entities, such as versions of a product |
| `unit` | A word for family members, such as `versions`. Requires `family` |
| `probe` | `line-file` or `json-key` |
| `file` | Metadata filename in the place. Required for either probe |
| `json_key` | Top-level JSON key. Required only for `json-key` |
| `gone_name` | Caption when a probe's path has been checked and is missing |

Templates can use `{folder}`, `{parent}`, parts declared in `split` and,
with a probe, `{probe}`. Unknown placeholders cause a load error.
Repeated spaces collapse to one. Each template or split pattern can
have up to 16 pieces, including literal text between placeholders.

A split part takes the form `{part}` or `{part:pattern}`. Its name begins
with a lowercase ASCII letter and contains up to 32 lowercase letters,
digits or underscores. The available patterns are `text` (default),
`letters` (ASCII), `digits`, `version` (a digit followed by digits or dots)
and `hex`. A part normally consumes at least one byte. Append `?` to the
pattern to allow an empty value. A `[lookup.part]` table translates the
extracted value. If a value needed for the name is missing from the
table, or the split fails, the fallback supplies the caption.

```toml
[group]
id = "lab-ides"
title = "Lab IDE data"

[lookup.product]
IntelliJIdea = "IntelliJ IDEA"
PyCharm = "PyCharm"

[[rule]]
id = "system"
title = "IDE version folder"
kind = "folder"
path = "~/Lab/Systems/*"
explain = "Indexes and system files for one IDE version."
[rule.entity]
split = "{product:letters}{version:version?}"
name = "{product} {version} · system"
fallback = "{folder} · system"
family = "{product} systems"
unit = "versions"

[[rule]]
id = "toolbox"
title = "Toolbox"
kind = "folder"
path = ["~/Lab/Apps/Toolbox", "~/Lab/Caches/Toolbox"]
explain = "Application data and cached resources for Toolbox."
entity = { name = "Toolbox", key = "lab-toolbox" }
```

For `IntelliJIdea2027.1` the first rule produces
“IntelliJ IDEA 2027.1 · system”. For `JetBrainsGo`, which has no product
lookup entry, it produces “JetBrainsGo · system”. The two Toolbox folders
share the key `lab-toolbox`. Their entity has a total and a count of
places. A nested place with the same key contributes to the count but
does not add its bytes twice.

### Probes

A probe reads a small file inside a matched folder. A `line-file` probe
uses the first line, trimming spaces and tabs. A `json-key` probe reads
the first string value of the specified top-level key. The `{probe}`
placeholder is the last component of the path in that value.

```toml
[group]
id = "lab-indexes"
title = "Checkout data"

[[rule]]
id = "output"
title = "Bazel output"
kind = "folder"
path = "~/Lab/Bazel/*"
explain = "Build output associated with one checkout."
[rule.entity]
probe = "line-file"
file = "DO_NOT_BUILD_HERE"
name = "Bazel output · {probe}"
gone_name = "Bazel output · {probe} (checkout is gone)"
fallback = "Bazel output"

[[rule]]
id = "index"
title = "Workspace index"
kind = "folder"
path = "~/Lab/Indexes/*"
inside = ["meta.json"]
explain = "Search data associated with one workspace."
[rule.entity]
probe = "json-key"
file = "meta.json"
json_key = "root"
name = "Index · {probe}"
fallback = "Workspace index"
```

For example, the value `/Users/me/work/widget` produces “Index · widget”.
A probe from a user rule displays only values beginning with `/`. The
server checks existence only for an unchanged path below the user's home
without `.` or `..` components. It walks the path from the home folder,
without traversing links or switching file systems. The existence field
is null when the check cannot be made. Only a confirmed missing path
selects `gone_name`.

The probe file must have a single plain name of up to 255 bytes, without
a slash or backslash. The server opens each directory below the scan
root without following links and stays on the root file system. It skips
folders the scan did not enter. The probe reads at most 4 KiB from a
regular file. Displayed facts have control and invisible characters
removed and are limited to 200 bytes. On macOS the rules thread avoids
downloading cloud-only content. **Windows currently uses the fallback
when a name needs a file probe.** Name splitting and lookups still work.

The rules thread names up to 5,000 places per pass, largest first.
It attempts up to 2,000 probes in the same order, checking a 250 ms
time budget between reads. When a probe fails or is skipped, a template
that needs `{probe}` uses its fallback. The underlying match remains visible.

### Linux

The [Linux group](../src/rules/builtin/linux.toml) matches exact, case-sensitive
paths. System locations such as `/usr/lib/modules` and `/var/lib/apt/lists`
start at the filesystem root. User locations such as `~/.cache/go-build`
refer to the scanning account's home directory. The names `/swapfile` and
`/swap.img` suggest possible swap files. Linux lists active swap areas in
[`/proc/swaps`](https://man7.org/linux/man-pages/man5/proc_swaps.5.html).

### Windows

The [Windows group](../src/rules/builtin/windows.toml) describes exact
files and directories. The profile, Local and Roaming AppData roots
remain unlabelled. The server asks
[SHGetKnownFolderPath](https://learn.microsoft.com/en-us/windows/win32/api/shlobj_core/nf-shlobj_core-shgetknownfolderpath)
for each [known folder](https://learn.microsoft.com/en-us/windows/win32/shell/knownfolderid)
separately. Windows, the native and x86 system and program folders,
ProgramData, per-user programs, the profile and both AppData folders can
have different paths. The current temporary directory comes from
[GetTempPathW](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-gettemppathw)
when the first available value of `TMP` or `TEMP` gives the same absolute path.

Only the embedded file treats the default paths as templates. It resolves
`/Windows` and `/Program Files (x86)` to their actual locations, for example.
The three system file patterns apply only at the root of the drive that
contains Windows. A paging file configured elsewhere will not match.
The group never searches for other installations. An invalid or missing
location disables only the affected matches. A user file replacing
`windows` gets ordinary `~` expansion and case-sensitive comparisons.

The usual `Temp` folder under Local AppData and a separate temporary
directory configured for this process both get a description. This also
covers a launcher that redirects temporary files to a sandbox. The NuGet
and installer log patterns follow the current temporary directory only.
These descriptions use the path and entry kind. They do not inspect file
contents, change the review list or grant removal rights.

| Windows location | Rule IDs and evidence |
| --- | --- |
| System drive root | [Windows image exclusions](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/dism-configuration-list-and-wimscriptini-files-winnext?view=windows-11) identify the three filenames. `hibernation-file` describes [hibernation and Fast Startup](https://learn.microsoft.com/en-us/windows/win32/power/system-power-states#hibernation-file-types). `paging-file` describes [memory paging and crash dumps](https://learn.microsoft.com/en-us/troubleshoot/windows-client/performance/introduction-to-the-page-file). `swap-file` describes [memory from suspended apps](https://techcommunity.microsoft.com/blog/askperf/windows-8--windows-server-2012-the-new-swap-file/375155). |
| Windows directory | `windows` uses the [Windows installation directory](https://learn.microsoft.com/en-us/windows/deployment/usmt/usmt-recognized-environment-variables). `system` and `system-x86` follow the [native system directory](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/nf-sysinfoapi-getsystemdirectoryw) and [32-bit file system redirection](https://learn.microsoft.com/en-us/windows/win32/winprog64/file-system-redirector). |
| Windows component and installer files | `component-store` describes [WinSxS and hard links](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/determine-the-actual-size-of-the-winsxs-folder?view=windows-11). `installer` describes the [Windows Installer cache](https://learn.microsoft.com/en-us/troubleshoot/windows-client/application-management/missing-windows-installer-cache). `update-downloads` covers [Windows Update staging](https://learn.microsoft.com/en-us/troubleshoot/mem/configmgr/update-management/track-software-update-deployment-process). |
| Program locations | `program-files`, `program-files-x86`, `program-data` and `user-programs` follow [Windows installation contexts](https://learn.microsoft.com/en-us/windows/win32/msi/installation-context) and [known folder identifiers](https://learn.microsoft.com/en-us/windows/win32/shell/knownfolderid). |
| ProgramData `_bazel` | `bazel-output` describes a [Bazel output user root](https://bazel.build/remote/output-directories). The [IntelliJ build configuration](https://github.com/JetBrains/intellij-community/blob/master/common.bazelrc) uses this location on Windows. The rule does not infer a particular checkout. |
| Temporary directories | `user-temp` follows the [usual per-user path](https://learn.microsoft.com/en-us/windows/deployment/usmt/usmt-recognized-environment-variables) and the resolved process path. `system-temp` covers [service and installer logs](https://learn.microsoft.com/en-us/defender-for-identity/troubleshooting-using-logs) under Windows. [Other system temporary paths](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-gettemppath2w) are possible. |
| Local `Packages` | `app-packages` describes [packaged app data](https://learn.microsoft.com/en-us/windows/uwp/get-started/fileio-learning-track) at the [per-user location](https://learn.microsoft.com/en-us/fslogix/troubleshooting-appx-issues). |

The [native checks](../tests/rules/windows_test.cpp) use generated trees
on several drives. The [embedded page check](../tests/desktop/windows_rules.mjs)
redirects Temp only for a test process, opens both explanations and toggles
the rules while a mark and an exclusion are present.

| Location in the user profile or application data | Rule IDs and evidence |
| --- | --- |
| Local `CrashDumps` | `crash-dumps` uses the default location for [Windows Error Reporting local dumps](https://learn.microsoft.com/en-us/windows/win32/wer/collecting-user-mode-dumps). |
| Temp `MSI?*.log` | `installer-log` follows the [Windows Installer naming convention](https://learn.microsoft.com/en-us/windows/win32/msi/logging) with at least one character after MSI. |
| Profile `.nuget/packages`, Local `NuGet/v3-cache`, Temp `NuGetScratch` | `nuget-packages`, `nuget-cache` and `nuget-scratch` correspond to [NuGet's expanded packages, HTTP cache and working files](https://learn.microsoft.com/en-us/nuget/consume-packages/managing-the-nuget-cache). |
| Local `npm-cache` and its `_logs` directory | `npm-cache` and `npm-logs` follow the npm defaults for [package data](https://docs.npmjs.com/cli/v8/commands/npm-cache/) and [command logs](https://docs.npmjs.com/cli/v11/using-npm/logging). |
| Local `pnpm/store` | `pnpm-store` follows the [pnpm 10 store location](https://pnpm.io/10.x/settings#storedir). |
| Local `pip/Cache` and `uv/cache` | `pip-cache` and `uv-cache` follow the defaults in [pip](https://pip.pypa.io/en/stable/topics/caching/) and [uv](https://docs.astral.sh/uv/reference/storage/). |
| Local `go-build` | `go-build` follows the [Go build cache](https://go.dev/src/cmd/go/internal/cache/default.go) under [UserCacheDir](https://pkg.go.dev/os#UserCacheDir). |
| Local `NVIDIA/DXCache` and `NVIDIA/GLCache` | `nvidia-shaders` describes the [compiled shaders](https://www.nvidia.com/content/Control-Panel-Help/vLatest/en-us/mergedProjects/nv3D/Manage_3D_Settings_%28reference%29.htm) in these two [locations documented by NVIDIA](https://nvidia.custhelp.com/app/answers/detail/a_id/5735). It makes no claim about the full NVIDIA folder or caches in other locations. |
| Local `Google/Chrome/User Data` | `chrome-data` follows the [Chrome user data directory](https://chromium.googlesource.com/chromium/src/%2B/HEAD/docs/user_data_dir.md). It covers the standard installation, excluding Beta, Dev, Canary and custom locations. |
| Local `Microsoft/Edge/User Data` | `edge-data` uses the parent of the [default Microsoft Edge profile](https://learn.microsoft.com/en-us/deployedge/edge-learnmore-create-user-directory-vars). It does not inspect individual profiles or read browser data. |
| Local `JetBrains` | `jetbrains-local` describes the parent of [versioned IDE system directories](https://www.jetbrains.com/help/idea/directories-used-by-the-ide-to-store-settings-caches-plugins-and-logs.html). IDE logs, Toolbox and IntelliJ Server workspaces retain their own descriptions. |
| Local `JetBrains/<product><version>`, its `log` folder, and the same product and version under Roaming | `ide-system`, `ide-logs` and `ide-settings` use the [JetBrains directory conventions](https://www.jetbrains.com/help/idea/directories-used-by-the-ide-to-store-settings-caches-plugins-and-logs.html). Only the product prefixes listed in the TOML match. |
| Local `JetBrains/Toolbox` and its `logs` folder | `toolbox` and `toolbox-logs` describe the local data directory and [Toolbox diagnostic logs](https://support.jetbrains.com/hc/en-us/articles/40154766198930-Toolbox-App-How-to-collect-Toolbox-App-logs). |
| Local `Docker/wsl` | `docker-wsl` follows Docker Desktop's [default WSL 2 engine directory](https://docs.docker.com/desktop/features/wsl/). A disk image at its recognized path retains a separate description. |
| Local `Docker/wsl/disk/docker_data.vhdx` or `Docker/vm-data/DockerDesktop.vhdx` | `docker-disk` matches the [Docker Desktop disk images](https://docs.docker.com/desktop/settings-and-maintenance/backup-and-restore/) at those two locations. |
| Local `Docker/log/vm/init.log` | `docker-log` follows the [Docker daemon log location](https://docs.docker.com/engine/daemon/logs/). |
| Local `Packages/<family>/LocalState/ext4.vhdx` | `wsl-disk` follows the [packaged WSL distribution layout](https://learn.microsoft.com/en-us/windows/wsl/vhd-size). The [package family](https://learn.microsoft.com/en-us/windows/apps/desktop/modernize/package-identity-overview) pattern requires an underscore and a 13-byte publisher ID. |
| Local `wsl/{guid}/ext4.vhdx` | `wsl-disk` also follows Microsoft's [default distribution location](https://github.com/microsoft/WSL/blob/0629695b0169b6148a5c7213688db8305aadbc83/src/windows/common/WslCoreConfig.cpp) and [distribution ID folder](https://github.com/microsoft/WSL/blob/0629695b0169b6148a5c7213688db8305aadbc83/src/windows/service/exe/LxssUserSession.cpp). The pattern checks [braces](https://github.com/microsoft/WSL/blob/0629695b0169b6148a5c7213688db8305aadbc83/src/shared/inc/stringshared.h), lengths and separators. |

The `intellij-server`, `intellij-workspace` and `intellij-instance` rules
describe the Local `JetBrains/IntelliJServer` layout. See the related
[server rules](../src/rules/builtin/jetbrains-internal.toml).
An opaque workspace identifier can display a descriptive caption.
A recognizable directory such as `demo-project` retains its own name.
The match makes no claim about individual files or the checkout behind
an identifier.

### JetBrains

The two draft groups [jetbrains](../src/rules/builtin/jetbrains.toml) and
[jetbrains-internal](../src/rules/builtin/jetbrains-internal.toml) cover
IDEs, supporting services and the IntelliJ monorepo. The paths in these
rules refer to the following roots.

| Data | macOS | Linux |
| --- | --- | --- |
| JetBrains caches | `~/Library/Caches/JetBrains` | `~/.cache/JetBrains` |
| Application data | `~/Library/Application Support/JetBrains` | `~/.local/share/JetBrains` |
| IDE settings | `~/Library/Application Support/JetBrains` | `~/.config/JetBrains` |
| Code Engine | `~/Library/Application Support/JetBrains/CodeEngine` | `~/.local/state/JetBrains/CodeEngine` |
| IDE CLI | `~/Library/Application Support/idecli` | `~/.local/state/idecli` |

| Matched location | What the rule describes |
| --- | --- |
| IDE version in the cache root | System data named by product and version. `index`, `caches`, `acp-agents` and `LocalHistory` have their own matches |
| IDE version under the settings root | Preferences, keymaps and plugins. Linux plugin folders under application data have a separate rule |
| `JetBrainsClient*` in caches | System data for one client build, grouped into the JetBrains Client family |
| `Toolbox` under application data and caches | Two locations with one entity key for the Toolbox app |
| `IDEA-U-<uuid>` under macOS application data or caches | A Toolbox channel. The pattern checks the lengths and separators of the five suffix parts |
| `Local`, `BuildCache`, `macos-vm-ui-tests` in macOS application data | Local data including NuGet restore data, build data and possible virtual machine UI test data |
| `Daemon` under application data and caches | Service data. The `bundles` folder under application data identifies program bundles separately |
| `RemoteDev` in caches | Remote project data. The `dist` subfolder identifies downloaded IDE backends |
| `IJ-Platform`, `java-cmd`, `private-packages-authorizer` in caches | Platform system files, build JDKs and private package sign-in data, respectively |
| `IntelliJServer` in caches | Language server data. Each `workspaces/*` holds indexes for one workspace. Each `instances/*` holds process settings, system data and a lock |
| IDE CLI and `fsp/shards/*` | IDE CLI sessions, preferences and logs, with a separate search index per directory |
| Code Engine | Language backend versions under `services`, shared service data and incomplete downloads under `downloads` |

Within the IntelliJ monorepo, a sibling `.ultimate.root.marker` identifies
`out` as build output and distinguishes development IDE folders such as
`system`, `test-system`, `config` and `test-config`. A community checkout
uses `intellij.idea.community.main.iml` next to `out` without that marker.

The built-in Bazel rules recognize output bases under
`MonorepoBazel` in the JetBrains cache root. A probe reads
`DO_NOT_BUILD_HERE` to name a checkout. The installation, repository
cache, shared disk cache, Bazelisk downloads and individual monorepo tool
versions have separate descriptions. Under `~/.cache/accio`, a
16-byte directory name and `meta.json` identify a per-tree index.
The `root` field supplies the checkout name. Other rules identify the
shared store and query history.

Branch Deck stores worktrees under `~/.branch-deck/pool`. For a directory
such as `main-4c86fbc5`, the rule uses `{repo}-{id:hex}` to display
“Branch Deck pool · main”. A checkout inside the pool still gets its own
Git and project matches.

## Settings

The server reads `~/.config/maior/settings.toml`. The `off` array contains
full rule IDs. A disabled rule cannot win a match, so another applicable
rule may appear instead. The cache preference controls the saved shape
of the previous scan. This example disables the image rule from the
[first group](#a-first-group) and turns off reading and writing that
shape from the next server start.

```toml
off = ["workshop/images"]

[cache]
last_scan = false
```

Omitting `off` enables all available rules. Omitting `[cache]` leaves
`last_scan` enabled by default. When you change one switch, the server
locks `settings.toml.lock` and rereads the file. This preserves switches
changed in other windows and a `last_scan = false` you entered since
opening the map. A change replaces the file with a private copy (mode
0600 on POSIX). Comments and formatting are lost on rewrite. Reloading
the settings or requesting a switch already set leaves the file intact.

If the settings file is invalid at startup, the server reports the error,
uses empty rule settings and disables the saved shape. A switch request
fails if the file cannot be read, the edited list would exceed the reader
limits or the lock stays busy for one second. The server leaves the file
and the window's current settings intact. Repair the file or restore a
backup before retrying a failed read.

## Validation

An unknown key, invalid value or duplicate rule ID causes the whole
group file to be skipped. The [group catalog](api.md#groups-and-rules)
reports the source filename, key, message and available line and column.
The server continues with the other groups.

- User files must be regular files. Links are refused. On POSIX the user
  must own the file and other users must have no write permission.
- The server reads up to 200 user group files. A file can be up to 1 MiB,
  with lines up to 4 KiB, dotted keys up to 16 parts and up to 2,000 array
  table headers. Each group file can contain up to 1,000 rules.
- Text fields such as titles and explanations are limited to 4,000 bytes.
  A list can hold up to 100 values. Visible descriptions normalize spaces,
  replace control characters with spaces and omit invisible formatting
  characters and slash look-alikes.

## Matching

Matching runs on a separate thread after a scan, a tree update or a rule
change. The matcher visits each node once, looks up names in a hash table,
follows path patterns under their starting folders and carries ancestor
facts down the tree. `GET /api/v1/status` reports the matching
state, revision and error count. Use the [recognized places endpoint](api.md#recognized-places)
to browse a group or the matches in one folder.
