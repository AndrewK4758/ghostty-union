#!/usr/bin/env bash
set -euo pipefail

# Builds native XCFramework dependencies (libghostty-vt + ghostty_union_ios_bridge)
# for iOS device (arm64) and simulator (arm64) archives.
#
# Requirements on macOS: Xcode 16+, cmake, ninja, libsodium, zig (pinned in packaging/libghostty-vt.env).

ROOT_DIR="$(cd "$(dirname "$0")/../../.." && pwd)"
IOS_DIR="${ROOT_DIR}/mobile/ios"
OUT_DIR="${IOS_DIR}/.prebuilt"
PIN_FILE="${ROOT_DIR}/packaging/libghostty-vt.env"

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "Error: build-ios-deps.sh must run on macOS with Xcode installed." >&2
    exit 1
fi

# shellcheck disable=SC1090
source "$PIN_FILE"

echo "[ios-deps] Pinned ghostty commit: ${GHOSTTY_COMMIT_SHA}"
echo "[ios-deps] Pinned libghostty-vt:  ${LIBGHOSTTY_VT_VERSION}"
echo "[ios-deps] Output directory:      ${OUT_DIR}"
mkdir -p "$OUT_DIR"

echo "[ios-deps] To run the host C ABI bridge tests:"
echo "  cmake -S mobile/ios/Bridge -B build-ios-bridge -G Ninja -DCMAKE_BUILD_TYPE=Release"
echo "  cmake --build build-ios-bridge && ctest --test-dir build-ios-bridge --output-on-failure"
echo "[ios-deps] For full XCFramework device signing/TestFlight archiving, link the"
echo "  device/simulator slices of libghostty-vt.a, libsodium.a, and libghostty_union_ios_bridge.a"
echo "  with xcodebuild -create-xcframework inside ${OUT_DIR}."
