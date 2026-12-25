#!/usr/bin/env bash
# The program that translates the game's code on the phone: the Android package of ducvd89's rebuild tool (bb-recomp 1.3.0, GPL-3.0-or-later),
# pinned by its checksum. Its source: https://github.com/ducvd89/Bloodborne-android-rebuild-tool (v1.3.0, commit 6ebb33b).
# usage: fetch_compiler.sh <folder>    -> <folder>/{libbbrecomp.so,bundle/,licenses/,VERSION}
set -euo pipefail
out=${1:?folder}
sha=e0598aebe5b148419d06484e2f02aa19a2a2743915cfdd87a45da814f34d0681
url=https://github.com/ducvd89/Bloodborne-android-rebuild-tool/releases/download/v1.3.0/bb-recomp-android-aarch64.tar.xz
if [[ -f $out/.sha256 && $(cat "$out/.sha256") == "$sha" ]]; then exit 0; fi
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
curl -fsSL --retry 4 --retry-all-errors -o "$temp/tool.tar.xz" "$url"
echo "$sha  $temp/tool.tar.xz" | sha256sum -c --quiet -
tar -C "$temp" -xJf "$temp/tool.tar.xz"
[[ -x $temp/android/libbbrecomp.so && -d $temp/android/bundle && -d $temp/android/licenses ]] || { echo "The compiler package is incomplete" >&2; exit 1; }
rm -rf "$out" && mkdir -p "$out"
cp -r "$temp/android/libbbrecomp.so" "$temp/android/bundle" "$temp/android/licenses" "$temp/android/VERSION" "$out/"
echo "$sha" > "$out/.sha256"
