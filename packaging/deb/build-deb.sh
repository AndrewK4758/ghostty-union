#!/usr/bin/env bash
set -euo pipefail

# Build a Debian 13+ / Ubuntu 25.04+ .deb for Ghostty Union with a privately
# bundled, Zig-built libghostty-vt.so.1 resolved via $ORIGIN/../lib/ghostty-union.
# Uses -DGHOSTTY_UNION_ENABLE_KSYSGUARD=OFF to avoid pulling KDE Plasma 6 deps.

SOURCE_DIR=""
OUTPUT_DIR=""
VERSION=""
ENV_FILE=""
CACHE_DIR="${TMPDIR:-/tmp}/ghostty-union-deb-cache"
SKIP_TESTS=0

usage() {
    cat <<EOF
Usage: $(basename "$0") --source-dir <dir> --output-dir <dir> --version <ver> [OPTIONS]

Options:
  --source-dir <dir>   Ghostty Union source tree
  --output-dir <dir>   Directory to receive ghostty-union_<ver>-1_amd64.deb
  --version <ver>      Package version without leading 'v' (e.g. 1.6.0)
  --env-file <path>    Override packaging/libghostty-vt.env pin file
  --cache-dir <dir>    Cache directory for Zig tarball & libghostty-vt build
  --skip-tests         Skip ctest during package build
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --source-dir) [[ $# -ge 2 ]] || { usage >&2; exit 2; }; SOURCE_DIR="$2"; shift 2 ;;
        --output-dir) [[ $# -ge 2 ]] || { usage >&2; exit 2; }; OUTPUT_DIR="$2"; shift 2 ;;
        --version)    [[ $# -ge 2 ]] || { usage >&2; exit 2; }; VERSION="$2"; shift 2 ;;
        --env-file)   [[ $# -ge 2 ]] || { usage >&2; exit 2; }; ENV_FILE="$2"; shift 2 ;;
        --cache-dir)  [[ $# -ge 2 ]] || { usage >&2; exit 2; }; CACHE_DIR="$2"; shift 2 ;;
        --skip-tests) SKIP_TESTS=1; shift ;;
        -h|--help)    usage; exit 0 ;;
        *)            echo "Error: Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

[[ -n "$SOURCE_DIR" && -n "$OUTPUT_DIR" && -n "$VERSION" ]] || { usage >&2; exit 2; }
VERSION="${VERSION#v}"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Error: Invalid --version '$VERSION' (expected X.Y.Z)." >&2; exit 2; }
SOURCE_DIR="$(cd "$SOURCE_DIR" && pwd)"
mkdir -p "$OUTPUT_DIR" "$CACHE_DIR"
OUTPUT_DIR="$(cd "$OUTPUT_DIR" && pwd)"
CACHE_DIR="$(cd "$CACHE_DIR" && pwd)"

if [[ -z "$ENV_FILE" ]]; then
    ENV_FILE="$SOURCE_DIR/packaging/libghostty-vt.env"
fi
[[ -r "$ENV_FILE" ]] || { echo "Error: Pin file not readable: $ENV_FILE" >&2; exit 1; }

# shellcheck disable=SC1090
source "$ENV_FILE"
for var in GHOSTTY_COMMIT_SHA LIBGHOSTTY_VT_VERSION ZIG_VERSION ZIG_X86_64_LINUX_URL ZIG_X86_64_LINUX_SHA256; do
    if [[ -z "${!var:-}" ]]; then
        echo "Error: Required pin variable $var is empty in $ENV_FILE" >&2
        exit 1
    fi
done

WORK_DIR="$(mktemp -d)"
cleanup() { rm -rf "$WORK_DIR"; }
trap cleanup EXIT

# 1. Fetch and SHA-256 verify official Zig toolchain.
ZIG_TARBALL="$CACHE_DIR/zig-x86_64-linux-${ZIG_VERSION}.tar.xz"
ZIG_DIR="$CACHE_DIR/zig-${ZIG_VERSION}"
if [[ ! -f "$ZIG_TARBALL" ]]; then
    echo "[deb] Downloading Zig $ZIG_VERSION..."
    curl -fsSL "$ZIG_X86_64_LINUX_URL" -o "${ZIG_TARBALL}.tmp"
    mv -f "${ZIG_TARBALL}.tmp" "$ZIG_TARBALL"
fi
ACTUAL_ZIG_SHA="$(sha256sum "$ZIG_TARBALL" | awk '{print $1}')"
if [[ "$ACTUAL_ZIG_SHA" != "$ZIG_X86_64_LINUX_SHA256" ]]; then
    echo "Error: Zig SHA-256 mismatch! Expected $ZIG_X86_64_LINUX_SHA256, got $ACTUAL_ZIG_SHA" >&2
    rm -f "$ZIG_TARBALL"
    exit 1
fi
if [[ ! -x "$ZIG_DIR/zig" ]]; then
    rm -rf "$ZIG_DIR"
    mkdir -p "$ZIG_DIR"
    tar -xJ --strip-components=1 -C "$ZIG_DIR" -f "$ZIG_TARBALL"
fi
ZIG_BIN="$ZIG_DIR/zig"

# 2. Fetch pinned ghostty-org/ghostty commit and build self-contained libghostty-vt (-Dsimd=false).
VT_PREFIX="$CACHE_DIR/libghostty-vt-${GHOSTTY_COMMIT_SHA:0:12}-${LIBGHOSTTY_VT_VERSION}-nosimd"
if [[ ! -f "$VT_PREFIX/lib/libghostty-vt.so.1" ]]; then
    GHOSTTY_SRC="$WORK_DIR/ghostty"
    echo "[deb] Fetching ghostty-org/ghostty@$GHOSTTY_COMMIT_SHA..."
    git init -q "$GHOSTTY_SRC"
    git -C "$GHOSTTY_SRC" remote add origin https://github.com/ghostty-org/ghostty.git
    git -C "$GHOSTTY_SRC" fetch --depth 1 origin "$GHOSTTY_COMMIT_SHA"
    git -C "$GHOSTTY_SRC" checkout -q --detach FETCH_HEAD
    ACTUAL_COMMIT="$(git -C "$GHOSTTY_SRC" rev-parse HEAD)"
    if [[ "$ACTUAL_COMMIT" != "$GHOSTTY_COMMIT_SHA" ]]; then
        echo "Error: ghostty commit mismatch! Expected $GHOSTTY_COMMIT_SHA, got $ACTUAL_COMMIT" >&2
        exit 1
    fi

    echo "[deb] Building libghostty-vt $LIBGHOSTTY_VT_VERSION (-Dsimd=false -Dcpu=baseline)..."
    rm -rf "$VT_PREFIX"
    (cd "$GHOSTTY_SRC" && "$ZIG_BIN" build \
        -Demit-lib-vt \
        -Doptimize=ReleaseFast \
        -Dcpu=baseline \
        -Dsimd=false \
        -Dlib-version-string="$LIBGHOSTTY_VT_VERSION" \
        --prefix "$VT_PREFIX")
fi

if [[ ! -f "$VT_PREFIX/lib/libghostty-vt.so.1" ]]; then
    echo "Error: Expected shared library $VT_PREFIX/lib/libghostty-vt.so.1 not produced." >&2
    exit 1
fi
if readelf -d "$VT_PREFIX/lib/libghostty-vt.so.1" | grep -qE 'lib(hwy|simdutf|c\+\+)'; then
    echo "Error: libghostty-vt.so.1 unexpectedly links SIMD/libc++ libraries under -Dsimd=false." >&2
    readelf -d "$VT_PREFIX/lib/libghostty-vt.so.1" >&2
    exit 1
fi

# 3. Configure, build, optionally test, and stage ghostty-union.
BUILD_DIR="$WORK_DIR/build"
STAGE_DIR="$WORK_DIR/stage"
cmake -S "$SOURCE_DIR" -B "$BUILD_DIR" \
    -GNinja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_PREFIX_PATH="$VT_PREFIX" \
    -DGHOSTTY_UNION_ENABLE_KSYSGUARD=OFF \
    -DGHOSTTY_UNION_PACKAGED=ON \
    -DGHOSTTY_UNION_PACKAGE_MANAGER=apt \
    -DGHOSTTY_UNION_PRIVATE_LIBDIR=lib/ghostty-union
cmake --build "$BUILD_DIR" -j"$(nproc)"

if [[ "$SKIP_TESTS" -eq 0 ]]; then
    LD_LIBRARY_PATH="$VT_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
        QT_QPA_PLATFORM=offscreen \
        ctest --test-dir "$BUILD_DIR" --output-on-failure
fi

DESTDIR="$STAGE_DIR" cmake --install "$BUILD_DIR"
mkdir -p "$STAGE_DIR/usr/lib/ghostty-union"
cp -a "$VT_PREFIX/lib/libghostty-vt.so.1"* "$STAGE_DIR/usr/lib/ghostty-union/"

# 4. Compute exact runtime Depends using dpkg-shlibdeps with a scoped shlibs.local
#    covering only the privately bundled libghostty-vt.so.1 (no blanket ignore flag).
SHLIB_DIR="$WORK_DIR/shlib"
mkdir -m 0755 -p "$SHLIB_DIR/debian" "$STAGE_DIR/DEBIAN"
cat > "$SHLIB_DIR/debian/control" <<EOF
Source: ghostty-union
Section: x11
Priority: optional
Maintainer: Andrew Klapper <ak475826@gmail.com>

Package: ghostty-union
Architecture: amd64
Description: Native Qt6 terminal emulator powered by libghostty-vt
EOF
echo "libghostty-vt 1 ghostty-union-private-vt" > "$SHLIB_DIR/debian/shlibs.local"

SHLIB_RAW="$(cd "$SHLIB_DIR" && dpkg-shlibdeps -O \
    -l"$STAGE_DIR/usr/lib/ghostty-union" \
    -L"$SHLIB_DIR/debian/shlibs.local" \
    "$STAGE_DIR/usr/bin/ghostty-union" \
    "$STAGE_DIR/usr/lib/ghostty-union/libghostty-vt.so.1")"
RUNTIME_DEPENDS="$(printf '%s\n' "$SHLIB_RAW" \
    | sed -n 's/^shlibs:Depends=//p' \
    | tr ',' '\n' \
    | sed 's/^[[:space:]]*//; s/[[:space:]]*$//' \
    | grep -v '^ghostty-union-private-vt$' \
    | grep -v '^$' \
    | paste -sd ',' - \
    | sed 's/,/, /g')"
if [[ -z "$RUNTIME_DEPENDS" ]]; then
    echo "Error: dpkg-shlibdeps produced empty Depends string." >&2
    exit 1
fi
if printf '%s\n' "$RUNTIME_DEPENDS" | grep -qi 'ksysguard'; then
    echo "Error: Unexpected KDE KSysGuard dependency detected: $RUNTIME_DEPENDS" >&2
    exit 1
fi

INSTALLED_KB="$(du -sk "$STAGE_DIR" | awk '{print $1}')"
cat > "$STAGE_DIR/DEBIAN/control" <<EOF
Package: ghostty-union
Version: ${VERSION}-1
Section: x11
Priority: optional
Architecture: amd64
Installed-Size: ${INSTALLED_KB}
Depends: ${RUNTIME_DEPENDS}
Recommends: qt6-wayland, network-manager
Maintainer: Andrew Klapper <ak475826@gmail.com>
Homepage: https://github.com/AndrewK4758/ghostty-union
Description: Native Qt6 terminal emulator powered by libghostty-vt
 Ghostty Union is a Qt6 Widgets terminal emulator built on libghostty-vt with
 Solar Forge styling, dynamic nested split panes, session restoration, and a
 live system telemetry cockpit bar.
EOF

DEB_OUT="$OUTPUT_DIR/ghostty-union_${VERSION}-1_amd64.deb"
dpkg-deb --root-owner-group --build "$STAGE_DIR" "$DEB_OUT"
echo "[deb] Built $DEB_OUT"
