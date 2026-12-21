#!/usr/bin/env bash
set -euo pipefail

# Build a Fedora 41+ .rpm for Ghostty Union with a privately bundled, Zig-built
# libghostty-vt.so.1 excluded from global RPM Provides/Requires.

SOURCE_DIR=""
OUTPUT_DIR=""
VERSION=""
ENV_FILE=""
CACHE_DIR="${TMPDIR:-/tmp}/ghostty-union-rpm-cache"
SKIP_TESTS=0

usage() {
    cat <<EOF
Usage: $(basename "$0") --source-dir <dir> --output-dir <dir> --version <ver> [OPTIONS]

Options:
  --source-dir <dir>   Ghostty Union source tree
  --output-dir <dir>   Directory to receive ghostty-union-<ver>-1.*.x86_64.rpm
  --version <ver>      Package version without leading 'v' (e.g. 1.6.0)
  --env-file <path>    Override packaging/libghostty-vt.env pin file
  --cache-dir <dir>    Cache directory for Zig tarball & libghostty-vt build
  --skip-tests         Skip ctest in %%check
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
    echo "[rpm] Downloading Zig $ZIG_VERSION..."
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
    echo "[rpm] Fetching ghostty-org/ghostty@$GHOSTTY_COMMIT_SHA..."
    git init -q "$GHOSTTY_SRC"
    git -C "$GHOSTTY_SRC" remote add origin https://github.com/ghostty-org/ghostty.git
    git -C "$GHOSTTY_SRC" fetch --depth 1 origin "$GHOSTTY_COMMIT_SHA"
    git -C "$GHOSTTY_SRC" checkout -q --detach FETCH_HEAD
    ACTUAL_COMMIT="$(git -C "$GHOSTTY_SRC" rev-parse HEAD)"
    if [[ "$ACTUAL_COMMIT" != "$GHOSTTY_COMMIT_SHA" ]]; then
        echo "Error: ghostty commit mismatch! Expected $GHOSTTY_COMMIT_SHA, got $ACTUAL_COMMIT" >&2
        exit 1
    fi

    echo "[rpm] Building libghostty-vt $LIBGHOSTTY_VT_VERSION (-Dsimd=false -Dcpu=baseline)..."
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

# 3. Package source tarball and invoke rpmbuild.
RPMBUILD_DIR="$WORK_DIR/rpmbuild"
mkdir -p "$RPMBUILD_DIR"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}
SRC_TAR="$RPMBUILD_DIR/SOURCES/ghostty-union-${VERSION}.tar.gz"
tar -czf "$SRC_TAR" \
    --exclude='.git' \
    --exclude='build' \
    --exclude='dist-rpm' \
    --exclude="*.rpm" \
    --transform="s,^\.,ghostty-union-${VERSION}," \
    -C "$SOURCE_DIR" .

HAS_LICENSE=0
[[ -f "$SOURCE_DIR/LICENSE" ]] && HAS_LICENSE=1

rpmbuild -bb \
    --define "_topdir $RPMBUILD_DIR" \
    --define "pkg_version $VERSION" \
    --define "ghostty_vt_prefix $VT_PREFIX" \
    --define "skip_tests $SKIP_TESTS" \
    --define "has_license_file $HAS_LICENSE" \
    "$SOURCE_DIR/packaging/rpm/ghostty-union.spec"

cp -v "$RPMBUILD_DIR"/RPMS/x86_64/ghostty-union-*.rpm "$OUTPUT_DIR/"
echo "[rpm] Built RPM in $OUTPUT_DIR"
