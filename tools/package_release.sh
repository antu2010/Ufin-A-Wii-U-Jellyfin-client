#!/usr/bin/env bash
# Puts together the release ZIP, laid out as it goes on the SD card. The background-music plugin ships switched
# off (.wps.disabled); Settings > Background Music switches it on and downloads AudioBridge, which is not shipped.
#   tools/package_release.sh [folder-with-Ufin-BGM]     (default: ~/dev/AudioBridge)
# Build Ufin (build/ufin.wuhb) and the plugin first. The folder is searched with all its subfolders, skipping
# backups; to pick the file yourself set BGM_WPS=/path.
# EXTRA=dir adds that folder's contents at the ZIP root (the repo's assets/ folder is always
# included, beside ufin.wuhb).
set -euo pipefail
die() { echo "package: $*" >&2; exit 1; }

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SEARCH=${1:-$HOME/dev/AudioBridge}
VERSION=$(sed -n 's/.*kVersion *= *"\([^"]*\)".*/\1/p' "$ROOT/src/version.h")
[ -n "$VERSION" ] || die "no version in src/version.h"
command -v zip >/dev/null || die "zip is not installed (sudo apt install zip)"

WUHB="$ROOT/build/ufin.wuhb"
[ -f "$ROOT/assets/bgm.m4a" ] && [ -d "$ROOT/assets/models" ] || die "assets/ (bgm.m4a and models/) is missing from the repo"
[ -f "$WUHB" ] || die "build/ufin.wuhb is missing: build Ufin first"
[ -z "$(find "$ROOT/src" -newer "$WUHB" -type f \( -name '*.cpp' -o -name '*.h' -o -name '*.inc' \) -print -quit)" ] ||
    die "src/ is newer than build/ufin.wuhb: build again"

# The newest match, preferring the ones inside a Ufin-BGM folder. Lists everything it saw.
pick() {
    local name="$1" all best
    [ -d "$SEARCH" ] || die "no folder $SEARCH"
    all=$(find "$SEARCH" -type f -name "$name" ! -ipath '*backup*' -printf '%T@\t%p\n' | sort -rn | cut -f2-)
    [ -n "$all" ] || die "$name was not found under $SEARCH (build it: make package in Ufin-BGM)"
    echo "Found $name:" >&2
    while IFS= read -r f; do echo "    $(sha256sum "$f" | cut -c1-12)  $f" >&2; done <<<"$all"
    best=$(grep -m1 '/Ufin-BGM/' <<<"$all" || head -n1 <<<"$all")
    echo "  using $best" >&2
    echo "$best"
}
BGM_WPS=${BGM_WPS:-$(pick ufin_background_music.wps)}

OUT="$ROOT/dist"
STAGE="$OUT/stage"
ZIP="$OUT/Ufin-v$VERSION.zip"
rm -rf "$STAGE" "$ZIP"
AROMA="$STAGE/wiiu/environments/aroma"
mkdir -p "$STAGE/wiiu/apps/ufin" "$AROMA/plugins"
cp "$WUHB" "$STAGE/wiiu/apps/ufin/ufin.wuhb"
cp -r "$ROOT/assets" "$STAGE/wiiu/apps/ufin/assets"
cp "$ROOT/config.json.example" "$STAGE/wiiu/apps/ufin/config.json.example"
cp "$BGM_WPS" "$AROMA/plugins/ufin_background_music.wps.disabled"
if [ -n "${EXTRA:-}" ]; then cp -r "$EXTRA/." "$STAGE/"; fi
[ -z "$(find "$STAGE" -name '*.wps' -print -quit)" ] || die "an enabled .wps ended up in the package"
(cd "$STAGE" && zip -qr "$ZIP" .)
echo
unzip -l "$ZIP"
echo "Release ZIP: $ZIP"
