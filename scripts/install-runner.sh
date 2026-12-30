#!/bin/sh
# Builds maior, wraps it in a signed app bundle and loads it as a LaunchAgent.
# Usage: scripts/install-runner.sh [--dry-run]
# With --dry-run it only prints what it would do. Setup steps: docs/runner.md.
set -eu

dry_run=0
case "${1-}" in
  "") ;;
  --dry-run) dry_run=1 ;;
  *) echo "usage: $0 [--dry-run]" >&2; exit 2 ;;
esac

identity="dirtree local signing"
bundle_id=local.maior.runner
repo=$(cd "$(dirname "$0")/.." && pwd)
build="$repo/build/install"
app="$HOME/Applications/AtlasMaiorRunner.app"
staging="$HOME/Applications/.AtlasMaiorRunner.app.new"
plist="$HOME/Library/LaunchAgents/$bundle_id.plist"
log="$HOME/.local/state/maior/runner/runner.log"
domain="gui/$(id -u)"
version=$(sed -n 's/^project(maior VERSION \([0-9.]*\).*/\1/p' "$repo/CMakeLists.txt")
commit=$(git -C "$repo" rev-parse --short HEAD)
if [ -n "$(git -C "$repo" status --porcelain --untracked-files=no)" ]; then
  commit="$commit + uncommitted changes"
fi

step() { printf '\n%s\n' "$*"; }

show() {
  line=
  for arg in "$@"; do
    case $arg in *[[:space:]]*) arg="'$arg'" ;; esac
    line="$line $arg"
  done
  printf '  $%s\n' "$line"
}

run() {
  show "$@"
  [ "$dry_run" = 1 ] || "$@"
}

write() {
  printf '  write %s\n' "$1"
  if [ "$dry_run" = 1 ]; then
    printf '%s\n' "$2" | sed 's/^/    | /'
  else
    printf '%s\n' "$2" > "$1"
  fi
}

fail() {
  echo "install-runner: $*" >&2
  exit 1
}

plist_head='<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>'

[ "$dry_run" = 1 ] && echo "Dry run: nothing is built, written, signed or loaded."

step "1. Check the signing certificate"
show security find-identity -p codesigning
if [ "$dry_run" = 0 ]; then
  security find-identity -p codesigning | grep -qF "\"$identity\"" ||
    fail "no code-signing certificate \"$identity\" in the keychain; make it first (docs/runner.md)"
fi

step "2. Build release ($commit)"
run cmake --preset release -B "$build" -DMAIOR_BUILD_TESTS=OFF "-DMAIOR_COMMIT=$commit"
run cmake --build "$build"

step "3. Assemble the bundle"
run rm -rf "$staging"
run mkdir -p "$staging/Contents/MacOS" "$staging/Contents/Resources"
run cp "$repo/assets/icon/AtlasMaior.icns" "$staging/Contents/Resources/"
run cp "$build/src/maior-runner" "$build/src/maior" "$staging/Contents/MacOS/"
write "$staging/Contents/Info.plist" "$plist_head
	<key>CFBundleIdentifier</key>
	<string>$bundle_id</string>
	<key>CFBundleExecutable</key>
	<string>maior-runner</string>
	<key>CFBundleIconFile</key>
	<string>AtlasMaior.icns</string>
	<key>CFBundleName</key>
	<string>AtlasMaiorRunner</string>
	<key>CFBundlePackageType</key>
	<string>APPL</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleShortVersionString</key>
	<string>$version</string>
	<key>CFBundleVersion</key>
	<string>$version</string>
	<key>LSUIElement</key>
	<true/>
</dict>
</plist>"

step "4. Sign (the nested maior first, codesign wants it that way)"
run codesign --force --options runtime --sign "$identity" --identifier "$bundle_id.maior" \
  "$staging/Contents/MacOS/maior"
run codesign --force --options runtime --sign "$identity" --identifier "$bundle_id" "$staging"

# TCC ties the grant to the designated requirement. Ad hoc signing puts a cdhash in it, and then
# every rebuild would quietly lose Full Disk Access.
step "5. Check the designated requirement"
show codesign -d -r- "$staging"
if [ "$dry_run" = 0 ]; then
  requirement=$(codesign -d -r- "$staging" 2>&1)
  case $requirement in
    *cdhash*) fail "the designated requirement has a cdhash: $requirement" ;;
    *"identifier \"$bundle_id\""*) ;;
    *) fail "the designated requirement doesn't name $bundle_id: $requirement" ;;
  esac
fi

step "6. Put the bundle in place"
run rm -rf "$app"
run mv "$staging" "$app"

step "7. Write the LaunchAgent"
run mkdir -p "$(dirname "$plist")" "$(dirname "$log")"
write "$plist" "$plist_head
	<key>Label</key>
	<string>$bundle_id</string>
	<key>ProgramArguments</key>
	<array>
		<string>$app/Contents/MacOS/maior-runner</string>
	</array>
	<key>StandardOutPath</key>
	<string>$log</string>
	<key>StandardErrorPath</key>
	<string>$log</string>
	<key>ThrottleInterval</key>
	<integer>1</integer>
	<key>ProcessType</key>
	<string>Interactive</string>
</dict>
</plist>"

step "8. Load the LaunchAgent"
show launchctl bootout "$domain/$bundle_id"
[ "$dry_run" = 1 ] || launchctl bootout "$domain/$bundle_id" 2>/dev/null || true
run launchctl bootstrap "$domain" "$plist"

step "Done. Give Full Disk Access to $app, then check it with: maior runner probe"
