# The Atlas Maior ship

The blue sail, white sail with a disk map, coral pennant and hull share
a single drawing in [`scripts/ship.py`](../../../scripts/ship.py). Product
builds use the included assets.

![The ship on light and dark backgrounds, from app to tab sizes](preview.png)

## Regenerate

From the repository root on macOS, run `scripts/make-icons.sh` with
Python 3, `rsvg-convert` (Homebrew librsvg) and `iconutil` installed.
The script regenerates the icons, previews and inline header illustration.

- The header in `web/index.html` uses the compact transparent ship. The hull
  follows the text colour and the flag uses the page accent.
- The [day](../mark/atlas-maior-mark.svg) and [night](../mark/atlas-maior-mark-night.svg)
  marks are transparent. The PNG is the day mark at 256 px.
- The app icons have a navy background. Both sets include SVG and PNG at
  16, 24, 32, 48, 64, 96, 128, 256, 512 and 1024 px. Below 96 px the lines
  are heavier. At 16 and 24 px the sail colours replace the fine grid.
- macOS uses `assets/icon/AtlasMaior.icns` in the bundle and welcome window.
  The Windows executable and installer use `assets/icon/AtlasMaior.ico`.
  Linux installs the light PNGs in the hicolor icon theme.
- The browser uses `web/public/favicon.ico` (16, 32 and 48 px) and
  `web/public/favicon-32.png`.

![Transparent marks, compact header and magnified small icons](preview-extra.png)
