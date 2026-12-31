#!/bin/sh
# Verify the same native ZIP that users will extract after ./build.sh.
set -eu
cd "$(dirname "$0")/.."
arch=$(uname -m)
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' build-mac/CMakeCache.txt)
test -n "$version"
case "$arch" in
    arm64) label=Apple-Silicon ;;
    x86_64) label=Intel ;;
    *) echo "Unsupported architecture: $arch" >&2; exit 1 ;;
esac
name="SpineAE-$version-macOS-$label-$arch.zip"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
payload="$work/unpacked"
python3 tools/mac_archive.py "$work/$name" "$version" "$label" "$arch"
ditto -x -k "$work/$name" "$payload"
test -s "$payload/LICENSE.txt"
test -s "$payload/Install.txt"
python3 tests/bundle.py "$payload/SpineAE" "$version" "$arch" \
    build-mac/src/ae/shared/version.h build-mac/src/ae/shared/metal-library.txt Release
# CTest loads the console first. Test the effect first here so each loader
# has to find the shared library before it is already in memory.
build-mac/bin/test_plugin "$payload/SpineAE/SpineAEConsole.plugin/Contents/MacOS/SpineAEConsole" \
    "$payload/SpineAE/SpineAE.plugin/Contents/MacOS/SpineAE" --effect-first
mkdir -p "dist/v$version"
mv "$work/$name" "dist/v$version/$name"
