#!/usr/bin/env bash
set -euo pipefail

# Builds the 3-slice static GhosttyUnionIOSBridge.xcframework
# (ios-arm64, ios-arm64-simulator, macos-<host_arch>) bundling:
#   - libghostty-vt (pinned in packaging/libghostty-vt.env)
#   - libsodium 1.0.22 (SHA-256 verified)
#   - libs/proto (Noise_XX/IK, framing, codec)
#   - libs/mobile-core (libghostty-union-mobile-core.a + pure C11 ABI)
#
# Requirements on macOS: Xcode 16+, cmake, ninja, curl, tar, git.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IOS_DIR="${ROOT_DIR}/mobile/ios"
OUT_DIR="${IOS_DIR}/.prebuilt"
PIN_FILE="${ROOT_DIR}/packaging/libghostty-vt.env"
CACHE_DIR="${GHOSTTY_UNION_CACHE_DIR:-$HOME/.cache/ghostty-union}"

LIBSODIUM_VERSION="1.0.22"
LIBSODIUM_URL="https://download.libsodium.org/libsodium/releases/libsodium-${LIBSODIUM_VERSION}.tar.gz"
LIBSODIUM_SHA256="adbdd8f16149e81ac6078a03aca6fc03b592b89ef7b5ed83841c086191be3349"

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "Error: build-ios-deps.sh must run on macOS with Xcode installed." >&2
    exit 1
fi

if [[ ! -f "$PIN_FILE" ]]; then
    echo "Error: missing pin file $PIN_FILE" >&2
    exit 1
fi

# shellcheck disable=SC1090
source "$PIN_FILE"

HOST_ARCH="$(uname -m)"
case "$HOST_ARCH" in
    arm64)
        ZIG_URL="$ZIG_AARCH64_MACOS_URL"
        ZIG_SHA="$ZIG_AARCH64_MACOS_SHA256"
        MAC_SODIUM_HOST="aarch64-apple-darwin23"
        ;;
    x86_64)
        ZIG_URL="$ZIG_X86_64_MACOS_URL"
        ZIG_SHA="$ZIG_X86_64_MACOS_SHA256"
        MAC_SODIUM_HOST="x86_64-apple-darwin23"
        ;;
    *)
        echo "Error: Unsupported macOS architecture: $HOST_ARCH" >&2
        exit 1
        ;;
esac

NCPU="$(sysctl -n hw.ncpu)"
mkdir -p "$CACHE_DIR" "$OUT_DIR"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/gu-ios-deps.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

verify_sha256() {
    local file="$1" expected="$2" label="$3"
    local actual
    actual="$(shasum -a 256 "$file" | awk '{print $1}')"
    if [[ "$actual" != "$expected" ]]; then
        echo "Error: $label SHA-256 mismatch! Expected $expected, got $actual" >&2
        rm -f "$file"
        exit 1
    fi
}

download_verified() {
    local url="$1" dest="$2" expected_sha="$3" label="$4"
    if [[ ! -f "$dest" ]]; then
        echo "[ios-deps] Downloading $label..."
        curl -fsSL "$url" -o "${dest}.tmp"
        mv -f "${dest}.tmp" "$dest"
    fi
    verify_sha256 "$dest" "$expected_sha" "$label"
}

# 1. Fetch & SHA-256 verify pinned Zig toolchain
ZIG_TAR="${CACHE_DIR}/zig-${ZIG_VERSION}-${HOST_ARCH}-macos.tar.xz"
ZIG_DIR="${CACHE_DIR}/zig-${ZIG_VERSION}-${HOST_ARCH}-macos"
download_verified "$ZIG_URL" "$ZIG_TAR" "$ZIG_SHA" "Zig ${ZIG_VERSION}"
if [[ ! -x "${ZIG_DIR}/zig" ]]; then
    rm -rf "$ZIG_DIR"
    mkdir -p "$ZIG_DIR"
    tar -xf "$ZIG_TAR" --strip-components=1 -C "$ZIG_DIR"
fi
ZIG_BIN="${ZIG_DIR}/zig"
ACTUAL_ZIG_VER="$("$ZIG_BIN" version)"
if [[ "$ACTUAL_ZIG_VER" != "$ZIG_VERSION" ]]; then
    echo "Error: expected Zig $ZIG_VERSION, got $ACTUAL_ZIG_VER" >&2
    exit 1
fi
echo "[ios-deps] Using verified Zig ${ACTUAL_ZIG_VER}"

# 2. Fetch pinned ghostty-org/ghostty commit
GHOSTTY_SRC="${CACHE_DIR}/ghostty-${GHOSTTY_COMMIT_SHA:0:12}"
if [[ ! -d "${GHOSTTY_SRC}/.git" ]]; then
    mkdir -p "$GHOSTTY_SRC"
    git init -q "$GHOSTTY_SRC"
    git -C "$GHOSTTY_SRC" remote add origin https://github.com/ghostty-org/ghostty.git
    git -C "$GHOSTTY_SRC" fetch --depth 1 origin "$GHOSTTY_COMMIT_SHA"
    git -C "$GHOSTTY_SRC" checkout -q --detach FETCH_HEAD
fi
ACTUAL_COMMIT="$(git -C "$GHOSTTY_SRC" rev-parse HEAD)"
if [[ "$ACTUAL_COMMIT" != "$GHOSTTY_COMMIT_SHA" ]]; then
    echo "Error: ghostty commit mismatch! Expected $GHOSTTY_COMMIT_SHA, got $ACTUAL_COMMIT" >&2
    exit 1
fi

# 3. Build libghostty-vt XCFramework (macOS universal + iOS arm64 + iOS arm64 simulator)
VT_OUT="${WORK}/libghostty-vt-out"
echo "[ios-deps] Building libghostty-vt ${LIBGHOSTTY_VT_VERSION} xcframework..."
(
    cd "$GHOSTTY_SRC"
    "$ZIG_BIN" build \
        -Demit-lib-vt \
        -Demit-xcframework \
        -Doptimize=ReleaseFast \
        -Dsimd=false \
        -Dlib-version-string="$LIBGHOSTTY_VT_VERSION" \
        --prefix "$VT_OUT"
)

VT_XCFW="${VT_OUT}/lib/ghostty-vt.xcframework"
if [[ ! -d "$VT_XCFW" ]]; then
    echo "Error: expected ghostty-vt.xcframework at $VT_XCFW" >&2
    exit 1
fi

VT_DEV_A="$(find "$VT_XCFW" -path '*/ios-arm64/*' -name 'libghostty-vt*.a' -type f | head -n 1)"
VT_SIM_A="$(find "$VT_XCFW" -path '*/ios-arm64*-simulator/*' -name 'libghostty-vt*.a' -type f | head -n 1)"
VT_MAC_FAT_A="$(find "$VT_XCFW" -path '*/macos-*/*' -name 'libghostty-vt*.a' -type f | head -n 1)"

if [[ -z "$VT_DEV_A" || -z "$VT_SIM_A" || -z "$VT_MAC_FAT_A" ]]; then
    echo "Error: missing expected slices in $VT_XCFW" >&2
    find "$VT_XCFW" -maxdepth 4 >&2
    exit 1
fi

VT_HDR_DIR="${VT_OUT}/include"
if [[ ! -f "${VT_HDR_DIR}/ghostty/vt.h" ]]; then
    VT_HDR_DIR="${VT_XCFW}/ios-arm64/Headers"
fi
if [[ ! -f "${VT_HDR_DIR}/ghostty/vt.h" ]]; then
    echo "Error: could not locate ghostty/vt.h under $VT_OUT" >&2
    exit 1
fi

VT_MAC_A="${WORK}/libghostty-vt-macos-${HOST_ARCH}.a"
if lipo -info "$VT_MAC_FAT_A" | grep -q "Non-fat file"; then
    cp -f "$VT_MAC_FAT_A" "$VT_MAC_A"
else
    lipo -thin "$HOST_ARCH" "$VT_MAC_FAT_A" -output "$VT_MAC_A"
fi

# 4. Fetch & SHA-256 verify libsodium 1.0.22 and build 3 static slices
SODIUM_TAR="${CACHE_DIR}/libsodium-${LIBSODIUM_VERSION}.tar.gz"
download_verified "$LIBSODIUM_URL" "$SODIUM_TAR" "$LIBSODIUM_SHA256" "libsodium ${LIBSODIUM_VERSION}"

build_sodium_slice() {
    local slice="$1" sdk_name="$2" arch="$3" min_flag="$4" host_triple="$5" prefix="$6"
    local sdk_path cc_bin slice_work src_dir build_dir
    sdk_path="$(xcrun --sdk "$sdk_name" --show-sdk-path)"
    cc_bin="$(xcrun --sdk "$sdk_name" -f clang)"
    slice_work="${WORK}/sodium-${slice}"
    mkdir -p "$slice_work" "$prefix"
    tar -xzf "$SODIUM_TAR" -C "$slice_work"
    src_dir="${slice_work}/libsodium-${LIBSODIUM_VERSION}"
    build_dir="${slice_work}/build"
    mkdir -p "$build_dir"
    echo "[ios-deps] Building libsodium ${LIBSODIUM_VERSION} for ${slice}..."
    (
        cd "$build_dir"
        CC="$cc_bin" \
        AR="$(xcrun --sdk "$sdk_name" -f ar)" \
        RANLIB="$(xcrun --sdk "$sdk_name" -f ranlib)" \
        STRIP="$(xcrun --sdk "$sdk_name" -f strip)" \
        CFLAGS="-O3 -arch ${arch} -isysroot ${sdk_path} ${min_flag}" \
        LDFLAGS="-arch ${arch} -isysroot ${sdk_path} ${min_flag}" \
        "${src_dir}/configure" \
            --host="$host_triple" \
            --prefix="$prefix" \
            --enable-static \
            --disable-shared >/dev/null
        make -j"$NCPU" >/dev/null
        make install >/dev/null
    )
}

SODIUM_DEV="${WORK}/sodium-prefix-ios-arm64"
SODIUM_SIM="${WORK}/sodium-prefix-ios-arm64-simulator"
SODIUM_MAC="${WORK}/sodium-prefix-macos-${HOST_ARCH}"

build_sodium_slice "ios-arm64" "iphoneos" "arm64" "-mios-version-min=17.0" "aarch64-apple-darwin23" "$SODIUM_DEV"
build_sodium_slice "ios-arm64-simulator" "iphonesimulator" "arm64" "-mios-simulator-version-min=17.0" "aarch64-apple-darwin23" "$SODIUM_SIM"
build_sodium_slice "macos-${HOST_ARCH}" "macosx" "$HOST_ARCH" "-mmacosx-version-min=14.0" "$MAC_SODIUM_HOST" "$SODIUM_MAC"

# 5. Build mobile/ios/Bridge for all 3 slices (and run host CTest on macOS)
DEV_BRIDGE="${WORK}/bridge-ios-arm64"
SIM_BRIDGE="${WORK}/bridge-ios-arm64-simulator"
MAC_BRIDGE="${WORK}/bridge-macos-${HOST_ARCH}"

echo "[ios-deps] Building C ABI bridge for ios-arm64..."
cmake -S "${IOS_DIR}/Bridge" -B "$DEV_BRIDGE" \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_OSX_SYSROOT=iphoneos \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
    -DLIBSODIUM_INCLUDE_DIR="${SODIUM_DEV}/include" \
    -DLIBSODIUM_LIBRARY="${SODIUM_DEV}/lib/libsodium.a" \
    -DGHOSTTY_VT_INCLUDE_DIR="$VT_HDR_DIR" \
    -DGHOSTTY_VT_LIBRARY="$VT_DEV_A" \
    -DGHOSTTY_UNION_IOS_BRIDGE_BUILD_TESTS=OFF
cmake --build "$DEV_BRIDGE" -j"$NCPU"

echo "[ios-deps] Building C ABI bridge for ios-arm64-simulator..."
cmake -S "${IOS_DIR}/Bridge" -B "$SIM_BRIDGE" \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_OSX_SYSROOT=iphonesimulator \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
    -DLIBSODIUM_INCLUDE_DIR="${SODIUM_SIM}/include" \
    -DLIBSODIUM_LIBRARY="${SODIUM_SIM}/lib/libsodium.a" \
    -DGHOSTTY_VT_INCLUDE_DIR="$VT_HDR_DIR" \
    -DGHOSTTY_VT_LIBRARY="$VT_SIM_A" \
    -DGHOSTTY_UNION_IOS_BRIDGE_BUILD_TESTS=OFF
cmake --build "$SIM_BRIDGE" -j"$NCPU"

echo "[ios-deps] Building and testing C ABI bridge for macos-${HOST_ARCH}..."
cmake -S "${IOS_DIR}/Bridge" -B "$MAC_BRIDGE" \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_ARCHITECTURES="$HOST_ARCH" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
    -DLIBSODIUM_INCLUDE_DIR="${SODIUM_MAC}/include" \
    -DLIBSODIUM_LIBRARY="${SODIUM_MAC}/lib/libsodium.a" \
    -DGHOSTTY_VT_INCLUDE_DIR="$VT_HDR_DIR" \
    -DGHOSTTY_VT_LIBRARY="$VT_MAC_A" \
    -DGHOSTTY_UNION_IOS_BRIDGE_BUILD_TESTS=ON
cmake --build "$MAC_BRIDGE" -j"$NCPU"
ctest --test-dir "$MAC_BRIDGE" --output-on-failure

# 6. Merge static archives per slice and verify required device symbols
DEV_LIB="${WORK}/merged-ios-arm64"
SIM_LIB="${WORK}/merged-ios-arm64-simulator"
MAC_LIB="${WORK}/merged-macos-${HOST_ARCH}"
mkdir -p "$DEV_LIB" "$SIM_LIB" "$MAC_LIB"

merge_slice() {
    local bridge_dir="$1" vt_lib="$2" sodium_lib="$3" out_lib="$4"
    xcrun libtool -static -o "$out_lib" \
        "${bridge_dir}/mobile_core_build/libghostty-union-mobile-core.a" \
        "${bridge_dir}/proto_build/libghostty-union-proto-core.a" \
        "${bridge_dir}/proto_build/libghostty-union-proto-vt.a" \
        "$vt_lib" \
        "$sodium_lib"
}

merge_slice "$DEV_BRIDGE" "$VT_DEV_A" "${SODIUM_DEV}/lib/libsodium.a" "${DEV_LIB}/libGhosttyUnionIOSBridge.a"
merge_slice "$SIM_BRIDGE" "$VT_SIM_A" "${SODIUM_SIM}/lib/libsodium.a" "${SIM_LIB}/libGhosttyUnionIOSBridge.a"
merge_slice "$MAC_BRIDGE" "$VT_MAC_A" "${SODIUM_MAC}/lib/libsodium.a" "${MAC_LIB}/libGhosttyUnionIOSBridge.a"

SYM_FILE="${WORK}/dev-symbols.txt"
nm -gU "${DEV_LIB}/libGhosttyUnionIOSBridge.a" > "$SYM_FILE" 2>/dev/null || true
for sym in gu_mobile_noise_create gu_mobile_term_create gu_mobile_snapshot_create gu_mobile_session_create ghostty_terminal_new crypto_aead_chacha20poly1305_ietf_encrypt; do
    if ! grep -qE "[[:space:]]_${sym}$" "$SYM_FILE"; then
        echo "Error: required symbol _${sym} missing from ios-arm64 merged archive" >&2
        exit 1
    fi
done

# 7. Package 3-slice GhosttyUnionIOSBridge.xcframework
HDR_DIR="${WORK}/bridge-headers"
mkdir -p "$HDR_DIR"
cp -f "${ROOT_DIR}/libs/mobile-core/include/ghostty_union_mobile_core/MobileCoreC.h" "${HDR_DIR}/"
cp -f "${ROOT_DIR}/libs/mobile-core/include/ghostty_union_mobile_core/module.modulemap" "${HDR_DIR}/"

XCFW_OUT="${OUT_DIR}/GhosttyUnionIOSBridge.xcframework"
rm -rf "$XCFW_OUT"
xcodebuild -create-xcframework \
    -library "${DEV_LIB}/libGhosttyUnionIOSBridge.a" -headers "$HDR_DIR" \
    -library "${SIM_LIB}/libGhosttyUnionIOSBridge.a" -headers "$HDR_DIR" \
    -library "${MAC_LIB}/libGhosttyUnionIOSBridge.a" -headers "$HDR_DIR" \
    -output "$XCFW_OUT"

echo "[ios-deps] Built ${XCFW_OUT}"
ls -lh "$XCFW_OUT"
