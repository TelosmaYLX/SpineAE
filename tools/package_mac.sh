#!/bin/sh
# Package only the two signed plug-ins and their licenses after ./build.sh.
set -eu
cd "$(dirname "$0")/.."
arch=$(uname -m)
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' build-mac/CMakeCache.txt)
test -n "$version"
image="$PWD/dist/SpineAE-$version-macos-$arch.dmg"
work=$(mktemp -d)
mount="$work/volume"
cleanup() {
    if [ -d "$mount/SpineAE" ]; then hdiutil detach "$mount" || return; fi
    rm -rf "$work"
}
trap cleanup EXIT
mkdir -p "$work/payload/SpineAE" "$mount"
for name in SpineAE SpineAEConsole; do
    ditto "dist/SpineAE/$name.plugin" "$work/payload/SpineAE/$name.plugin"
done
ditto dist/licenses "$work/payload/licenses"
cat > "$work/payload/Install.txt" <<EOF
SpineAE $version • macOS $arch

退出 After Effects，将整个 SpineAE 文件夹复制到 After Effects 的 Plug-ins 目录，再启动 AE。
两个 .plugin 必须放在一起。开发测试版使用临时签名，未经 Apple 公证。

Quit After Effects. Copy the entire SpineAE folder into the After Effects Plug-ins
folder and restart AE. Keep both .plugin bundles together. This development build
is signed ad hoc and has not been notarized by Apple.
EOF
hdiutil create -quiet -ov -format UDZO -fs HFS+ -volname "SpineAE $version" -srcfolder "$work/payload" "$image"
hdiutil verify "$image"
hdiutil attach -readonly -nobrowse -mountpoint "$mount" "$image"
test -s "$mount/licenses/SpineAE.txt"
python3 tests/bundle.py "$mount/SpineAE" "$version" "$arch" \
    build-mac/src/ae/shared/version.h build-mac/src/ae/shared/metal-library.txt
# CTest loads the console first. Reverse the order on the mounted volume so that
# each loader has to find the shared library before it is already in memory.
build-mac/bin/test_plugin "$mount/SpineAE/SpineAEConsole.plugin/Contents/MacOS/SpineAEConsole" \
    "$mount/SpineAE/SpineAE.plugin/Contents/MacOS/SpineAE" --effect-first
shasum -a 256 "$image"
