# NTFS parity check

Use an ordinary Windows account on local NTFS with Python 3.9 or later
and an x64 Visual Studio developer PowerShell. From the repository root
build the release CLI and the small test-only companion with the same
sources and static runtime.

```powershell
cmake --preset release -B build/ntfs-parity -DCMAKE_TRY_COMPILE_CONFIGURATION=Release -DMAIOR_BUILD_TESTS=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build/ntfs-parity --target maior --parallel 3
./bench/windows/build_probe.ps1
python -B bench/windows/test_parity.py
python -B bench/windows/parity.py --rounds 9
```

With an existing web distribution, add `"-DMAIOR_WEB_DIST=$PWD/web/dist"`
to the configure command. The ordinary build uses the project's Node.js
and pnpm dependencies. The check has no option for a user directory.
It creates and cleans up only a temporary tree under `build/ntfs-parity`.

The default test runs only the ordinary walk. It uses
`scan --reader walk --threads 4 --files 1 --json` for timing.
The optional `--compare-mft` requests the Windows file-table reader.
It needs separate Windows approval. Use disposable test data and
start with `--rounds 1`. This requests
four one-time scans (the root, the subtree, warm-up and timed run). A refusal
ends the comparison. The companion process only checks the ordinary walk.
The CLI checks names and sizes in both modes. Physical IDs and stopping
mid-scan still need an independent check for a live elevated run.
The baseline uses no elevated access. This check
never issues a raw volume or MFT request itself.

## Measure one real scan

Use the same Release CLI, user, folder and file-record mode for both
commands. The example uses a test drive. The second command requests
Windows approval for a separate, read-only helper.

```powershell
maior scan --reader walk --diagnostics --files 1 -- 'D:/'
maior scan --reader mft --diagnostics --no-mft-timeout --files 1 -- 'D:/'
```

Each process builds the scan result in memory. It does not open a map,
load a saved preview or use progress estimates. Windows may reuse its
filesystem cache. Record the order of the runs. On a live drive, files can
change between commands.

- Compare `active_ms` and the root totals only after checking `reader`,
  `fallback` and `system_slept`. Elapsed time includes `approval_ms`.
  Active time excludes the wait for Windows approval.
- `mft_ms` includes helper startup, table loading, live index reconciliation,
  scope verification, transfer and decoding, excluding approval. The three
  stage timings are parts of this total. The helper sends them only with
  its final report. A zero value can mean that a stage was never reached
  or its report did not arrive.
- `scope_ms` includes access checks, live directory listings and concurrent
  streaming. `indexed_dirs`, `listed_dirs` and `denied_dirs` count those
  directories, including the root. `walk_ms` is the ordinary walk, which
  can also run after a failed attempt. Peak memory covers the CLI only.
- For a completed MFT scan, check that the `primary` counts under
  `listing_reasons` add up to `listed_dirs`. The `only` counts plus
  `multiple_reasons` should give the same total. Use `any` for prevalence
  with overlaps. `listing_ms` measures live reading inside `scope_ms`.
  Directory opens and transfer are separate. See the
  [reason definitions](../../docs/cli.md#why-a-directory-needed-a-live-listing).

The optional `--no-mft-timeout` lifts the three-minute limit for the
diagnostic scan after the private channel is authenticated. It does not
change UAC, connection setup, cancellation, metadata limits or the desktop.

## What is compared

- The fixture records exactly the names it creates. An independent
  read-attributes handle with reparse traversal disabled supplies each
  identity, logical size and allocation. For sparse and compressed files
  it also checks [GetCompressedFileSizeW](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getcompressedfilesizew).
  Failed attempts to create a special file are reported as skipped.
- The untimed CLI pass asks for every file and checks immediate child
  totals. A second ordinary scan without file records must agree. The
  companion checks all directories, parent relationships, directory
  identities and both sizes of each file in the scan result. Only the walker
  exposes file IDs to the test through its listing callbacks. The compact
  file records do not retain them. The reference travels in a private pipe.
  The companion returns counts only.
- The reference groups regular files by volume and full file ID within
  each scan. All names count. The reference compares paths one component
  at a time, in lexicographic UTF-8 byte order with case preserved.
  The first path gets both sizes from its handle. The other names get zero.
  One file has 513 names across the root and eight build folders. Another
  has a name outside the scan and an independent copy with the same bytes.
  The map check verifies the individual names and sizes, including aliases.
  `per_name_minus_unique` reports how much counting each name would add.
- A junction points to another generated folder outside the root.
  A sharing violation hides the contents of another branch without an
  ACL change. Cloud-tag checks use synthetic constants only. Neither a
  real cloud account nor a real denied profile is involved.
- The companion requests stop before scanning and again from the first
  ordinary listing callback. The API check starts a separate review-only
  helper on the generated tree and compares its map and child visibility.
  It issues no mark or removal request.
- The timing tree uses 128 groups of 32 folders with three files each.
  One warm-up precedes the measured rounds. Reader order alternates.
  The medians subtract approval time from the CLI scan timer. Memory is the CLI's
  peak working set. It excludes the separate reader's temporary memory. A
  fallback has a separate group and does not count as a fast sample.

The report contains aggregate counts, byte totals, timing and outcome
codes. A nonzero exit indicates a discrepancy or a failed check.
Compare each result with the ordinary walk on the same generated tree.

## In-memory decoder check

Pass the checkout containing `src/mft/protocol.cpp` to the companion
build. From the repository root, run the following commands.

```powershell
./bench/windows/build_probe.ps1 -DecoderRoot .
python -B bench/windows/parity.py --rounds 1 --check-decoder
```

The second executable calls `mft::receive` directly from the built scan
library or from the separate decoder checkout. Its input is a private
description of the same generated root and subtree, with remapped file IDs
and a synthetic volume.
Each alias enters the stream with its full handle sizes. The expected
sizes stay outside the stream. The checker verifies cancellation, parentage,
directory identities and direct totals, all file records and the denied listing.
Decoding without file records must produce the same totals.
`synthetic_decoder` compares those totals with the ordinary walk.
This option launches no broker or MFT reader.
It gives no evidence about the speed or visibility of a real MFT scan.
