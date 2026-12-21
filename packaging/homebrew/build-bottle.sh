#!/usr/bin/env bash
set -euo pipefail

# Build and verify an ad-hoc-signed Homebrew bottle on macOS using a temporary local tap.
# Validates Formula resource pins against packaging/libghostty-vt.env on any OS.

SOURCE_DIR=""
OUTPUT_DIR=""
VERSION=""
ENV_FILE=""
FORMULA_FILE=""
BOTTLE_TAG=""
ROOT_URL=""
VERIFY_PINS_ONLY=0

usage() {
    cat <<EOF
Usage: $(basename "$0") --source-dir <dir> --output-dir <dir> --version <ver> [OPTIONS]

Options:
  --source-dir <dir>   Ghostty Union source tree
  --output-dir <dir>   Directory to receive single-dash bottle tarball and JSON
  --version <ver>      Release version without leading 'v' (e.g. 1.6.1)
  --env-file <path>    Override packaging/libghostty-vt.env pin file
  --formula <path>     Override packaging/homebrew/ghostty-union.rb template
  --bottle-tag <tag>   Override Homebrew bottle tag metadata
  --root-url <url>     Override GitHub Releases bottle download root_url
  --verify-pins-only   Validate Formula pins against libghostty-vt.env and exit
EOF
}

fail_bottle() {
    local reason="$1"
    shift
    echo "seam_type=BOUNDARY_FAULT release.macos.bottle_verification_failed reason=${reason}: $*" >&2
    exit 1
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --source-dir)       [[ $# -ge 2 ]] || { usage >&2; exit 2; }; SOURCE_DIR="$2"; shift 2 ;;
        --output-dir)       [[ $# -ge 2 ]] || { usage >&2; exit 2; }; OUTPUT_DIR="$2"; shift 2 ;;
        --version)          [[ $# -ge 2 ]] || { usage >&2; exit 2; }; VERSION="$2"; shift 2 ;;
        --env-file)         [[ $# -ge 2 ]] || { usage >&2; exit 2; }; ENV_FILE="$2"; shift 2 ;;
        --formula)          [[ $# -ge 2 ]] || { usage >&2; exit 2; }; FORMULA_FILE="$2"; shift 2 ;;
        --bottle-tag)       [[ $# -ge 2 ]] || { usage >&2; exit 2; }; BOTTLE_TAG="$2"; shift 2 ;;
        --root-url)         [[ $# -ge 2 ]] || { usage >&2; exit 2; }; ROOT_URL="$2"; shift 2 ;;
        --verify-pins-only) VERIFY_PINS_ONLY=1; shift ;;
        -h|--help)          usage; exit 0 ;;
        *)                  echo "Error: Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

[[ -n "$SOURCE_DIR" && -n "$VERSION" ]] || { usage >&2; exit 2; }
VERSION="${VERSION#v}"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Error: Invalid --version '$VERSION' (expected X.Y.Z)." >&2; exit 2; }

SOURCE_DIR="$(cd "$SOURCE_DIR" && pwd)"
ENV_FILE="${ENV_FILE:-$SOURCE_DIR/packaging/libghostty-vt.env}"
FORMULA_FILE="${FORMULA_FILE:-$SOURCE_DIR/packaging/homebrew/ghostty-union.rb}"
ROOT_URL="${ROOT_URL:-https://github.com/AndrewK4758/ghostty-union/releases/download/v${VERSION}}"

[[ -r "$ENV_FILE" ]] || fail_bottle "pin_mismatch" "Pin file not readable: $ENV_FILE"
[[ -r "$FORMULA_FILE" ]] || fail_bottle "pin_mismatch" "Formula file not readable: $FORMULA_FILE"

# shellcheck disable=SC1090
source "$ENV_FILE"
for var in GHOSTTY_COMMIT_SHA LIBGHOSTTY_VT_VERSION ZIG_VERSION \
           ZIG_AARCH64_MACOS_URL ZIG_AARCH64_MACOS_SHA256 \
           ZIG_X86_64_MACOS_URL ZIG_X86_64_MACOS_SHA256; do
    if [[ -z "${!var:-}" ]]; then
        fail_bottle "pin_mismatch" "Required pin variable $var is empty in $ENV_FILE"
    fi
done

verify_formula_pins() {
    python3 - "$FORMULA_FILE" \
        "$GHOSTTY_COMMIT_SHA" "$LIBGHOSTTY_VT_VERSION" \
        "$ZIG_AARCH64_MACOS_URL" "$ZIG_AARCH64_MACOS_SHA256" \
        "$ZIG_X86_64_MACOS_URL" "$ZIG_X86_64_MACOS_SHA256" <<'PY'
import pathlib, sys
formula = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")
checks = [
    ("GHOSTTY_COMMIT_SHA", f'revision: "{sys.argv[2]}"'),
    ("LIBGHOSTTY_VT_VERSION", f'-Dlib-version-string={sys.argv[3]}'),
    ("ZIG_AARCH64_MACOS_URL", f'url "{sys.argv[4]}"'),
    ("ZIG_AARCH64_MACOS_SHA256", f'sha256 "{sys.argv[5]}"'),
    ("ZIG_X86_64_MACOS_URL", f'url "{sys.argv[6]}"'),
    ("ZIG_X86_64_MACOS_SHA256", f'sha256 "{sys.argv[7]}"'),
]
for label, needle in checks:
    if needle not in formula:
        sys.stderr.write(f"seam_type=BOUNDARY_FAULT release.macos.bottle_verification_failed reason=pin_mismatch: {label} ({needle}) missing from {sys.argv[1]}\n")
        sys.exit(1)
PY
}

verify_formula_pins
echo "[homebrew] Verified Formula resource pins against $ENV_FILE"

if [[ "$VERIFY_PINS_ONLY" -eq 1 ]]; then
    exit 0
fi

[[ -n "$OUTPUT_DIR" ]] || { usage >&2; exit 2; }
[[ "$(uname -s)" == "Darwin" ]] || { echo "Error: Homebrew bottle builds require macOS (Darwin)." >&2; exit 1; }
command -v brew >/dev/null 2>&1 || { echo "Error: brew not found in PATH." >&2; exit 1; }

mkdir -p "$OUTPUT_DIR"
OUTPUT_DIR="$(cd "$OUTPUT_DIR" && pwd)"

WORK_DIR="$(mktemp -d)"
TAP_NAME="andrewk4758/gu-local-bottle-$$"
cleanup() {
    brew untrust --formula "${TAP_NAME}/ghostty-union" >/dev/null 2>&1 || true
    brew untap "$TAP_NAME" >/dev/null 2>&1 || true
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT INT TERM

# Create deterministic source tarball matching GitHub archive layout.
SRC_TAR="$WORK_DIR/ghostty-union-${VERSION}.tar.gz"
tar -czf "$SRC_TAR" \
    --exclude='.git' --exclude='build' --exclude='dist-macos' \
    -s ",^\.,ghostty-union-${VERSION}," \
    -C "$SOURCE_DIR" .
SRC_SHA="$(shasum -a 256 "$SRC_TAR" | awk '{print $1}')"

brew tap-new --no-git "$TAP_NAME" >/dev/null
TAP_REPO="$(brew --repository "$TAP_NAME")"
LOCAL_FORMULA="$TAP_REPO/Formula/ghostty-union.rb"
mkdir -p "$TAP_REPO/Formula"

python3 - "$FORMULA_FILE" "$LOCAL_FORMULA" "$SRC_TAR" "$SRC_SHA" "$VERSION" <<'PY'
import pathlib, re, sys
src, dst, tar_path, sha, ver = sys.argv[1:]
text = pathlib.Path(src).read_text(encoding="utf-8")
text, nu = re.subn(r'^\s*url\s+"[^"]+"', lambda _: f'  url "file://{tar_path}"', text, count=1, flags=re.M)
text, ns = re.subn(r'^\s*sha256\s+"[^"]+"', lambda _: f'  sha256 "{sha}"', text, count=1, flags=re.M)
text, nv = re.subn(r'^\s*version\s+"[^"]+"', lambda _: f'  version "{ver}"', text, count=1, flags=re.M)
if nu != 1 or ns != 1 or nv != 1:
    raise SystemExit(f"seam_type=BOUNDARY_FAULT release.macos.bottle_verification_failed reason=pin_mismatch: header patch counts url={nu} sha={ns} ver={nv}")
pathlib.Path(dst).write_text(text, encoding="utf-8")
PY

brew uninstall --force ghostty-union >/dev/null 2>&1 || true
brew install --build-bottle "${TAP_NAME}/ghostty-union"

PREFIX="$(brew --prefix ghostty-union)"
EXE="$PREFIX/bin/ghostty-union"
[[ -x "$EXE" ]] || fail_bottle "otool_leak" "Missing built executable: $EXE"
if [[ -e "$PREFIX/bin/ghostty-union-update" ]]; then
    fail_bottle "otool_leak" "Packaged Homebrew build unexpectedly contains ghostty-union-update"
fi

# Verify ad-hoc codesign and otool linkage hygiene (excluding system /usr/lib/libc++.1.dylib).
if ! codesign --verify --strict --verbose=2 "$EXE"; then
    fail_bottle "codesign_invalid" "codesign verification failed for $EXE"
fi
dylib_count=0
shopt -s nullglob
for dylib in "$PREFIX/lib/ghostty-union"/libghostty-vt*.dylib; do
    [[ -f "$dylib" && ! -L "$dylib" ]] || continue
    dylib_count=$((dylib_count + 1))
    if ! codesign --verify --strict --verbose=2 "$dylib"; then
        fail_bottle "codesign_invalid" "codesign verification failed for $dylib"
    fi
    otool_dlib="$(otool -L "$dylib")"
    if grep -qE '(/Users/runner/|/private/tmp/|/tmp/)' <<<"$otool_dlib"; then
        fail_bottle "otool_leak" "Build-host path leaked into $dylib: $otool_dlib"
    fi
    if grep -vE '^[[:space:]]*/usr/lib/libc\+\+(abi)?\.' <<<"$otool_dlib" | grep -qE '(libhwy|libsimdutf|libc\+\+)'; then
        fail_bottle "simd_dep_leak" "Unexpected non-system SIMD/libc++ dep in $dylib: $otool_dlib"
    fi
    otool_dlib_load="$(otool -l "$dylib")"
    if grep -qE '(/Users/runner/|/private/tmp/|/tmp/)' <<<"$otool_dlib_load"; then
        fail_bottle "otool_leak" "Build-host path leaked into load commands of $dylib"
    fi
done
shopt -u nullglob
[[ "$dylib_count" -ge 1 ]] || fail_bottle "otool_leak" "No real libghostty-vt dylib found in $PREFIX/lib/ghostty-union"
otool_exe="$(otool -L "$EXE")"
if grep -qE '(/Users/runner/|/private/tmp/|/tmp/)' <<<"$otool_exe"; then
    fail_bottle "otool_leak" "Build-host path leaked into $EXE: $otool_exe"
fi
otool_rpath="$(otool -l "$EXE")"
if grep -qE '(/Users/runner/|/private/tmp/|/tmp/)' <<<"$otool_rpath"; then
    fail_bottle "otool_leak" "Build-host path leaked into LC_RPATH/load commands of $EXE"
fi

VER_OUT="$(QT_QPA_PLATFORM=offscreen "$EXE" --version)"
if ! grep -q "$VERSION" <<<"$VER_OUT"; then
    fail_bottle "otool_leak" "Unexpected --version output: $VER_OUT"
fi

BOTTLE_DIR="$WORK_DIR/bottle"
mkdir -p "$BOTTLE_DIR"
(
    cd "$BOTTLE_DIR"
    brew bottle --json --no-rebuild --root-url="$ROOT_URL" "${TAP_NAME}/ghostty-union"
)

shopt -s nullglob
raw_tars=("$BOTTLE_DIR"/*.bottle.tar.gz)
raw_jsons=("$BOTTLE_DIR"/*.bottle.json)
shopt -u nullglob
[[ ${#raw_tars[@]} -eq 1 && ${#raw_jsons[@]} -eq 1 ]] \
    || fail_bottle "bottle_filename_invalid" "Expected 1 bottle tarball and 1 JSON in $BOTTLE_DIR"

RAW_TAR="$(basename "${raw_tars[0]}")"
RAW_JSON="$(basename "${raw_jsons[0]}")"
SINGLE_TAR="${RAW_TAR/ghostty-union--/ghostty-union-}"
SINGLE_JSON="${RAW_JSON/ghostty-union--/ghostty-union-}"
if [[ "$SINGLE_TAR" == *"--"* || "$SINGLE_JSON" == *"--"* ]]; then
    fail_bottle "bottle_filename_invalid" "Unexpected double-dash remaining in bottle filename: $SINGLE_TAR / $SINGLE_JSON"
fi

cp -f "${raw_tars[0]}" "$OUTPUT_DIR/$SINGLE_TAR"
python3 - "${raw_jsons[0]}" "$OUTPUT_DIR/$SINGLE_JSON" "$RAW_TAR" "$SINGLE_TAR" "${BOTTLE_TAG:-}" <<'PY'
import json, pathlib, sys
src, dst, raw_name, single_name, tag_override = sys.argv[1:]
data = json.loads(pathlib.Path(src).read_text(encoding="utf-8"))
for entry in data.values():
    tags = entry.get("bottle", {}).get("tags", {})
    for info in tags.values():
        if info.get("filename") == raw_name:
            info["filename"] = single_name
        if info.get("local_filename") == raw_name:
            info["local_filename"] = single_name
    if tag_override and len(tags) == 1:
        old_tag = next(iter(tags.keys()))
        if old_tag != tag_override:
            tags[tag_override] = tags.pop(old_tag)
pathlib.Path(dst).write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
PY

# Pour bottle smoke test using the raw double-dash tarball expected by Homebrew's local parser.
brew uninstall --force ghostty-union >/dev/null 2>&1 || true
if brew trust --help >/dev/null 2>&1; then
    brew trust --formula "${TAP_NAME}/ghostty-union" >/dev/null
fi
brew install "${raw_tars[0]}"
POURED_PREFIX="$(brew --prefix ghostty-union)"
POURED_EXE="$POURED_PREFIX/bin/ghostty-union"
if ! codesign --verify --strict --verbose=2 "$POURED_EXE"; then
    fail_bottle "codesign_invalid" "Post-pour codesign verification failed for $POURED_EXE"
fi
shopt -s nullglob
for pdylib in "$POURED_PREFIX/lib/ghostty-union"/libghostty-vt*.dylib; do
    [[ -f "$pdylib" && ! -L "$pdylib" ]] || continue
    if ! codesign --verify --strict --verbose=2 "$pdylib"; then
        fail_bottle "codesign_invalid" "Post-pour codesign verification failed for $pdylib"
    fi
done
shopt -u nullglob
POURED_VER="$(QT_QPA_PLATFORM=offscreen "$POURED_EXE" --version)"
if ! grep -q "$VERSION" <<<"$POURED_VER"; then
    fail_bottle "otool_leak" "Unexpected post-pour --version output: $POURED_VER"
fi

echo "[homebrew] Built and verified $OUTPUT_DIR/$SINGLE_TAR"
