# Get Atlas Maior

This preview is available as source. There are no official installers,
binary archives or published checksums yet. The [build guide](../DEVELOPMENT.md#build-and-test)
lists prerequisites for all platforms. Run the commands below from the
repository root.

Desktop builds try to include [Linux SSH helpers](../DEVELOPMENT.md#linux-ssh-helpers).
If no helper is available the build warns and the SSH control is disabled.
Local scanning and review remain available.

[Windows](#windows) · [Ubuntu](#ubuntu) · [macOS](#macos) · [Uninstall](permissions.md#uninstall)

## Windows

Use an x64 Visual Studio developer PowerShell with CMake, Ninja, Node.js
and pnpm on PATH. The desktop app uses the [WebView2 runtime](windows-desktop.md#runtime).
The build downloads the pinned WebView2 SDK and checks its SHA-256 digest.

```powershell
cmake --preset release -B build/win-app -DMAIOR_WINDOWS_DESKTOP=ON -DMAIOR_BUILD_TESTS=OFF
cmake --build build/win-app --target AtlasMaior
.\build\win-app\src\AtlasMaior.exe
```

Keep the window and both command-line executables together. Choose a
small folder in **Places**. The regular scan runs without elevation.
[Windows build and checks](windows-desktop.md#build-the-window)

## Ubuntu

The desktop launcher targets Ubuntu 26.04 amd64 with Python 3, PyGObject,
GTK 3 and WebKitGTK. Install the [window dependencies](linux-desktop.md)
and select a C++23 compiler as described in the build guide.

```sh
cmake --preset release -B build/linux-app -DMAIOR_LINUX_DESKTOP=ON -DMAIOR_BUILD_TESTS=OFF
cmake --build build/linux-app --target maior
./build/linux-app/src/atlas-maior
```

Use the CLI on a headless machine. The Linux window supports review and
exclusions. Local file removal is disabled.

## macOS

Use an Apple silicon Mac with macOS 15 or newer and Xcode. The
[macOS guide](macos-desktop.md#build-a-local-candidate) lists the required
tools and explains local signing. Build the app and its companion CLI with

```sh
python3 packaging/macos/build.py
```

The build reports its output directory. The default signature is ad hoc.
Keep system protections enabled. For a terminal-only build, see the
[command-line instructions](../DEVELOPMENT.md#build-and-test).

## Release checks

Before distributing a package, verify its version, origin, signature and
[third-party notices](../THIRD_PARTY_NOTICES.md). Test installation, first
launch, offline use, upgrade and removal in a clean standard-user account.
Publish the exact filenames, signing status and SHA-256 checksums alongside
the verified files. A matching checksum confirms the bytes of a download.
It does not establish who built the package.

[First map](../README.md) · [Access and saved data](permissions.md)
