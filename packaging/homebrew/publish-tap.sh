#!/usr/bin/env bash
set -euo pipefail

# Update and push Formula/ghostty-union.rb in AndrewK4758/homebrew-tap using a
# scoped HOMEBREW_TAP_DEPLOY_TOKEN without embedding credentials in git remotes.

SOURCE_DIR=""
TAP_DIR=""
BOTTLES_DIR=""
VERSION=""

usage() {
    echo "Usage: $(basename "$0") --source-dir <dir> --tap-dir <dir> --bottles-dir <dir> --version <X.Y.Z>"
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --source-dir)  [[ $# -ge 2 ]] || { usage >&2; exit 2; }; SOURCE_DIR="$2"; shift 2 ;;
        --tap-dir)     [[ $# -ge 2 ]] || { usage >&2; exit 2; }; TAP_DIR="$2"; shift 2 ;;
        --bottles-dir) [[ $# -ge 2 ]] || { usage >&2; exit 2; }; BOTTLES_DIR="$2"; shift 2 ;;
        --version)     [[ $# -ge 2 ]] || { usage >&2; exit 2; }; VERSION="$2"; shift 2 ;;
        -h|--help)     usage; exit 0 ;;
        *)             echo "Error: Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

[[ -n "$SOURCE_DIR" && -n "$TAP_DIR" && -n "$BOTTLES_DIR" && -n "$VERSION" ]] || { usage >&2; exit 2; }
VERSION="${VERSION#v}"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Error: Invalid --version '$VERSION'." >&2; exit 2; }

if [[ -z "${HOMEBREW_TAP_DEPLOY_TOKEN:-}" ]]; then
    echo "seam_type=DELTA_AUDIT_GAP release.publish.downstream_gate homebrew_tap=failed reason=missing_token" >&2
    exit 1
fi

shopt -s nullglob
jsons=("$BOTTLES_DIR"/*.bottle.json)
shopt -u nullglob
[[ ${#jsons[@]} -eq 1 ]] || { echo "seam_type=DELTA_AUDIT_GAP release.publish.downstream_gate homebrew_tap=failed reason=missing_bottle_json" >&2; exit 1; }

TAR_URL="https://github.com/AndrewK4758/ghostty-union/archive/refs/tags/v${VERSION}.tar.gz"
if command -v sha256sum >/dev/null 2>&1; then
    SRC_SHA="$(env -u HOMEBREW_TAP_DEPLOY_TOKEN curl --proto '=https' --tlsv1.2 -fsSL "$TAR_URL" | sha256sum | awk '{print $1}')"
else
    SRC_SHA="$(env -u HOMEBREW_TAP_DEPLOY_TOKEN curl --proto '=https' --tlsv1.2 -fsSL "$TAR_URL" | shasum -a 256 | awk '{print $1}')"
fi

mkdir -p "$TAP_DIR/Formula"
cp -f "$SOURCE_DIR/packaging/homebrew/ghostty-union.rb" "$TAP_DIR/Formula/ghostty-union.rb"
env -u HOMEBREW_TAP_DEPLOY_TOKEN bash "$SOURCE_DIR/packaging/homebrew/update-tap-formula.sh" \
    --formula "$TAP_DIR/Formula/ghostty-union.rb" \
    --bottle-json "${jsons[0]}" \
    --version "$VERSION" \
    --source-sha256 "$SRC_SHA" \
    --root-url "https://github.com/AndrewK4758/ghostty-union/releases/download/v${VERSION}" \
    --env-file "$SOURCE_DIR/packaging/libghostty-vt.env"

(
    cd "$TAP_DIR"
    git config user.name "github-actions[bot]"
    git config user.email "41898282+github-actions[bot]@users.noreply.github.com"
    git add Formula/ghostty-union.rb
    if git diff --cached --quiet; then
        echo "seam_type=DELTA_AUDIT_GAP release.publish.downstream_gate homebrew_tap=published reason=no_changes"
        exit 0
    fi
    git commit -m "ghostty-union ${VERSION}"
    ORIGIN_URL="$(git remote get-url origin)"
    [[ "$ORIGIN_URL" =~ ^https://github\.com/AndrewK4758/homebrew-tap(\.git)?/?$ ]] \
        || { echo "Error: Unexpected tap remote URL: $ORIGIN_URL" >&2; exit 1; }
    AUTH_B64="$(printf 'x-access-token:%s' "$HOMEBREW_TAP_DEPLOY_TOKEN" | base64 | tr -d '\n')"
    GIT_CONFIG_COUNT=1 \
        GIT_CONFIG_KEY_0="http.${ORIGIN_URL}.extraheader" \
        GIT_CONFIG_VALUE_0="AUTHORIZATION: basic ${AUTH_B64}" \
        git push origin HEAD
    echo "seam_type=DELTA_AUDIT_GAP release.publish.downstream_gate homebrew_tap=published"
)
