#!/usr/bin/env bash
set -euo pipefail

# Safely update a Homebrew Formula's version, source tarball URL/SHA-256, and
# bottle do block from a single-dash bottle JSON without using eval.

FORMULA=""
BOTTLE_JSON=""
VERSION=""
SOURCE_SHA256=""
ROOT_URL=""
ENV_FILE=""

usage() {
    cat <<EOF
Usage: $(basename "$0") --formula <path> --bottle-json <path> --version <ver> --source-sha256 <hex> --root-url <https-url> [OPTIONS]

Options:
  --formula <path>       Path to Formula/ghostty-union.rb to update in place
  --bottle-json <path>   Single-dash *.bottle.json produced by build-bottle.sh
  --version <ver>        Release version without leading 'v' (e.g. 1.6.1)
  --source-sha256 <hex>  64-hex SHA-256 of GitHub release source tarball
  --root-url <url>       HTTPS GitHub Release download URL base
  --env-file <path>      Optional packaging/libghostty-vt.env for pin drift check
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --formula)       [[ $# -ge 2 ]] || { usage >&2; exit 2; }; FORMULA="$2"; shift 2 ;;
        --bottle-json)   [[ $# -ge 2 ]] || { usage >&2; exit 2; }; BOTTLE_JSON="$2"; shift 2 ;;
        --version)       [[ $# -ge 2 ]] || { usage >&2; exit 2; }; VERSION="$2"; shift 2 ;;
        --source-sha256) [[ $# -ge 2 ]] || { usage >&2; exit 2; }; SOURCE_SHA256="$2"; shift 2 ;;
        --root-url)      [[ $# -ge 2 ]] || { usage >&2; exit 2; }; ROOT_URL="$2"; shift 2 ;;
        --env-file)      [[ $# -ge 2 ]] || { usage >&2; exit 2; }; ENV_FILE="$2"; shift 2 ;;
        -h|--help)       usage; exit 0 ;;
        *)               echo "Error: Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

[[ -n "$FORMULA" && -n "$BOTTLE_JSON" && -n "$VERSION" && -n "$SOURCE_SHA256" && -n "$ROOT_URL" ]] || { usage >&2; exit 2; }
VERSION="${VERSION#v}"
SOURCE_SHA256="$(printf '%s' "$SOURCE_SHA256" | tr '[:upper:]' '[:lower:]')"

[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Error: Invalid --version '$VERSION'." >&2; exit 2; }
[[ "$SOURCE_SHA256" =~ ^[0-9a-f]{64}$ ]] || { echo "Error: Invalid --source-sha256 (expected 64 lowercase hex chars)." >&2; exit 2; }
[[ "$ROOT_URL" =~ ^https://[A-Za-z0-9._~:/?\&=%+-]+$ ]] || { echo "Error: --root-url must be a valid https:// URL without quotes, #, backslashes, or whitespace (got '$ROOT_URL')." >&2; exit 2; }
[[ -f "$FORMULA" ]] || { echo "Error: Formula not found: $FORMULA" >&2; exit 1; }
[[ -f "$BOTTLE_JSON" ]] || { echo "Error: Bottle JSON not found: $BOTTLE_JSON" >&2; exit 1; }

if [[ -n "$ENV_FILE" ]]; then
    [[ -r "$ENV_FILE" ]] || { echo "Error: Pin file not readable: $ENV_FILE" >&2; exit 1; }
    # shellcheck disable=SC1090
    source "$ENV_FILE"
fi

python3 - "$FORMULA" "$BOTTLE_JSON" "$VERSION" "$SOURCE_SHA256" "$ROOT_URL" "$ENV_FILE" \
    "${GHOSTTY_COMMIT_SHA:-}" "${LIBGHOSTTY_VT_VERSION:-}" \
    "${ZIG_AARCH64_MACOS_URL:-}" "${ZIG_AARCH64_MACOS_SHA256:-}" \
    "${ZIG_X86_64_MACOS_URL:-}" "${ZIG_X86_64_MACOS_SHA256:-}" <<'PY'
import json, pathlib, re, sys

formula_path, json_path, version, src_sha, root_url, env_file = sys.argv[1:7]
pin_vals = sys.argv[7:13]

if not re.fullmatch(r"https://[A-Za-z0-9._~:/?&=%+-]+", root_url):
    raise SystemExit(f"Error: invalid --root-url '{root_url}'.")

data = json.loads(pathlib.Path(json_path).read_text(encoding="utf-8"))
if not isinstance(data, dict) or not data:
    raise SystemExit("Error: bottle JSON is empty or malformed.")

bottle_lines = ["  bottle do", f'    root_url "{root_url}"']
tag_count = 0
for entry in data.values():
    tags = entry.get("bottle", {}).get("tags", {})
    if not isinstance(tags, dict):
        continue
    for tag, info in sorted(tags.items()):
        if not re.fullmatch(r"[a-z0-9_]+", tag):
            raise SystemExit(f"Error: invalid bottle tag '{tag}'.")
        sha = str(info.get("sha256", "")).lower()
        if not re.fullmatch(r"[0-9a-f]{64}", sha):
            raise SystemExit(f"Error: invalid bottle sha256 for tag '{tag}': '{sha}'.")
        fname = str(info.get("filename", ""))
        if not fname or "--" in fname:
            raise SystemExit(f"Error: bottle filename must be single-dash (got '{fname}').")
        cellar = str(info.get("cellar", ":any"))
        if cellar == ":any" or cellar == ":any_skip_relocation":
            bottle_lines.append(f'    sha256 cellar: {cellar}, {tag}: "{sha}"')
        else:
            bottle_lines.append(f'    sha256 {tag}: "{sha}"')
        tag_count += 1

if tag_count == 0:
    raise SystemExit("Error: bottle JSON contains zero bottle tag entries.")
bottle_lines.append("  end")
bottle_block = "\n".join(bottle_lines)

text = pathlib.Path(formula_path).read_text(encoding="utf-8")

# Enforce pin parity whenever --env-file was supplied.
if env_file:
    labels = [
        ("GHOSTTY_COMMIT_SHA", f'revision: "{pin_vals[0]}"'),
        ("LIBGHOSTTY_VT_VERSION", f'-Dlib-version-string={pin_vals[1]}'),
        ("ZIG_AARCH64_MACOS_URL", f'url "{pin_vals[2]}"'),
        ("ZIG_AARCH64_MACOS_SHA256", f'sha256 "{pin_vals[3]}"'),
        ("ZIG_X86_64_MACOS_URL", f'url "{pin_vals[4]}"'),
        ("ZIG_X86_64_MACOS_SHA256", f'sha256 "{pin_vals[5]}"'),
    ]
    for label, needle in labels:
        if not pin_vals[labels.index((label, needle))] or needle not in text:
            raise SystemExit(f"Error: pin drift detected ({label}: {needle} missing in {formula_path}).")

source_url = f"https://github.com/AndrewK4758/ghostty-union/archive/refs/tags/v{version}.tar.gz"
text, n_url = re.subn(r'^  url "[^"]+"$', lambda _: f'  url "{source_url}"', text, count=1, flags=re.M)
text, n_sha = re.subn(r'^  sha256 "[^"]+"$', lambda _: f'  sha256 "{src_sha}"', text, count=1, flags=re.M)
text, n_ver = re.subn(r'^  version "[^"]+"$', lambda _: f'  version "{version}"', text, count=1, flags=re.M)
if n_url != 1 or n_sha != 1 or n_ver != 1:
    raise SystemExit(f"Error: could not update formula header fields (url={n_url}, sha256={n_sha}, version={n_ver}).")

bottle_re = re.compile(r'^  bottle do\n.*?^  end$', flags=re.M | re.S)
if bottle_re.search(text):
    text = bottle_re.sub(lambda _: bottle_block, text, count=1)
else:
    anchor = '  license "MIT"'
    if anchor not in text:
        raise SystemExit("Error: could not locate license anchor to insert bottle block.")
    text = text.replace(anchor, anchor + "\n\n" + bottle_block, 1)

pathlib.Path(formula_path).write_text(text, encoding="utf-8")
PY

if command -v ruby >/dev/null 2>&1; then
    ruby -c "$FORMULA"
else
    echo "[homebrew] Note: ruby not installed locally; skipping ruby -c syntax check."
fi

echo "[homebrew] Updated $FORMULA for v${VERSION} (${BOTTLE_JSON})"
