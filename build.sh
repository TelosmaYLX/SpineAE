#!/bin/sh
# macOS, one native architecture per build tree. No changes to the AE installation.
set -eu
cd "$(dirname "$0")"
export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-14.0}"
python3 tools/fetch_spine.py
configure_macos() {
    cmake -S . -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release "$@"
}
# In the distribution workflow, switch the same tree from CPU to Metal.
# This catches stale PiPL resources, signatures and kernel linkage after an update.
if [ "${GITHUB_ACTIONS:-}" = true ] && [ "$#" -eq 0 ]; then
    configure_macos -DSAE_METAL=OFF
    cmake --build build-mac --parallel --target test_plugin
    ctest --test-dir build-mac --no-tests=error --output-on-failure -R '^(plugin|mac_bundle)$'
    set -- -DSAE_METAL=ON
fi
configure_macos "$@"
cmake --build build-mac --parallel
# Preserve the Metal device name and pixel errors in CI even on passing runs.
ctest --test-dir build-mac --no-tests=error --output-on-failure ${GITHUB_ACTIONS:+--verbose}
