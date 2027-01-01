#!/usr/bin/env bash
set -euo pipefail

# Builds an unsigned arm64 Release iphoneos .ipa (with statically linked
# GhosttyUnionIOSBridge.xcframework) suitable for sideloading via AltStore,
# SideStore, Sideloadly, TrollStore, or Xcode re-signing.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IOS_DIR="${ROOT_DIR}/mobile/ios"
XCFW_PATH="${IOS_DIR}/.prebuilt/GhosttyUnionIOSBridge.xcframework"

VERSION=""
BUILD_NUMBER=""
OUTPUT_DIR="${IOS_DIR}/dist"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --version)
            VERSION="${2#v}"
            shift 2
            ;;
        --build-number)
            BUILD_NUMBER="$2"
            shift 2
            ;;
        --output-dir)
            OUTPUT_DIR="$2"
            shift 2
            ;;
        *)
            echo "Error: unknown argument '$1'" >&2
            echo "Usage: $0 [--version X.Y.Z] [--build-number N] [--output-dir DIR]" >&2
            exit 1
            ;;
    esac
done

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "Error: build-ipa.sh must run on macOS with Xcode installed." >&2
    exit 1
fi

if [[ ! -d "$XCFW_PATH" ]]; then
    echo "Error: missing ${XCFW_PATH}. Run mobile/ios/scripts/build-ios-deps.sh first." >&2
    exit 1
fi

if [[ -z "$VERSION" ]]; then
    VERSION="$(sed -n 's/^project(ghostty-union VERSION \([0-9.]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)"
fi
if ! [[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Error: invalid version '${VERSION}' (expected X.Y.Z)" >&2
    exit 1
fi

if [[ -z "$BUILD_NUMBER" ]]; then
    IFS='.' read -r MAJ MIN PAT <<< "$VERSION"
    BUILD_NUMBER="$((10#$MAJ * 100 + 10#$MIN * 10 + 10#$PAT))"
    if (( BUILD_NUMBER < 1 )); then
        BUILD_NUMBER=1
    fi
fi
if ! [[ "$BUILD_NUMBER" =~ ^[1-9][0-9]*$ ]]; then
    echo "Error: build number must be a positive integer, got '${BUILD_NUMBER}'" >&2
    exit 1
fi

mkdir -p "$OUTPUT_DIR"
OUTPUT_DIR="$(cd "$OUTPUT_DIR" && pwd)"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/gu-ios-ipa.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

cd "$IOS_DIR"
echo "[build-ipa] Generating Xcode project..."
xcodegen generate

echo "[build-ipa] Building GhosttyUnionIOS Release iphoneos arm64 (${VERSION} / ${BUILD_NUMBER})..."
xcodebuild \
    -project GhosttyUnion.xcodeproj \
    -scheme GhosttyUnionIOS \
    -configuration Release \
    -destination 'generic/platform=iOS' \
    -derivedDataPath "${WORK}/DerivedData" \
    MARKETING_VERSION="$VERSION" \
    CURRENT_PROJECT_VERSION="$BUILD_NUMBER" \
    CODE_SIGNING_ALLOWED=NO \
    CODE_SIGNING_REQUIRED=NO \
    CODE_SIGN_IDENTITY="" \
    build

APP_PATH="${WORK}/DerivedData/Build/Products/Release-iphoneos/GhosttyUnionIOS.app"
BIN_PATH="${APP_PATH}/GhosttyUnionIOS"
PLIST_PATH="${APP_PATH}/Info.plist"

if [[ ! -d "$APP_PATH" || ! -f "$BIN_PATH" || ! -f "$PLIST_PATH" ]]; then
    echo "Error: expected built app bundle at ${APP_PATH}" >&2
    exit 1
fi

# Verify version, arm64 device Mach-O target, and statically linked native bridge
ACTUAL_VER="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$PLIST_PATH")"
if [[ "$ACTUAL_VER" != "$VERSION" ]]; then
    echo "Error: CFBundleShortVersionString is '${ACTUAL_VER}', expected '${VERSION}'" >&2
    exit 1
fi

ARCHS="$(lipo -archs "$BIN_PATH")"
if ! grep -qw "arm64" <<< "$ARCHS"; then
    echo "Error: expected arm64 slice in ${BIN_PATH}, got '${ARCHS}'" >&2
    exit 1
fi

OTOOL_OUT="${WORK}/otool.txt"
otool -l "$BIN_PATH" > "$OTOOL_OUT"
if ! grep -qE 'platform (2|IOS)$' "$OTOOL_OUT"; then
    echo "Error: ${BIN_PATH} does not target iOS device platform" >&2
    exit 1
fi
if grep -q 'IOSSIMULATOR' "$OTOOL_OUT"; then
    echo "Error: ${BIN_PATH} unexpectedly targets IOSSIMULATOR" >&2
    exit 1
fi

BIN_BYTES="$(wc -c < "$BIN_PATH" | tr -d ' ')"
if (( BIN_BYTES < 500000 )); then
    echo "Error: ${BIN_PATH} is unexpectedly small (${BIN_BYTES} bytes); native bridge may not be linked" >&2
    exit 1
fi

STRINGS_OUT="${WORK}/bin.strings"
strings "$BIN_PATH" > "$STRINGS_OUT"
if ! grep -q "Noise_XX_25519_ChaChaPoly_BLAKE2b" "$STRINGS_OUT"; then
    echo "Error: missing Noise_XX_25519_ChaChaPoly_BLAKE2b in ${BIN_PATH}; libs/proto was not linked" >&2
    exit 1
fi

# Package clean Payload/ without macOS resource forks
STAGE_DIR="${WORK}/ipa-stage"
mkdir -p "${STAGE_DIR}/Payload"
cp -a "$APP_PATH" "${STAGE_DIR}/Payload/GhosttyUnionIOS.app"

IPA_NAME="ghostty-union-${VERSION}-ios-unsigned.ipa"
IPA_PATH="${OUTPUT_DIR}/${IPA_NAME}"
SHA_NAME="${IPA_NAME}.sha256"
SHA_PATH="${OUTPUT_DIR}/${SHA_NAME}"
rm -f "$IPA_PATH" "$SHA_PATH"

(
    cd "$STAGE_DIR"
    zip -qry "$IPA_PATH" Payload
)

UNZIP_LIST="${WORK}/ipa-contents.txt"
unzip -l "$IPA_PATH" > "$UNZIP_LIST"
for req in "Payload/GhosttyUnionIOS.app/GhosttyUnionIOS" "Payload/GhosttyUnionIOS.app/Info.plist"; do
    if ! grep -q "$req" "$UNZIP_LIST"; then
        echo "Error: IPA archive missing required entry ${req}" >&2
        exit 1
    fi
done

(
    cd "$OUTPUT_DIR"
    shasum -a 256 "$IPA_NAME" > "$SHA_NAME"
    shasum -a 256 -c "$SHA_NAME"
)

echo "[build-ipa] Verified ${IPA_PATH} (${BIN_BYTES} byte Mach-O binary, arch=${ARCHS})"
ls -lh "$IPA_PATH" "$SHA_PATH"
