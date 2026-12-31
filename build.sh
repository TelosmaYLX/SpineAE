#!/bin/sh
# macOS, one native architecture per build tree. No changes to the AE installation.
set -eu
cd "$(dirname "$0")"
xcrun --sdk macosx --find Rez >/dev/null
# Xcode 26 distributes the Metal compiler as an optional component.
if [ "${GITHUB_ACTIONS:-}" = true ] && ! xcrun --sdk macosx metal --version >/dev/null 2>&1; then
    xcodebuild -downloadComponent MetalToolchain
fi
export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-14.0}"
python3 tools/fetch_spine.py
cmake -S . -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release "$@"
cmake --build build-mac --parallel
# Preserve the Metal device name and pixel errors in CI even on passing runs.
ctest --test-dir build-mac --output-on-failure ${GITHUB_ACTIONS:+--verbose}
