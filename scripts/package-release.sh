#!/bin/sh
# Packs a release archive: maior-<version>-<os>-<arch>.tar.gz with the binary, README.md and
# the licenses of the code that is in the binary.
# Usage: scripts/package-release.sh <binary> <version> <os> <arch> <out dir>
set -eu

[ $# -eq 5 ] || { echo "usage: $0 <binary> <version> <os> <arch> <out dir>" >&2; exit 2; }
binary=$1
version=$2
os=$3
arch=$4
out=$5

repo=$(cd "$(dirname "$0")/.." && pwd)
name="maior-$version-$os-$arch"
mkdir -p "$out"
out=$(cd "$out" && pwd)
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT

mkdir -p "$stage/$name/licenses"
cp "$binary" "$stage/$name/maior"
chmod 755 "$stage/$name/maior"
cp "$repo/docs/portable-cli.md" "$stage/$name/README.md"
for lib in cpp-httplib tomlplusplus; do
  cp "$repo/third_party/$lib/LICENSE" "$stage/$name/licenses/$lib.txt"
done
[ ! -f "$repo/LICENSE" ] || cp "$repo/LICENSE" "$stage/$name/LICENSE"

# COPYFILE_DISABLE: no ._ files from the macOS tar.
COPYFILE_DISABLE=1 tar -czf "$out/$name.tar.gz" -C "$stage" "$name"
echo "$out/$name.tar.gz"
