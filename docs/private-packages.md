# Verify a private desktop candidate

The offline checker reads packages you have built locally. It checks files
without starting an installed app, mounting an image or publishing anything.
It needs no account credentials.

## Inputs

Use a single version and the same reviewed checkout for all builds.
For release builds, use [the same Linux SSH helper set](../DEVELOPMENT.md#linux-ssh-helpers)
and `MAIOR_SSH_BUNDLE=REQUIRED` (`--require-linux-ssh` on a Mac).
Record the source revision alongside the private build records. A shared
version number cannot prove that the binaries came from the same commit.

| Target | Build evidence |
| --- | --- |
| [Windows x64](windows-desktop.md#windows-packages) | Per-user MSI, portable ZIP, `windows-x64.json` and that folder's `SHA256SUMS`. Both packages must include the same CLI. When the checkout ships `maior-ntfs.exe`, both must contain that same helper. |
| [Ubuntu 26.04 amd64](linux-desktop.md#private-ubuntu-candidate) | DEB, CLI archive and that folder's `SHA256SUMS`. |
| [macOS 15+ arm64](macos-desktop.md#verification-on-a-mac) | DMG, its `.dmg.sha256`, JSON manifest and companion `Atlas Maior.app`. Run the Mac packager with `--check` on Apple silicon first. |

Keep the companion Mac app and native manifest from the same build as
the image. Only the Mac check mounts
the image, verifies its app and runs the window fixture. The offline
checker validates the supplied evidence and matching image digest. It
does not repeat Gatekeeper or notarization checks.

## Check one platform

For the full set or a Windows check use 64-bit Windows CPython 3.9–3.12
with the standard `msilib` module and Windows `expand.exe`. The other
platform checks need only Python 3.9 or later. Run from the repository
root. Set the example version and private directories to the actual
build outputs.

```powershell
$version = '0.1.0-alpha.3'
$windows = "build/packages/windows-x64-$version"
$ubuntu = 'build/linux-candidate'
$mac = "build/macos/AtlasMaior-$version-macos-arm64"
py -3.12 -IB scripts/private-candidate.py check --version $version --windows $windows
py -3.12 -IB scripts/private-candidate.py check --version $version --linux $ubuntu
py -3.12 -IB scripts/private-candidate.py check --version $version --macos $mac
```

A successful check prints a `platform-check` report and writes no output
package. A failure has a nonzero exit code and a short reason. Stop and
fix the build. Never rename an old package or edit its manifest to make
a check pass.

The checker verifies the exact checksum inventory, file types and
architectures, version markers, embedded UI, expected payload, matching
CLI bytes and licence texts. It checks the SHA-256 of the NTFS helper
against the digest embedded in the Windows CLI. The MSI database opens
read-only and its named cabinet is inspected in a temporary directory.
ZIP and tar members are read in memory. Unexpected archive paths,
duplicates, links and mismatched versions are refused.

The current Windows and Ubuntu profiles expect unsigned candidates.
Sign the final Windows helper **before** linking its digest into the CLI
if a signed Windows build is introduced. Update its validation profile
and verify the actual publisher on Windows before accepting signed files.
The Mac report records the app signature type, image signing, notarization
and the assessment on the build host. An ad hoc build is for private
testing only.

## Assemble for clean-system testing

After each native check, choose a fresh destination below an existing
private directory. Assembly stops if any platform, package component or
required evidence is missing. It never overwrites an existing destination.

```powershell
py -3.12 -IB scripts/private-candidate.py assemble --version $version --windows $windows --linux $ubuntu --macos $mac --out "build/private-$version"
```

The directory contains the five verified packages, the DMG checksum
file, `candidate.json` and a combined `SHA256SUMS`. It includes no loose
executables, app bundle, input directory names, build logs or raw
manifests. The generated inventory says `private-candidate` and
`clean_system_acceptance: pending`. Repeat assembly of the same files
produces the same inventory and digests.

The privacy filter checks for common credential and private path patterns
and matches packaged text to reviewed source files. Treat this as a check
on trusted build outputs. It cannot find every disclosure or authenticate
a downloaded executable. Inspect the contents and reports privately.

Before release, verify installation, launch, ordinary access and offline
use, updates and removal on clean systems. Exercise review, consent,
cancellation, agent and SSH behaviour with disposable data. Keep reports
free of personal names, paths, URLs and logs. A failed safety or install
check blocks release.

Use the [package checklist](downloads.md#release-checks) and follow
the [private reporting policy](../SECURITY.md). The [manual CLI archive
check](../DEVELOPMENT.md#releases) cannot publish the desktop candidate.

## Local tests

```powershell
py -3.12 -IB tests/packaging/candidate_test.py -v
```

These tests use generated files and inert binary headers. They never
install a package or run a packaged executable. A skipped Windows test
does not count as a full assembly check.
