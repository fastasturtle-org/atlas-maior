# Licences and third-party notices

Atlas Maior is distributed under the [MIT licence](LICENSE).
The original copyright and permission notices are in the linked
licence texts and must remain with distributed copies.

## Included libraries

| Component | Use | Licence and notice |
| --- | --- | --- |
| cpp-httplib 0.70.0 | Local HTTP server | [MIT licence](third_party/cpp-httplib/LICENSE) |
| toml++ 3.4.0 | Rule and settings files | [MIT licence](third_party/tomlplusplus/LICENSE) |
| Microsoft.Web.WebView2 1.0.4443.33 | Windows desktop loader only | The [desktop build](cmake/windows-desktop.cmake) pins the SDK and copies its `LICENSE.txt` and `NOTICE.txt` unchanged. |

## Unicode data

The generated [case-folding table](src/util/fold_table.inc) uses
[Unicode 16.0.0 CaseFolding.txt](https://www.unicode.org/Public/16.0.0/ucd/CaseFolding.txt).
The [pictograph table](src/util/emoji_table.inc) uses
[Unicode 17.0.0 emoji-data.txt](https://www.unicode.org/Public/17.0.0/ucd/emoji/emoji-data.txt).
The [Unicode License v3](third_party/unicode/LICENSE) covers these data.
Keep this notice and the licence text with copies of the tables or their
associated documentation.

## Where to find the notices

These are the packaging layouts for local builds. Before distributing
binaries, check the notices in the actual packages and include the
Unicode licence with the distribution or its documentation.

- **Windows MSI** includes `licenses/LICENSE`, `cpp-httplib.txt`,
  `tomlplusplus.txt`, `WebView2-LICENSE.txt` and `WebView2-NOTICE.txt`
  in the installed application's `licenses` folder. The portable ZIP
  includes the three MIT notices and contains no WebView2 loader.
- **Ubuntu DEB** combines the MIT notices in
  `/usr/share/doc/atlas-maior/copyright`. The CLI archive includes
  `LICENSE` and the two library notices under `licenses/`.
- **macOS app** places `LICENSE` in `Contents/Resources/` and the two
  library notices in `Contents/Resources/licenses/`.

## Platform components and development tools

The operating system supplies its own runtime components under their
respective terms. These include WebView2 Evergreen on Windows, Python 3,
PyGObject, GTK and WebKitGTK for the Ubuntu window, and AppKit,
Foundation and WebKit on macOS. SSH connections use the system's OpenSSH
client. The Windows builds link the Microsoft C++ runtime statically.

The web interface is built with TypeScript and Vite. Node.js, pnpm and
the browser test tools are development dependencies. Catch2 is used
for tests. Running a packaged copy needs none of those build tools.

[Package and verification guide](docs/downloads.md) · [Developer reference](DEVELOPMENT.md)
