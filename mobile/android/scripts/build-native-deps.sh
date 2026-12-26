#!/usr/bin/env bash
# Reproducible zero-sudo builder for Android native dependencies:
#   - Android cmdline-tools, NDK 27.2.12479018, CMake 3.31.6, Android 35 SDK
#   - Pinned Zig 0.17.0 & libghostty-vt 1.1.0 (arm64-v8a, x86_64, 16 KB aligned, unversioned SONAME)
#   - Pinned libsodium 1.0.22 static libraries (arm64-v8a, x86_64)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ANDROID_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
REPO_ROOT="$(cd "$ANDROID_DIR/../.." && pwd)"
ENV_FILE="$REPO_ROOT/packaging/libghostty-vt.env"

if [[ ! -f "$ENV_FILE" ]]; then
    echo "Error: missing pin file $ENV_FILE" >&2
    exit 1
fi
# shellcheck source=/dev/null
source "$ENV_FILE"

export ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
CACHE_DIR="${GHOSTTY_UNION_CACHE_DIR:-$HOME/.cache/ghostty-union}"
PREBUILT_DIR="$ANDROID_DIR/.prebuilt"
NDK_VERSION="27.2.12479018"
CMAKE_VERSION="3.31.6"
API_LEVEL="26"

CMDTOOLS_URL="https://dl.google.com/android/repository/commandlinetools-linux-17093898_latest.zip"
CMDTOOLS_SHA256="c71a5ad028f8cd0ed744b0876beb0007f93d082a7ba3e215685bb2b6420da9d3"

LIBSODIUM_VERSION="1.0.22"
LIBSODIUM_URL="https://download.libsodium.org/libsodium/releases/libsodium-${LIBSODIUM_VERSION}.tar.gz"
LIBSODIUM_SHA256="adbdd8f16149e81ac6078a03aca6fc03b592b89ef7b5ed83841c086191be3349"

mkdir -p "$CACHE_DIR" "$ANDROID_HOME/cmdline-tools"

verify_sha256() {
    local file="$1" expected="$2" label="$3"
    local actual
    actual="$(sha256sum "$file" | awk '{print $1}')"
    if [[ "$actual" != "$expected" ]]; then
        echo "Error: $label SHA-256 mismatch! Expected $expected, got $actual" >&2
        rm -f "$file"
        exit 1
    fi
}

download_verified() {
    local url="$1" dest="$2" expected_sha="$3" label="$4"
    if [[ ! -f "$dest" ]]; then
        echo "[android-deps] Downloading $label..."
        curl -fsSL "$url" -o "${dest}.tmp"
        mv -f "${dest}.tmp" "$dest"
    fi
    verify_sha256 "$dest" "$expected_sha" "$label"
}

# 1. Bootstrap Android cmdline-tools (user-local, zero sudo)
SDKMGR="$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager"
if [[ ! -x "$SDKMGR" ]]; then
    CMDTOOLS_ZIP="$CACHE_DIR/commandlinetools-linux-17093898_latest.zip"
    download_verified "$CMDTOOLS_URL" "$CMDTOOLS_ZIP" "$CMDTOOLS_SHA256" "Android cmdline-tools"
    TMP_UNZIP="$(mktemp -d)"
    unzip -q "$CMDTOOLS_ZIP" -d "$TMP_UNZIP"
    rm -rf "$ANDROID_HOME/cmdline-tools/latest"
    mv "$TMP_UNZIP/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
    rm -rf "$TMP_UNZIP"
fi

# 2. Ensure NDK, CMake (>= 3.24), Android 35 platform & build-tools
NDK_DIR="$ANDROID_HOME/ndk/$NDK_VERSION"
MISSING_PKGS=()
[[ -d "$NDK_DIR" ]] || MISSING_PKGS+=("ndk;$NDK_VERSION")
[[ -d "$ANDROID_HOME/cmake/$CMAKE_VERSION" ]] || MISSING_PKGS+=("cmake;$CMAKE_VERSION")
[[ -d "$ANDROID_HOME/platforms/android-35" ]] || MISSING_PKGS+=("platforms;android-35")
[[ -d "$ANDROID_HOME/build-tools/35.0.0" ]] || MISSING_PKGS+=("build-tools;35.0.0")

if [[ ${#MISSING_PKGS[@]} -gt 0 ]]; then
    echo "[android-deps] Installing SDK packages: ${MISSING_PKGS[*]}"
    set +o pipefail
    yes | "$SDKMGR" --licenses >/dev/null 2>&1 || true
    yes | "$SDKMGR" "${MISSING_PKGS[@]}" >/dev/null
    set -o pipefail
fi
export ANDROID_NDK_HOME="$NDK_DIR"
TOOLCHAIN="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin"

# 3. Fetch & SHA-256 verify exact pinned Zig toolchain
ZIG_TAR="$CACHE_DIR/zig-x86_64-linux-${ZIG_VERSION}.tar.xz"
ZIG_DIR="$CACHE_DIR/zig-${ZIG_VERSION}"
download_verified "$ZIG_X86_64_LINUX_URL" "$ZIG_TAR" "$ZIG_X86_64_LINUX_SHA256" "Zig $ZIG_VERSION"
if [[ ! -x "$ZIG_DIR/zig" ]]; then
    rm -rf "$ZIG_DIR"
    mkdir -p "$ZIG_DIR"
    tar -xJ --strip-components=1 -C "$ZIG_DIR" -f "$ZIG_TAR"
fi
ZIG_BIN="$ZIG_DIR/zig"
ACTUAL_ZIG_VER="$("$ZIG_BIN" version)"
if [[ "$ACTUAL_ZIG_VER" != "$ZIG_VERSION" ]]; then
    echo "Error: expected Zig $ZIG_VERSION, got $ACTUAL_ZIG_VER" >&2
    exit 1
fi
echo "[android-deps] Using verified Zig $ACTUAL_ZIG_VER ($ZIG_BIN)"

# 4. Fetch pinned ghostty-org/ghostty commit
GHOSTTY_SRC="$CACHE_DIR/ghostty-${GHOSTTY_COMMIT_SHA:0:12}"
if [[ ! -d "$GHOSTTY_SRC/.git" ]]; then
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

verify_android_vt_so() {
    local so_path="$1" expected_abi="$2"
    local soname
    soname="$(readelf -d "$so_path" | awk '/\(SONAME\)/ {gsub(/[\[\]]/, "", $NF); print $NF}')"
    if [[ "$soname" != "libghostty-vt.so" ]]; then
        echo "Error: $so_path DT_SONAME is '$soname', expected 'libghostty-vt.so'" >&2
        exit 1
    fi
    if readelf -d "$so_path" | grep -qE 'lib(hwy|simdutf|c\+\+)'; then
        echo "Error: $so_path unexpectedly links SIMD or libc++" >&2
        exit 1
    fi
    if ! readelf -lW "$so_path" | awk '/^[[:space:]]*LOAD/ { if ($NF != "0x4000") exit 1 }'; then
        echo "Error: $so_path LOAD segment is not 16 KB aligned (0x4000)" >&2
        exit 1
    fi
    if [[ "$expected_abi" == "arm64-v8a" ]] && ! file "$so_path" | grep -q "ARM aarch64"; then
        echo "Error: $so_path is not ARM aarch64" >&2
        exit 1
    fi
    if [[ "$expected_abi" == "x86_64" ]] && ! file "$so_path" | grep -q "x86-64"; then
        echo "Error: $so_path is not x86-64" >&2
        exit 1
    fi
}

# 5. Cross-compile libghostty-vt (cached per commit+version+NDK) & produce Android-SONAME .so
VT_CACHE="$CACHE_DIR/android-vt-${GHOSTTY_COMMIT_SHA:0:12}-${LIBGHOSTTY_VT_VERSION}-ndk${NDK_VERSION}"
build_vt_abi() {
    local abi="$1" zig_target="$2" clang_bin="$3"
    local cached="$VT_CACHE/$abi"
    local cached_so="$cached/lib/libghostty-vt.so"

    if [[ ! -f "$cached_so" || ! -f "$cached/include/ghostty/vt.h" ]]; then
        echo "[android-deps] Building libghostty-vt $LIBGHOSTTY_VT_VERSION for $abi ($zig_target)..."
        local zig_out="$cached/zig-out"
        rm -rf "$cached"
        mkdir -p "$cached/lib" "$zig_out"
        (cd "$GHOSTTY_SRC" && "$ZIG_BIN" build \
            -Demit-lib-vt \
            -Doptimize=ReleaseFast \
            -Dtarget="$zig_target" \
            -Dcpu=baseline \
            -Dsimd=false \
            -Dlib-version-string="$LIBGHOSTTY_VT_VERSION" \
            --prefix "$zig_out")

        # Link Zig's PIC static archive into an Android-loadable unversioned SONAME .so (16 KB aligned)
        "$TOOLCHAIN/$clang_bin" -shared \
            -Wl,-soname,libghostty-vt.so \
            -Wl,-z,max-page-size=16384 \
            -Wl,--version-script="$GHOSTTY_SRC/src/terminal/c/ghostty-vt.map" \
            -Wl,--gc-sections \
            -Wl,--whole-archive "$zig_out/lib/libghostty-vt.a" -Wl,--no-whole-archive \
            -lm \
            -o "$cached_so"
        "$TOOLCHAIN/llvm-strip" --strip-unneeded "$cached_so"
        cp -a "$zig_out/include" "$cached/include"
    fi

    verify_android_vt_so "$cached_so" "$abi"
    mkdir -p "$PREBUILT_DIR/$abi/lib" "$PREBUILT_DIR/$abi/include" "$PREBUILT_DIR/jniLibs/$abi"
    cp -f "$cached_so" "$PREBUILT_DIR/$abi/lib/libghostty-vt.so"
    cp -f "$cached_so" "$PREBUILT_DIR/jniLibs/$abi/libghostty-vt.so"
    cp -a "$cached/include/." "$PREBUILT_DIR/$abi/include/"
}

build_vt_abi "arm64-v8a" "aarch64-linux-android.${API_LEVEL}" "aarch64-linux-android${API_LEVEL}-clang"
build_vt_abi "x86_64" "x86_64-linux-android.${API_LEVEL}" "x86_64-linux-android${API_LEVEL}-clang"

# 6. Fetch & SHA-256 verify libsodium 1.0.22 and cross-compile static libsodium.a
SODIUM_TAR="$CACHE_DIR/libsodium-${LIBSODIUM_VERSION}.tar.gz"
download_verified "$LIBSODIUM_URL" "$SODIUM_TAR" "$LIBSODIUM_SHA256" "libsodium $LIBSODIUM_VERSION"

SODIUM_CACHE="$CACHE_DIR/android-libsodium-${LIBSODIUM_VERSION}-ndk${NDK_VERSION}"
build_sodium_abi() {
    local abi="$1" host_triple="$2" clang_bin="$3"
    local cached="$SODIUM_CACHE/$abi"

    if [[ ! -f "$cached/lib/libsodium.a" || ! -f "$cached/include/sodium.h" ]]; then
        echo "[android-deps] Building libsodium $LIBSODIUM_VERSION for $abi..."
        local work
        work="$(mktemp -d)"
        tar -xzf "$SODIUM_TAR" -C "$work"
        local src="$work/libsodium-${LIBSODIUM_VERSION}"
        local bdir="$work/build"
        rm -rf "$cached"
        mkdir -p "$bdir" "$cached"
        (cd "$bdir" && \
            CC="$TOOLCHAIN/$clang_bin" \
            AR="$TOOLCHAIN/llvm-ar" \
            RANLIB="$TOOLCHAIN/llvm-ranlib" \
            STRIP="$TOOLCHAIN/llvm-strip" \
            CFLAGS="-O3 -fPIC" \
            "$src/configure" \
                --host="$host_triple" \
                --prefix="$cached" \
                --enable-static \
                --disable-shared \
                --disable-pie >/dev/null && \
            make -j"$(nproc)" >/dev/null && \
            make install >/dev/null)
        rm -rf "$work"
    fi

    mkdir -p "$PREBUILT_DIR/$abi/lib" "$PREBUILT_DIR/$abi/include"
    cp -f "$cached/lib/libsodium.a" "$PREBUILT_DIR/$abi/lib/libsodium.a"
    cp -a "$cached/include/." "$PREBUILT_DIR/$abi/include/"
}

build_sodium_abi "arm64-v8a" "aarch64-linux-android" "aarch64-linux-android${API_LEVEL}-clang"
build_sodium_abi "x86_64" "x86_64-linux-android" "x86_64-linux-android${API_LEVEL}-clang"

echo "[android-deps] Prebuilt Android native dependencies staged cleanly under $PREBUILT_DIR:"
ls -lh "$PREBUILT_DIR/arm64-v8a/lib/" "$PREBUILT_DIR/x86_64/lib/"
