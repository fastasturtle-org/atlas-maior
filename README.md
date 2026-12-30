<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/brand/mark/atlas-maior-mark-night.svg">
  <img src="docs/brand/mark/atlas-maior-mark.svg" alt="Atlas Maior ship with a map on its sail" height="80">
</picture>

# Atlas Maior

See what takes up space on a drive. Atlas Maior draws files and folders as
rectangles sized by their disk usage. Zoom into a build cache, compare
folders by age or trace a large file back through its parent folders.

[▶ Watch the film on YouTube (2:00)](https://youtu.be/DFUj9xVF_kk) · [Behind the film](#behind-the-film)

**Source preview.** Build the [command line and browser map](DEVELOPMENT.md#build-and-test)
or a desktop window for [Windows](docs/downloads.md#windows),
[macOS](docs/downloads.md#macos) or [Ubuntu](docs/downloads.md#ubuntu).
Installers are planned for a later release.

![A disk map of a sample media library. The Coast photo album takes 18.5 GB, slightly more than the entire Music folder at 18.3 GB.](docs/first-run/map.png)

*In this generated example, the Coast album alone takes slightly more space than the entire Music folder.*

## Try it locally

You need CMake 3.28 or later, Ninja, a C++23 compiler, Node.js and pnpm.
Run these commands from the repository root. On Windows use an x64 Visual
Studio developer PowerShell.

```sh
cmake --preset release -B build/preview -DMAIOR_BUILD_TESTS=OFF
cmake --build build/preview --target maior
./build/preview/src/maior serve src
```

The last command opens a map of the source directory in your browser with
file removal disabled. Keep the startup URL private. Press Ctrl+C to stop
the server. Local scanning works offline once built.

## Explore a folder

In the desktop app, choose **Open Folder…** to scan a folder you know.
Select a rectangle to see its size and path. Double-click a folder to look
inside. Use **Find** with Ctrl+K or ⌘K to
search by name. Switch from **Place** to **Age** to see when files last changed.
Use **Home** to choose a different folder in the same window. Each scanned
folder keeps its own review list. Choose **Rescan** after changing files
or granting access.

A scan can miss folders if your account lacks access or another volume
starts there. Check [coverage, permissions and saved data](docs/permissions.md)
before comparing the map with free space on the drive.

Marking an item adds it to **To delete** for review. You can undo a mark
or exclude a file inside a marked folder. On Windows and macOS, maps opened
from the app ask once per removal in a native dialog. **Delete forever**
bypasses the Trash or Recycle Bin. New maps from `maior open` and the Linux
window support review only.

## Use the command line

With `maior` on your PATH, run these in a folder you want to inspect.
The first command prints totals. The second opens the map.

```sh
maior scan .
maior open .
```

**Remote map.** Replace `studio` with a trusted SSH alias and `/srv/media`
with the folder you want to inspect. The host needs a matching version of
`maior`. Keep the startup address private. Press Ctrl+C to disconnect.
[Set up the host](docs/remote.md)

```sh
maior ssh studio /srv/media
```

**Local agent.** In an open folder that contains a subfolder named `Drafts`,
the following commands check the session, propose that subfolder for review
and read the list. Use a test folder and wait for its scan to finish.
The proposal changes the shared list. Only a person can approve removal.
[Local session reference](docs/cli.md)

```sh
maior status --tree . --json
maior set add --tree . --json -- ./Drafts
maior set list --tree . --json
```

## Behind the film

[![Watch Atlas Maior. A lighthouse shines across a disk map as a sailboat heads out to sea.](docs/brand/film.jpg)](https://youtu.be/DFUj9xVF_kk)

In the film, a cartographer clears two build caches to open a channel for a
sailboat. The [film’s source code](https://github.com/fastasturtle/atlas-maior-film)
draws every frame and generates the music, waves and keystrokes.

## Help and reference

- [Desktop builds](docs/downloads.md) · [Uninstall and remove saved data](docs/permissions.md#uninstall)
- [How the app recognizes folders](docs/rules.md) · [Build and test](DEVELOPMENT.md#build-and-test) · [Command reference](DEVELOPMENT.md#commands)
- [Report an ordinary bug with a made-up example](.github/ISSUE_TEMPLATE/bug.md) · [Report a security problem privately](SECURITY.md)
- [MIT licence](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)
