#!/usr/bin/env bash
set -euo pipefail

# Ghostty Union cross-platform auto-updater for Linux (Native & WSL2) and macOS.
# Compares the installed `ghostty-union --version` against the latest GitHub Release tag,
# prompts to update, and pulls/builds/installs via scripts/install.sh --skip-deps.

DEFAULT_REPO="https://github.com/AndrewK4758/ghostty-union.git"
CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/ghostty-union-installer"
META_FILE="${XDG_CONFIG_HOME:-$HOME/.config}/ghostty-union/install-meta.env"

CLI_PREFIX=""
CLI_REPO=""
EXPLICIT_REF=""
CHECK_ONLY=0
FORCE_UPDATE=0
RUN_TESTS=0
SKIP_TESTS=0
ASSUME_YES=0
DRY_RUN=0
RELAUNCH=0

usage() {
    cat <<EOF
Usage: $(basename "${0:-ghostty-union-update}") [OPTIONS]

Checks the installed Ghostty Union version against the latest GitHub Release,
prompts to confirm, and pulls/rebuilds/reinstalls the update cleanly.

Options:
  --prefix <dir>     Install prefix override (auto-detected from install metadata or PATH)
  --repo <url>       Git repository URL override (default: $DEFAULT_REPO)
  --ref <tag>        Target release tag or branch to install instead of releases/latest
  --check-only       Check for a newer release and exit (0 = up-to-date, 10 = update available)
  --force            Reinstall even if installed version matches latest release
  --run-tests        Pass --run-tests to install.sh (tests are skipped by default)
  --skip-tests       Pass --skip-tests to install.sh (default; kept for compatibility)
  -y, --yes          Update without interactive confirmation prompt
  --dry-run          Print update actions without modifying files
  --relaunch         Launch ghostty-union in the background after updating
  -h, --help         Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix)
            [[ $# -ge 2 ]] || { echo "Error: --prefix requires a directory argument" >&2; exit 2; }
            CLI_PREFIX="$2"
            shift 2
            ;;
        --repo)
            [[ $# -ge 2 ]] || { echo "Error: --repo requires a URL argument" >&2; exit 2; }
            CLI_REPO="$2"
            shift 2
            ;;
        --ref)
            [[ $# -ge 2 ]] || { echo "Error: --ref requires a ref argument" >&2; exit 2; }
            EXPLICIT_REF="$2"
            shift 2
            ;;
        --check-only)
            CHECK_ONLY=1
            shift
            ;;
        --force)
            FORCE_UPDATE=1
            shift
            ;;
        --run-tests)
            RUN_TESTS=1
            SKIP_TESTS=0
            shift
            ;;
        --skip-tests)
            RUN_TESTS=0
            SKIP_TESTS=1
            shift
            ;;
        -y|--yes)
            ASSUME_YES=1
            shift
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        --relaunch)
            RELAUNCH=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Error: Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

log_info() { printf '[ghostty-union] %s\n' "$*"; }
log_warn() { printf '[ghostty-union] WARNING: %s\n' "$*" >&2; }
log_err()  { printf '[ghostty-union] ERROR: %s\n' "$*" >&2; }

INSTALL_PREFIX=""
REPO_URL=""
QT_PREFIX=""
GHOSTTY_VT_PREFIX=""
SYSTEM_INSTALL=0

if [[ -f "$META_FILE" && ! -L "$META_FILE" && -r "$META_FILE" && -O "$META_FILE" ]]; then
    # shellcheck disable=SC1090
    source "$META_FILE"
fi

if [[ -n "$CLI_PREFIX" ]]; then
    PREFIX="$CLI_PREFIX"
elif [[ -n "${INSTALL_PREFIX:-}" ]]; then
    PREFIX="$INSTALL_PREFIX"
else
    PREFIX=""
    SCRIPT_SOURCE="${BASH_SOURCE[0]:-}"
    if [[ -n "$SCRIPT_SOURCE" && -f "$SCRIPT_SOURCE" ]]; then
        SCRIPT_DIR="$(cd "$(dirname "$SCRIPT_SOURCE")" 2>/dev/null && pwd -P || true)"
        if [[ -n "$SCRIPT_DIR" && "$(basename "$SCRIPT_DIR")" == "bin" && -x "$SCRIPT_DIR/ghostty-union" ]]; then
            PREFIX="$(dirname "$SCRIPT_DIR")"
        fi
    fi
    if [[ -z "$PREFIX" ]] && command -v ghostty-union >/dev/null 2>&1; then
        FOUND_BIN="$(command -v ghostty-union)"
        FOUND_DIR="$(cd "$(dirname "$FOUND_BIN")" 2>/dev/null && pwd -P || true)"
        if [[ -n "$FOUND_DIR" && "$(basename "$FOUND_DIR")" == "bin" ]]; then
            PREFIX="$(dirname "$FOUND_DIR")"
        fi
    fi
    if [[ -z "$PREFIX" ]]; then
        PREFIX="$HOME/.local"
    fi
fi

if [[ -n "$CLI_REPO" ]]; then
    REPO_URL="$CLI_REPO"
elif [[ -z "${REPO_URL:-}" ]]; then
    REPO_URL="$DEFAULT_REPO"
fi

is_safe_release_tag() {
    local tag="$1"
    [[ -n "$tag" && "$tag" != -* && "$tag" != *".."* ]] || return 1
    [[ "$tag" =~ ^v?[0-9]+\.[0-9]+\.[0-9]+([.-][0-9A-Za-z._-]+)?$ ]]
}

is_safe_git_ref() {
    local ref="$1"
    [[ -n "$ref" && "$ref" != -* && "$ref" != *".."* ]] || return 1
    [[ "$ref" =~ ^[A-Za-z0-9._/-]+$ ]]
}

normalize_semver() {
    local raw="$1"
    raw="${raw#v}"
    raw="${raw#V}"
    raw="${raw%%+*}"
    printf '%s' "$raw"
}

version_gt() {
    local cand inst
    cand="$(normalize_semver "$1")"
    inst="$(normalize_semver "$2")"
    awk -v a="$cand" -v b="$inst" 'BEGIN {
        split(a, pa_pre, "-");
        split(b, pb_pre, "-");
        split(pa_pre[1], pa, ".");
        split(pb_pre[1], pb, ".");
        for (i = 1; i <= 3; i++) {
            va = (pa[i] == "" ? 0 : pa[i] + 0);
            vb = (pb[i] == "" ? 0 : pb[i] + 0);
            if (va > vb) exit 0;
            if (va < vb) exit 1;
        }
        a_has_pre = (index(a, "-") > 0);
        b_has_pre = (index(b, "-") > 0);
        if (!a_has_pre && b_has_pre) exit 0;
        if (a_has_pre && !b_has_pre) exit 1;
        if (a_has_pre && b_has_pre) {
            pre_a = substr(a, index(a, "-") + 1);
            pre_b = substr(b, index(b, "-") + 1);
            if (pre_a > pre_b) exit 0;
        }
        exit 1;
    }'
}

detect_installed_version() {
    local bin_path="$PREFIX/bin/ghostty-union"
    if [[ ! -x "$bin_path" ]]; then
        printf '0.0.0'
        return 0
    fi
    local raw=""
    raw="$("$bin_path" --version 2>/dev/null || true)"
    local parsed=""
    parsed="$(printf '%s\n' "$raw" | grep -Eo '[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?' | head -n 1 || true)"
    if [[ -n "$parsed" ]]; then
        printf '%s' "$parsed"
    else
        printf '0.0.0'
    fi
}

fetch_latest_release_json() {
    local api_url="$1"
    if command -v curl >/dev/null 2>&1; then
        local -a curl_args=(
            -fsSL
            --connect-timeout 10
            --max-time 20
            -H "Accept: application/vnd.github+json"
            -H "User-Agent: ghostty-union-updater"
        )
        if [[ -n "${GITHUB_TOKEN:-}" ]]; then
            curl_args+=(-H "Authorization: Bearer $GITHUB_TOKEN")
        fi
        curl "${curl_args[@]}" "$api_url"
        return $?
    fi
    if command -v python3 >/dev/null 2>&1; then
        python3 - "$api_url" <<'PY'
import os, sys, urllib.request
req = urllib.request.Request(
    sys.argv[1],
    headers={
        "Accept": "application/vnd.github+json",
        "User-Agent": "ghostty-union-updater",
    },
)
tok = os.environ.get("GITHUB_TOKEN", "").strip()
if tok:
    req.add_header("Authorization", f"Bearer {tok}")
with urllib.request.urlopen(req, timeout=20) as resp:
    sys.stdout.write(resp.read().decode("utf-8"))
PY
        return $?
    fi
    log_err "Neither curl nor python3 is available to query $api_url"
    return 1
}

parse_latest_release_tag() {
    local json_payload="$1"
    if command -v python3 >/dev/null 2>&1; then
        python3 -c '
import json, sys
data = json.loads(sys.stdin.read())
if data.get("draft") or data.get("prerelease"):
    sys.exit(1)
tag = str(data.get("tag_name", "")).strip()
if not tag:
    sys.exit(1)
print(tag)
' <<< "$json_payload"
        return $?
    fi
    if printf '%s' "$json_payload" | grep -Eq '"(draft|prerelease)"[[:space:]]*:[[:space:]]*true'; then
        return 1
    fi
    printf '%s' "$json_payload" | sed -nE 's/.*"tag_name"[[:space:]]*:[[:space:]]*"([^"]+)".*/\1/p' | head -n 1
}

INSTALLED_VER="$(detect_installed_version)"

if [[ -n "$EXPLICIT_REF" ]]; then
    if ! is_safe_git_ref "$EXPLICIT_REF"; then
        log_err "Invalid --ref value: $EXPLICIT_REF"
        exit 2
    fi
    TARGET_TAG="$EXPLICIT_REF"
    USED_EXPLICIT_REF=1
else
    USED_EXPLICIT_REF=0
    REPO_SLUG="$(printf '%s' "$REPO_URL" | sed -E 's#^(https?://[^/]+/|ssh://[^/]+/|git@[^:]+:)##; s#\.git$##; s#/+$##')"
    if [[ -n "${GHOSTTY_UNION_UPDATE_API_URL:-}" ]]; then
        API_URL="$GHOSTTY_UNION_UPDATE_API_URL"
    elif [[ "$REPO_SLUG" =~ ^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$ ]]; then
        API_URL="https://api.github.com/repos/$REPO_SLUG/releases/latest"
    else
        API_URL="https://api.github.com/repos/AndrewK4758/ghostty-union/releases/latest"
    fi

    RELEASE_JSON="$(fetch_latest_release_json "$API_URL")" || {
        log_err "Failed to query latest release metadata from $API_URL"
        exit 1
    }
    TARGET_TAG="$(parse_latest_release_tag "$RELEASE_JSON")" || {
        log_err "No stable release tag found in response from $API_URL"
        exit 1
    }
    if ! is_safe_release_tag "$TARGET_TAG"; then
        log_err "Rejected unsafe release tag from API: $TARGET_TAG"
        exit 1
    fi
fi

if [[ "$USED_EXPLICIT_REF" -eq 0 && "$FORCE_UPDATE" -eq 0 ]]; then
    if ! version_gt "$TARGET_TAG" "$INSTALLED_VER"; then
        log_info "Already up to date (installed: $INSTALLED_VER, latest: $TARGET_TAG)."
        exit 0
    fi
fi

if [[ "$CHECK_ONLY" -eq 1 ]]; then
    log_info "Update available: $INSTALLED_VER -> $TARGET_TAG"
    exit 10
fi

if [[ "$ASSUME_YES" -eq 0 ]]; then
    printf '[ghostty-union] New Ghostty Union release %s is available (installed: %s). Update now? [y/N] ' \
        "$TARGET_TAG" "$INSTALLED_VER"
    ANSWER=""
    if [[ -t 0 ]]; then
        IFS= read -r ANSWER || true
    elif [[ -r /dev/tty ]]; then
        IFS= read -r ANSWER < /dev/tty || true
    else
        echo ""
        log_err "No interactive terminal for confirmation. Re-run with --yes to update non-interactively."
        exit 1
    fi
    case "$ANSWER" in
        y|Y|yes|YES) ;;
        *)
            log_info "Update cancelled."
            exit 0
            ;;
    esac
fi

SRC_DIR="$CACHE_DIR/ghostty-union"
INSTALL_ARGS=(--skip-deps --yes --prefix "$PREFIX" --repo "$REPO_URL")
if [[ "$PREFIX" == "/usr/local" ]]; then
    INSTALL_ARGS+=(--system)
fi
if [[ -n "${QT_PREFIX:-}" ]]; then
    INSTALL_ARGS+=(--qt-prefix "$QT_PREFIX")
fi
if [[ -n "${GHOSTTY_VT_PREFIX:-}" ]]; then
    INSTALL_ARGS+=(--ghostty-vt-prefix "$GHOSTTY_VT_PREFIX")
fi
if [[ "$RUN_TESTS" -eq 1 && "$SKIP_TESTS" -eq 0 ]]; then
    INSTALL_ARGS+=(--run-tests)
elif [[ "$SKIP_TESTS" -eq 1 ]]; then
    INSTALL_ARGS+=(--skip-tests)
fi

if [[ "$DRY_RUN" -eq 1 ]]; then
    log_info "[dry-run] Target release: $TARGET_TAG (installed: $INSTALLED_VER, prefix: $PREFIX)"
    if [[ -d "$SRC_DIR/.git" ]]; then
        echo "[dry-run] git -C $SRC_DIR fetch --depth 1 origin refs/tags/$TARGET_TAG || git -C $SRC_DIR fetch --depth 1 origin $TARGET_TAG"
        echo "[dry-run] git -C $SRC_DIR checkout -f FETCH_HEAD"
    else
        echo "[dry-run] mkdir -p $CACHE_DIR"
        echo "[dry-run] git clone --depth 1 --branch $TARGET_TAG $REPO_URL $SRC_DIR"
    fi
    printf '[dry-run] %q' "$SRC_DIR/scripts/install.sh"
    printf ' %q' "${INSTALL_ARGS[@]}"
    printf '\n'
    exit 0
fi

if [[ -d "$SRC_DIR/.git" ]]; then
    log_info "Fetching Ghostty Union $TARGET_TAG in $SRC_DIR..."
    if ! git -C "$SRC_DIR" fetch --depth 1 origin "refs/tags/$TARGET_TAG" 2>/dev/null; then
        git -C "$SRC_DIR" fetch --depth 1 origin "$TARGET_TAG"
    fi
    git -C "$SRC_DIR" checkout -f FETCH_HEAD
else
    log_info "Cloning Ghostty Union ($TARGET_TAG) into $SRC_DIR..."
    mkdir -p "$CACHE_DIR"
    git clone --depth 1 --branch "$TARGET_TAG" "$REPO_URL" "$SRC_DIR"
fi

log_info "Running installer for $TARGET_TAG..."
bash "$SRC_DIR/scripts/install.sh" "${INSTALL_ARGS[@]}"

NEW_VER="$(detect_installed_version)"
log_info "Update complete (installed: $NEW_VER at $PREFIX/bin/ghostty-union)."

if [[ "$RELAUNCH" -eq 1 && -x "$PREFIX/bin/ghostty-union" ]]; then
    log_info "Relaunching Ghostty Union..."
    nohup "$PREFIX/bin/ghostty-union" >/dev/null 2>&1 &
fi
