#!/bin/sh
# Builds the icon files of Atlas Maior from the ship in scripts/ship.py.
# Usage: scripts/make-icons.sh
#
# Writes:
#   web/index.html                                  inline ship in the map header
#   docs/brand/{icon,mark}                          SVG drawings and preview sheets
#   docs/brand/icon/{light,dark}/atlas-*-<N>.png   each drawing at its own size
#   assets/icon/AtlasMaior.icns                     macOS, from the light set
#   assets/icon/AtlasMaior.ico                      Windows, 16 to 256 px, from the light set
#   web/public/favicon.ico, web/public/favicon-32.png   the icon of the page
#   docs/brand/mark/atlas-maior-mark.png            the flat mark, 256 px high
#
# Needs rsvg-convert (Homebrew librsvg), iconutil (macOS) and python3. No network.
# The built files are in git, so a build of the product does not need these tools.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
icon="$repo/docs/brand/icon"
light="$icon/light"
assets="$repo/assets/icon"
public="$repo/web/public"
mark="$repo/docs/brand/mark"

for tool in rsvg-convert iconutil python3; do
  command -v "$tool" > /dev/null || { echo "$tool is missing" >&2; exit 1; }
done

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

python3 "$repo/scripts/ship.py"

for theme in light dark; do
  for size in 16 24 32 48 64 96 128 256 512 1024; do
    rsvg-convert -w "$size" -h "$size" "$icon/$theme/atlas-$theme-$size.svg" \
      -o "$icon/$theme/atlas-$theme-$size.png"
  done
done

# Each slot takes the drawing made for its pixel size: icon_16x16@2x is the 32 px drawing.
set_dir="$work/AtlasMaior.iconset"
mkdir "$set_dir"
for pair in 16x16:16 16x16@2x:32 32x32:32 32x32@2x:64 128x128:128 128x128@2x:256 \
  256x256:256 256x256@2x:512 512x512:512 512x512@2x:1024; do
  cp "$light/atlas-light-${pair#*:}.png" "$set_dir/icon_${pair%:*}.png"
done
mkdir -p "$assets"
iconutil -c icns "$set_dir" -o "$assets/AtlasMaior.icns"

# An ICO file holds each size as a whole PNG file (Windows Vista and later read them).
make_ico() {
  python3 - "$@" << 'EOF'
import struct
import sys

out, pngs = sys.argv[1], sys.argv[2:]
images = []
for path in pngs:
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
        sys.exit(f"{path}: not a PNG file")
    width, height = struct.unpack(">II", data[16:24])
    if width > 256 or height > 256:
        sys.exit(f"{path}: larger than 256 px")
    images.append((width, height, data))

header = struct.pack("<HHH", 0, 1, len(images))
offset = len(header) + 16 * len(images)
entries = b""
for width, height, data in images:
    # 0 in a size byte means 256.
    entries += struct.pack("<BBBBHHII", width % 256, height % 256, 0, 0, 1, 32, len(data), offset)
    offset += len(data)
with open(out, "wb") as f:
    f.write(header + entries + b"".join(data for _, _, data in images))
EOF
}

make_ico "$assets/AtlasMaior.ico" \
  "$light/atlas-light-16.png" "$light/atlas-light-24.png" "$light/atlas-light-32.png" \
  "$light/atlas-light-48.png" "$light/atlas-light-64.png" "$light/atlas-light-256.png"

mkdir -p "$public"
make_ico "$public/favicon.ico" \
  "$light/atlas-light-16.png" "$light/atlas-light-32.png" "$light/atlas-light-48.png"
cp "$light/atlas-light-32.png" "$public/favicon-32.png"

rsvg-convert -h 256 "$mark/atlas-maior-mark.svg" -o "$mark/atlas-maior-mark.png"

echo "built $assets/AtlasMaior.icns, $assets/AtlasMaior.ico, $public/favicon.ico, $public/favicon-32.png"
