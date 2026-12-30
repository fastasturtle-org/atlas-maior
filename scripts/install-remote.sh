#!/bin/sh
# Builds maior on a Linux host over SSH and installs it there as
# ~/.local/share/maior/bin/maior, for `maior ssh <host>`.
# Usage: scripts/install-remote.sh [--tests] [--jobs <N>] <host>
#
# The web UI is built here (the host needs no Node.js). The host needs g++ 14 or later, CMake
# 3.28 or later, make and rsync. Nothing runs with sudo and nothing is downloaded on the host.
# Files on the host: ~/.cache/maior-build (sources and build) and ~/.local/share/maior.
# Only files that git tracks go to the host, and the built web UI; commit or add a new file first.
# With --tests it also builds the tests and runs ctest there; the Catch2 source comes from here
# ($MAIOR_CATCH2_SOURCE, default build/release/_deps/catch2-src).
set -eu

tests=0
jobs=
host=
while [ $# -gt 0 ]; do
  case $1 in
    --tests) tests=1 ;;
    --jobs) shift; jobs=${1-}; case $jobs in '' | *[!0-9]*) echo "--jobs needs a number" >&2; exit 2 ;; esac ;;
    -*) echo "usage: $0 [--tests] [--jobs <N>] <host>" >&2; exit 2 ;;
    *) [ -z "$host" ] || { echo "usage: $0 [--tests] [--jobs <N>] <host>" >&2; exit 2; }; host=$1 ;;
  esac
  shift
done
[ -n "$host" ] || { echo "usage: $0 [--tests] [--jobs <N>] <host>" >&2; exit 2; }

repo=$(cd "$(dirname "$0")/.." && pwd)
stage="$repo/build/remote"
catch2=${MAIOR_CATCH2_SOURCE:-"$repo/build/release/_deps/catch2-src"}

step() { printf '\n%s\n' "$*"; }

step "Building the web UI here"
cd "$repo/web"
[ -d node_modules ] || pnpm install --frozen-lockfile --prefer-offline
pnpm build --outDir "$stage/web-dist" --emptyOutDir

step "Copying the sources to $host:.cache/maior-build"
rm -rf "$stage/src"
mkdir -p "$stage/src"
cd "$repo"
git ls-files -z --cached |
  rsync -a --from0 --files-from=- "$repo/" "$stage/src/"
cp -R "$stage/web-dist" "$stage/src/web-dist"
if [ "$tests" = 1 ]; then
  [ -f "$catch2/CMakeLists.txt" ] || { echo "no Catch2 source at $catch2" >&2; exit 1; }
  rsync -a --delete "$catch2/" "$stage/catch2/"
fi
ssh "$host" 'mkdir -p .cache/maior-build'
rsync -az --delete "$stage/src/" "$host:.cache/maior-build/src/"
[ "$tests" = 0 ] || rsync -az --delete "$stage/catch2/" "$host:.cache/maior-build/catch2/"

step "Building on $host"
# shellcheck disable=SC2087
ssh "$host" sh -s -- "$tests" "${jobs:-0}" <<'REMOTE'
set -eu
tests=$1
jobs=$2
base="$HOME/.cache/maior-build"
[ "$jobs" != 0 ] || jobs=$(( $(nproc) > 16 ? 16 : $(nproc) ))
if [ "$tests" = 1 ]; then
  test_args="-DMAIOR_BUILD_TESTS=ON -DFETCHCONTENT_SOURCE_DIR_CATCH2=$base/catch2"
else
  test_args="-DMAIOR_BUILD_TESTS=OFF"
fi
# shellcheck disable=SC2086
cmake -S "$base/src" -B "$base/build" -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \
  -DMAIOR_WEB_DIST="$base/src/web-dist" -DMAIOR_STATIC_RUNTIME=ON \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON $test_args >/dev/null
if [ "$tests" = 1 ]; then
  cmake --build "$base/build" -j "$jobs"
else
  cmake --build "$base/build" -j "$jobs" --target maior
fi
bin="$HOME/.local/share/maior/bin"
mkdir -p "$bin"
cp "$base/build/src/maior" "$bin/.maior.new"
chmod 755 "$bin/.maior.new"
mv -f "$bin/.maior.new" "$bin/maior"
if [ "$tests" = 1 ]; then
  ctest --test-dir "$base/build" -j "$jobs" --output-on-failure
fi
printf 'Installed %s: ' "$bin/maior"
"$bin/maior" --version
REMOTE
