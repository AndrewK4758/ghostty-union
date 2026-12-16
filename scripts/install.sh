#!/usr/bin/env bash
set -euo pipefail

# Ghostty Union cross-platform automated installer for Linux (Native & WSL2) and macOS.
# Supports both local checkout execution (`./scripts/install.sh`) and standalone curl|bash execution.

DEFAULT_REPO="https://github.com/AndrewK4758/ghostty-union.git"
DEFAULT_REF="main"
DEFAULT_PREFIX="$HOME/.local"
DEFAULT_QT_VERSION="6.8.3"
CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/ghostty-union-installer"

PREFIX="$DEFAULT_PREFIX"
SYSTEM_INSTALL=0
REPO_URL="$DEFAULT_REPO"
REF="$DEFAULT_REF"
QT_VERSION="$DEFAULT_QT_VERSION"
QT_PREFIX_ARG=""
GHOSTTY_VT_PREFIX_ARG=""
SKIP_DEPS=0
RUN_TESTS=0
DRY_RUN=0
ASSUME_YES=0

usage() {
    cat <<EOF
Usage: $(basename "${0:-install.sh}") [OPTIONS]

Checks, downloads, and installs all dependencies (CMake, C++20 compiler, Qt 6.8+,
optional Qt6 KSysGuard on Linux, Zig, libghostty-vt), then builds, tests, and
installs Ghostty Union.

On Debian/Ubuntu releases whose apt repos ship Qt older than 6.8 (e.g., Ubuntu
24.04 LTS or Debian 12), automatically installs Qt 6.8+ via aqtinstall into
<prefix>/share/ghostty-union/qt and builds with the native Linux /proc telemetry
backend.

Options:
  --prefix <dir>             Install prefix (default: \$HOME/.local)
  --system                   Install system-wide to /usr/local (uses sudo if needed)
  --repo <url>               Git repo URL when run standalone (default: $DEFAULT_REPO)
  --ref <branch-or-tag>      Git branch/tag to install when run standalone (default: $DEFAULT_REF)
  --qt-version <ver>         Qt 6.8+ version to install via aqtinstall if system Qt < 6.8 (default: $DEFAULT_QT_VERSION)
  --qt-prefix <dir>          Explicit Qt 6.8+ installation prefix
  --ghostty-vt-prefix <dir>  Explicit existing libghostty-vt prefix
  --skip-deps                Skip OS package manager dependency installation
  --run-tests                Run ctest suite before installing (skipped by default)
  --skip-tests               Skip ctest suite before installing (default; kept for compatibility)
  --dry-run                  Print actions without modifying the system
  -y, --yes                  Non-interactive mode for package managers (auto-enabled when stdin is not a TTY)
  -h, --help                 Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix)
            [[ $# -ge 2 ]] || { echo "Error: --prefix requires a directory argument" >&2; exit 2; }
            PREFIX="$2"
            shift 2
            ;;
        --system)
            PREFIX="/usr/local"
            SYSTEM_INSTALL=1
            shift
            ;;
        --repo)
            [[ $# -ge 2 ]] || { echo "Error: --repo requires a URL argument" >&2; exit 2; }
            REPO_URL="$2"
            shift 2
            ;;
        --ref)
            [[ $# -ge 2 ]] || { echo "Error: --ref requires a ref argument" >&2; exit 2; }
            REF="$2"
            shift 2
            ;;
        --qt-version)
            [[ $# -ge 2 ]] || { echo "Error: --qt-version requires a version argument" >&2; exit 2; }
            QT_VERSION="$2"
            shift 2
            ;;
        --qt-prefix)
            [[ $# -ge 2 ]] || { echo "Error: --qt-prefix requires a directory argument" >&2; exit 2; }
            QT_PREFIX_ARG="$2"
            shift 2
            ;;
        --ghostty-vt-prefix)
            [[ $# -ge 2 ]] || { echo "Error: --ghostty-vt-prefix requires a directory argument" >&2; exit 2; }
            GHOSTTY_VT_PREFIX_ARG="$2"
            shift 2
            ;;
        --skip-deps)
            SKIP_DEPS=1
            shift
            ;;
        --run-tests)
            RUN_TESTS=1
            shift
            ;;
        --skip-tests)
            RUN_TESTS=0
            shift
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        -y|--yes)
            ASSUME_YES=1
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

# When piped via `curl ... | bash`, stdin is not a TTY; enable non-interactive
# package manager mode automatically so apt/pacman/dnf/zypper do not abort on EOF.
if [[ "$ASSUME_YES" -eq 0 && ! -t 0 ]]; then
    ASSUME_YES=1
    log_info "Non-interactive stdin detected; enabling non-interactive package manager mode (--yes)."
fi

run_cmd() {
    if [[ "$DRY_RUN" -eq 1 ]]; then
        printf '[dry-run]'
        printf ' %q' "$@"
        printf '\n'
        return 0
    fi
    "$@"
}

run_priv() {
    if [[ "$DRY_RUN" -eq 1 ]]; then
        if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
            printf '[dry-run]'
        else
            printf '[dry-run] sudo'
        fi
        printf ' %q' "$@"
        printf '\n'
        return 0
    fi
    if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        log_err "Elevated privileges required to run: $*"
        exit 1
    fi
}

dir_needs_priv() {
    local target="$1"
    local probe="$target"
    while [[ ! -e "$probe" && "$probe" != "/" ]]; do
        probe="$(dirname "$probe")"
    done
    [[ ! -w "$probe" ]]
}

version_ge() {
    awk -v a="$1" -v b="$2" 'BEGIN {
        split(a, pa, /[^0-9]+/);
        split(b, pb, /[^0-9]+/);
        for (i = 1; i <= 3; i++) {
            va = (pa[i] == "" ? 0 : pa[i] + 0);
            vb = (pb[i] == "" ? 0 : pb[i] + 0);
            if (va > vb) exit 0;
            if (va < vb) exit 1;
        }
        exit 0;
    }'
}

version_same_minor_ge() {
    awk -v a="$1" -v b="$2" 'BEGIN {
        split(a, pa, /[^0-9]+/);
        split(b, pb, /[^0-9]+/);
        a1 = (pa[1] == "" ? 0 : pa[1] + 0);
        a2 = (pa[2] == "" ? 0 : pa[2] + 0);
        a3 = (pa[3] == "" ? 0 : pa[3] + 0);
        b1 = (pb[1] == "" ? 0 : pb[1] + 0);
        b2 = (pb[2] == "" ? 0 : pb[2] + 0);
        b3 = (pb[3] == "" ? 0 : pb[3] + 0);
        if (a1 == b1 && a2 == b2 && a3 >= b3) exit 0;
        exit 1;
    }'
}

# Detect platform and CPU architecture
OS_KERNEL="$(uname -s)"
MACHINE_ARCH="$(uname -m)"
IS_WSL=0
DISTRO_FAMILY=""

case "$MACHINE_ARCH" in
    x86_64|amd64)
        ZIG_ARCH="x86_64"
        ;;
    aarch64|arm64)
        ZIG_ARCH="aarch64"
        ;;
    *)
        log_err "Unsupported CPU architecture: $MACHINE_ARCH (expected x86_64 or arm64/aarch64)"
        exit 1
        ;;
esac

case "$OS_KERNEL" in
    Linux)
        ZIG_OS="linux"
        if [[ -r /proc/version ]] && grep -qi microsoft /proc/version; then
            IS_WSL=1
        fi
        OS_ID=""
        OS_ID_LIKE=""
        if [[ -r /etc/os-release ]]; then
            # shellcheck disable=SC1091
            source /etc/os-release
            OS_ID="${ID:-}"
            OS_ID_LIKE="${ID_LIKE:-}"
        fi
        case " $OS_ID $OS_ID_LIKE " in
            *" arch "*|*" endeavouros "*|*" manjaro "*|*" cachyos "*|*" garuda "*)
                DISTRO_FAMILY="arch"
                ;;
            *" fedora "*)
                DISTRO_FAMILY="fedora"
                ;;
            *" debian "*|*" ubuntu "*|*" linuxmint "*|*" pop "*)
                DISTRO_FAMILY="debian"
                ;;
            *" suse "*|*" opensuse "*)
                DISTRO_FAMILY="opensuse"
                ;;
            *)
                if command -v pacman >/dev/null 2>&1; then
                    DISTRO_FAMILY="arch"
                elif command -v dnf >/dev/null 2>&1; then
                    DISTRO_FAMILY="fedora"
                elif command -v apt-get >/dev/null 2>&1; then
                    DISTRO_FAMILY="debian"
                elif command -v zypper >/dev/null 2>&1; then
                    DISTRO_FAMILY="opensuse"
                else
                    log_err "Unsupported Linux distribution (ID='${OS_ID:-unknown}'). See README.md for manual build steps."
                    exit 1
                fi
                ;;
        esac
        log_info "Detected Linux (${OS_ID:-$DISTRO_FAMILY}, arch=$ZIG_ARCH$([[ $IS_WSL -eq 1 ]] && echo ', WSL2'))"
        ;;
    Darwin)
        ZIG_OS="macos"
        DISTRO_FAMILY="macos"
        log_info "Detected macOS (arch=$ZIG_ARCH)"
        ;;
    *)
        log_err "Unsupported OS: $OS_KERNEL. On Windows, run scripts/install.ps1 in PowerShell."
        exit 1
        ;;
esac

# Detect whether running inside a local ghostty-union checkout or standalone via curl|bash
SCRIPT_PATH="${BASH_SOURCE[0]:-}"
LOCAL_REPO_DIR=""
if [[ -n "$SCRIPT_PATH" && -f "$SCRIPT_PATH" ]]; then
    CANDIDATE_DIR="$(cd "$(dirname "$SCRIPT_PATH")/.." 2>/dev/null && pwd || true)"
    if [[ -n "$CANDIDATE_DIR" && -f "$CANDIDATE_DIR/CMakeLists.txt" && -f "$CANDIDATE_DIR/src/StatsBarWidget.cpp" ]]; then
        LOCAL_REPO_DIR="$CANDIDATE_DIR"
    fi
fi

# Step 1: Install OS dependencies
install_arch_deps() {
    local -a req_pkgs=(cmake base-devel git curl tar xz qt6-base libksysguard ksystemstats)
    if pacman -Si libghostty-vt >/dev/null 2>&1; then
        req_pkgs+=(libghostty-vt)
    fi

    local -a missing=()
    local pkg
    for pkg in "${req_pkgs[@]}"; do
        if ! pacman -Qi "$pkg" >/dev/null 2>&1 && ! pacman -Qqg "$pkg" >/dev/null 2>&1; then
            missing+=("$pkg")
        fi
    done

    if [[ ${#missing[@]} -gt 0 ]]; then
        log_info "Installing missing Arch packages: ${missing[*]}"
        local -a flags=(--needed)
        if [[ "$ASSUME_YES" -eq 1 ]]; then
            flags+=(--noconfirm)
        fi
        run_priv pacman -S "${flags[@]}" "${missing[@]}"
    else
        log_info "All required Arch packages are already installed."
    fi

    local -a opt_pkgs=(ttf-firacode-nerd ghostty-terminfo ghostty-shell-integration)
    local -a opt_missing=()
    for pkg in "${opt_pkgs[@]}"; do
        if pacman -Si "$pkg" >/dev/null 2>&1 && ! pacman -Qi "$pkg" >/dev/null 2>&1; then
            opt_missing+=("$pkg")
        fi
    done
    if [[ ${#opt_missing[@]} -gt 0 ]]; then
        log_info "Installing optional Arch packages (font/terminfo): ${opt_missing[*]}"
        local -a flags=(--needed)
        if [[ "$ASSUME_YES" -eq 1 ]]; then
            flags+=(--noconfirm)
        fi
        run_priv pacman -S "${flags[@]}" "${opt_missing[@]}" || log_warn "Optional package install skipped."
    fi
}

install_fedora_deps() {
    local -a req_pkgs=(
        cmake gcc-c++ make git curl tar xz pkgconf-pkg-config
        qt6-qtbase-devel libksysguard-devel lm_sensors-devel ksystemstats
    )
    local -a missing=()
    local pkg
    for pkg in "${req_pkgs[@]}"; do
        if ! rpm -q "$pkg" >/dev/null 2>&1; then
            missing+=("$pkg")
        fi
    done

    if [[ ${#missing[@]} -gt 0 ]]; then
        log_info "Installing missing Fedora packages: ${missing[*]}"
        local -a flags=()
        if [[ "$ASSUME_YES" -eq 1 ]]; then
            flags+=(-y)
        fi
        run_priv dnf install "${flags[@]}" "${missing[@]}"
    else
        log_info "All required Fedora packages are already installed."
    fi
}

apt_pkg_candidate_version() {
    local cand
    cand="$(apt-cache policy "$1" 2>/dev/null | awk '/^[[:space:]]*Candidate:/ {print $2; exit}')"
    [[ -n "$cand" && "$cand" != "(none)" ]] || return 1
    cand="${cand#*:}"
    printf '%s\n' "$cand" | sed -nE 's/^([0-9]+(\.[0-9]+){1,2}).*/\1/p'
}

apt_pkg_available() {
    local cand
    cand="$(apt-cache policy "$1" 2>/dev/null | awk '/^[[:space:]]*Candidate:/ {print $2; exit}')"
    [[ -n "$cand" && "$cand" != "(none)" ]]
}

install_debian_deps() {
    # Refresh apt metadata first so apt-cache policy reflects accurate package versions
    # on fresh Debian/Ubuntu installs and containers.
    run_priv apt-get update

    local -a req_pkgs=(
        cmake build-essential git curl tar xz-utils pkg-config
        libgl-dev libxkbcommon-dev libdbus-1-dev
    )

    local qt_cand=""
    qt_cand="$(apt_pkg_candidate_version qt6-base-dev || true)"

    if [[ -z "$QT_PREFIX_ARG" && -n "$qt_cand" ]] && version_ge "$qt_cand" "6.8.0"; then
        log_info "Debian/Ubuntu apt provides Qt $qt_cand (>= 6.8.0); using distro Qt6 packages."
        req_pkgs+=(qt6-base-dev)
        if apt_pkg_available qt6-wayland; then
            req_pkgs+=(qt6-wayland)
        fi

        local ksys_cand=""
        ksys_cand="$(apt_pkg_candidate_version libksysguard-dev || true)"
        if [[ -n "$ksys_cand" ]] && version_ge "$ksys_cand" "6.0.0"; then
            req_pkgs+=(libksysguard-dev libsensors-dev ksystemstats)
        else
            log_info "Qt6 libksysguard-dev 6.0+ not available in apt (candidate: ${ksys_cand:-none}); will build with native Linux /proc telemetry."
        fi
    else
        if [[ -z "$QT_PREFIX_ARG" ]]; then
            log_info "Distro qt6-base-dev (${qt_cand:-unavailable}) is below Qt 6.8; will install Qt $QT_VERSION via aqtinstall and build with native Linux /proc telemetry."
            req_pkgs+=(python3 python3-venv)
        fi
        local -a qt_runtime_pkgs=(
            libxkbcommon-x11-0 libxcb-cursor0 libxcb-icccm4 libxcb-image0
            libxcb-keysyms1 libxcb-randr0 libxcb-render-util0 libxcb-shape0
            libxcb-xfixes0 libxcb-xinerama0 libxcb-xkb1 libxcb-glx0
            libx11-xcb1 libegl1 libfontconfig1 libfreetype6
            libdbus-1-3 libwayland-client0 libwayland-cursor0 libwayland-egl1
        )
        if apt_pkg_available libglib2.0-0t64; then
            qt_runtime_pkgs+=(libglib2.0-0t64)
        elif apt_pkg_available libglib2.0-0; then
            qt_runtime_pkgs+=(libglib2.0-0)
        fi
        local rpkg
        for rpkg in "${qt_runtime_pkgs[@]}"; do
            if apt_pkg_available "$rpkg"; then
                req_pkgs+=("$rpkg")
            fi
        done
    fi

    local -a missing=()
    local pkg
    for pkg in "${req_pkgs[@]}"; do
        if ! dpkg-query -W -f='${Status}' "$pkg" 2>/dev/null | grep -q "install ok installed"; then
            missing+=("$pkg")
        fi
    done

    if [[ ${#missing[@]} -gt 0 ]]; then
        log_info "Installing missing Debian/Ubuntu packages: ${missing[*]}"
        if [[ "$ASSUME_YES" -eq 1 ]]; then
            run_priv env DEBIAN_FRONTEND=noninteractive apt-get install -y "${missing[@]}"
        else
            run_priv apt-get install "${missing[@]}"
        fi
    else
        log_info "All required Debian/Ubuntu packages are already installed."
    fi

    if [[ "$IS_WSL" -eq 1 ]] && ! command -v wslview >/dev/null 2>&1; then
        log_info "Tip (WSL2): install 'wslu' ('sudo apt install wslu') so Ctrl+Click URLs open in your Windows browser."
    fi
}

install_opensuse_deps() {
    local -a req_pkgs=(
        cmake gcc-c++ make git curl tar xz pkg-config
        qt6-base-devel libksysguard6-devel libsensors4-devel ksystemstats6
    )
    local -a missing=()
    local pkg
    for pkg in "${req_pkgs[@]}"; do
        if ! rpm -q "$pkg" >/dev/null 2>&1; then
            missing+=("$pkg")
        fi
    done

    if [[ ${#missing[@]} -gt 0 ]]; then
        log_info "Installing missing openSUSE packages: ${missing[*]}"
        local -a flags=()
        if [[ "$ASSUME_YES" -eq 1 ]]; then
            flags+=(--non-interactive)
        fi
        run_priv zypper "${flags[@]}" install "${missing[@]}"
    else
        log_info "All required openSUSE packages are already installed."
    fi
}

install_macos_deps() {
    if ! xcode-select -p >/dev/null 2>&1; then
        log_info "Xcode Command Line Tools not found; launching installer..."
        run_cmd xcode-select --install || true
        if [[ "$DRY_RUN" -eq 0 ]]; then
            log_err "Finish installing Xcode Command Line Tools, then re-run this script."
            exit 1
        fi
    fi

    if ! command -v brew >/dev/null 2>&1; then
        if [[ -x /opt/homebrew/bin/brew ]]; then
            eval "$(/opt/homebrew/bin/brew shellenv)"
        elif [[ -x /usr/local/bin/brew ]]; then
            eval "$(/usr/local/bin/brew shellenv)"
        else
            log_info "Homebrew not found; installing Homebrew..."
            if [[ "$DRY_RUN" -eq 1 ]]; then
                echo "[dry-run] install Homebrew via https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh"
            else
                NONINTERACTIVE=1 /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
                if [[ -x /opt/homebrew/bin/brew ]]; then
                    eval "$(/opt/homebrew/bin/brew shellenv)"
                elif [[ -x /usr/local/bin/brew ]]; then
                    eval "$(/usr/local/bin/brew shellenv)"
                fi
            fi
        fi
    fi

    if command -v brew >/dev/null 2>&1; then
        local -a req_formulas=(cmake qt@6 git curl xz)
        local -a missing=()
        local formula
        for formula in "${req_formulas[@]}"; do
            if ! brew list --formula "$formula" >/dev/null 2>&1; then
                missing+=("$formula")
            fi
        done
        if [[ ${#missing[@]} -gt 0 ]]; then
            log_info "Installing missing Homebrew packages: ${missing[*]}"
            run_cmd brew install "${missing[@]}"
        else
            log_info "All required Homebrew packages are already installed."
        fi

        if ! brew list --cask font-fira-code-nerd-font >/dev/null 2>&1; then
            log_info "Installing optional FiraCode Nerd Font cask..."
            run_cmd brew install --cask font-fira-code-nerd-font || log_warn "Optional font cask install skipped."
        fi
    fi
}

if [[ "$SKIP_DEPS" -eq 0 ]]; then
    case "$DISTRO_FAMILY" in
        arch)     install_arch_deps ;;
        fedora)   install_fedora_deps ;;
        debian)   install_debian_deps ;;
        opensuse) install_opensuse_deps ;;
        macos)    install_macos_deps ;;
    esac
else
    log_info "Skipping OS package installation (--skip-deps)."
fi

# Step 2: Verify CMake (>= 3.24) and Qt 6 (>= 6.8)
if command -v cmake >/dev/null 2>&1; then
    CMAKE_VER="$(cmake --version | awk 'NR==1{print $3}')"
    if ! version_ge "$CMAKE_VER" "3.24.0"; then
        log_err "CMake >= 3.24.0 is required (found $CMAKE_VER)."
        exit 1
    fi
    log_info "Found CMake $CMAKE_VER"
elif [[ "$DRY_RUN" -eq 1 ]]; then
    log_info "[dry-run] cmake would be verified (>= 3.24.0) after dependency install"
else
    log_err "cmake not found in PATH."
    exit 1
fi

QT_PREFIX="$QT_PREFIX_ARG"
if [[ -z "$QT_PREFIX" && "$DISTRO_FAMILY" == "macos" ]] && command -v brew >/dev/null 2>&1; then
    QT_PREFIX="$(brew --prefix qt@6 2>/dev/null || true)"
fi

detect_qt_version_in_prefix() {
    local p="$1"
    [[ -n "$p" && -r "$p/lib/cmake/Qt6/Qt6Config.cmake" ]] || return 1
    local ver=""
    local candidate
    for candidate in "$p/lib/cmake/Qt6/Qt6ConfigVersionImpl.cmake" "$p/lib/cmake/Qt6/Qt6ConfigVersion.cmake"; do
        if [[ -r "$candidate" ]]; then
            ver="$(sed -n 's/^set(PACKAGE_VERSION "\([^"]*\)")/\1/p' "$candidate" | head -n 1)"
            if [[ -n "$ver" ]]; then
                echo "$ver"
                return 0
            fi
        fi
    done
    for candidate in "$p/bin/qmake6" "$p/bin/qmake" "$p/bin/qtpaths6" "$p/bin/qtpaths"; do
        if [[ -x "$candidate" ]]; then
            if [[ "$candidate" == *qtpaths* ]]; then
                ver="$("$candidate" --qt-version 2>/dev/null || true)"
            else
                ver="$("$candidate" -query QT_VERSION 2>/dev/null || true)"
            fi
            if [[ -n "$ver" ]]; then
                echo "$ver"
                return 0
            fi
        fi
    done
    return 1
}

detect_system_qt_version() {
    local ver=""
    local candidate
    for candidate in \
        /usr/lib/cmake/Qt6/Qt6ConfigVersionImpl.cmake \
        /usr/lib/cmake/Qt6/Qt6ConfigVersion.cmake \
        /usr/lib64/cmake/Qt6/Qt6ConfigVersionImpl.cmake \
        /usr/lib64/cmake/Qt6/Qt6ConfigVersion.cmake \
        /usr/lib/x86_64-linux-gnu/cmake/Qt6/Qt6ConfigVersionImpl.cmake \
        /usr/lib/x86_64-linux-gnu/cmake/Qt6/Qt6ConfigVersion.cmake \
        /usr/lib/aarch64-linux-gnu/cmake/Qt6/Qt6ConfigVersionImpl.cmake \
        /usr/lib/aarch64-linux-gnu/cmake/Qt6/Qt6ConfigVersion.cmake; do
        local cfg_dir
        cfg_dir="$(dirname "$candidate")"
        if [[ -r "$candidate" && -r "$cfg_dir/Qt6Config.cmake" ]]; then
            ver="$(sed -n 's/^set(PACKAGE_VERSION "\([^"]*\)")/\1/p' "$candidate" | head -n 1)"
            if [[ -n "$ver" ]]; then
                echo "$ver"
                return 0
            fi
        fi
    done

    if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists Qt6Core 2>/dev/null; then
        ver="$(pkg-config --modversion Qt6Core 2>/dev/null || true)"
        if [[ -n "$ver" ]]; then
            echo "$ver"
            return 0
        fi
    fi

    for candidate in qmake6 qtpaths6 qmake-qt6; do
        if command -v "$candidate" >/dev/null 2>&1; then
            if [[ "$candidate" == qtpaths6 ]]; then
                ver="$("$candidate" --qt-version 2>/dev/null || true)"
            else
                ver="$("$candidate" -query QT_VERSION 2>/dev/null || true)"
            fi
            if [[ -n "$ver" ]]; then
                echo "$ver"
                return 0
            fi
        fi
    done
    return 1
}

find_managed_qt_prefix() {
    local qt_root="$PREFIX/share/ghostty-union/qt"
    local candidate_dir ver
    local preferred_sub="gcc_64"
    if [[ "$ZIG_ARCH" == "aarch64" ]]; then
        preferred_sub="gcc_arm64"
    fi

    for candidate_dir in \
        "$qt_root/$QT_VERSION/$preferred_sub" \
        "$qt_root"/*/*; do
        if [[ -d "$candidate_dir" ]]; then
            ver="$(detect_qt_version_in_prefix "$candidate_dir" || true)"
            if [[ -n "$ver" ]] && version_ge "$ver" "6.8.0"; then
                echo "$candidate_dir"
                return 0
            fi
        fi
    done
    return 1
}

install_qt_via_aqt_linux() {
    local aqt_host="linux"
    local aqt_arch="linux_gcc_64"
    local expected_sub="gcc_64"
    if [[ "$ZIG_ARCH" == "aarch64" ]]; then
        aqt_host="linux_arm64"
        aqt_arch="linux_gcc_arm64"
        expected_sub="gcc_arm64"
    fi

    local qt_root="$PREFIX/share/ghostty-union/qt"
    local venv_dir="$CACHE_DIR/aqt-venv"
    local aqt_bin="$venv_dir/bin/aqt"

    if ! version_ge "$QT_VERSION" "6.8.0"; then
        log_err "--qt-version must be >= 6.8.0 (got $QT_VERSION)."
        exit 1
    fi

    log_info "Installing Qt $QT_VERSION ($aqt_host / $aqt_arch) into $qt_root via aqtinstall..."
    if [[ "$DRY_RUN" -eq 1 ]]; then
        echo "[dry-run] python3 -m venv $venv_dir"
        echo "[dry-run] $venv_dir/bin/pip install --upgrade aqtinstall"
        if dir_needs_priv "$qt_root"; then
            echo "[dry-run] sudo mkdir -p $qt_root"
            echo "[dry-run] sudo $aqt_bin install-qt $aqt_host desktop $QT_VERSION $aqt_arch -O $qt_root"
        else
            echo "[dry-run] mkdir -p $qt_root"
            echo "[dry-run] $aqt_bin install-qt $aqt_host desktop $QT_VERSION $aqt_arch -O $qt_root"
        fi
        QT_PREFIX="$qt_root/$QT_VERSION/$expected_sub"
        return 0
    fi

    if ! command -v python3 >/dev/null 2>&1; then
        log_err "python3 is required to install Qt $QT_VERSION via aqtinstall. Install python3 + python3-venv or pass --qt-prefix <dir>."
        exit 1
    fi

    mkdir -p "$CACHE_DIR"
    if [[ ! -x "$aqt_bin" ]]; then
        if ! python3 -m venv "$venv_dir"; then
            log_err "Failed to create Python venv at $venv_dir. Install python3-venv (e.g. 'sudo apt install python3-venv') or pass --qt-prefix <dir>."
            exit 1
        fi
        "$venv_dir/bin/pip" install --quiet --upgrade pip aqtinstall
    fi

    # Install directly into the final persistent path so aqtinstall patches libQt6Core's
    # embedded qt_prfxpath to the permanent location (allowing Qt plugins to load cleanly).
    if dir_needs_priv "$qt_root"; then
        run_priv mkdir -p "$qt_root"
        run_priv "$aqt_bin" install-qt "$aqt_host" desktop "$QT_VERSION" "$aqt_arch" -O "$qt_root"
    else
        mkdir -p "$qt_root"
        "$aqt_bin" install-qt "$aqt_host" desktop "$QT_VERSION" "$aqt_arch" -O "$qt_root"
    fi

    local installed_prefix=""
    installed_prefix="$(find_managed_qt_prefix || true)"
    if [[ -z "$installed_prefix" ]]; then
        log_err "aqtinstall completed, but Qt 6.8+ CMake config was not found under $qt_root."
        exit 1
    fi
    QT_PREFIX="$installed_prefix"
}

QT_VER=""
if [[ -n "$QT_PREFIX" ]]; then
    QT_VER="$(detect_qt_version_in_prefix "$QT_PREFIX" || true)"
    if [[ -z "$QT_VER" ]]; then
        log_err "Could not detect Qt6 CMake config in specified --qt-prefix: $QT_PREFIX"
        exit 1
    fi
    if ! version_ge "$QT_VER" "6.8.0"; then
        log_err "Qt 6.8+ is required, but --qt-prefix ($QT_PREFIX) contains Qt $QT_VER."
        exit 1
    fi
    log_info "Found Qt $QT_VER ($QT_PREFIX)"
else
    SYS_QT_VER="$(detect_system_qt_version || true)"
    if [[ -n "$SYS_QT_VER" ]] && version_ge "$SYS_QT_VER" "6.8.0"; then
        QT_VER="$SYS_QT_VER"
        log_info "Found Qt $QT_VER"
    elif [[ "$OS_KERNEL" == "Linux" ]]; then
        MANAGED_QT="$(find_managed_qt_prefix || true)"
        if [[ -n "$MANAGED_QT" ]]; then
            QT_PREFIX="$MANAGED_QT"
            QT_VER="$(detect_qt_version_in_prefix "$QT_PREFIX")"
            log_info "Found managed Qt $QT_VER ($QT_PREFIX)"
        else
            if [[ -n "$SYS_QT_VER" ]]; then
                log_info "System Qt $SYS_QT_VER is below required 6.8.0; provisioning Qt $QT_VERSION automatically..."
            fi
            install_qt_via_aqt_linux
            if [[ "$DRY_RUN" -eq 1 ]]; then
                log_info "[dry-run] Qt $QT_VERSION would be installed at $QT_PREFIX"
            else
                QT_VER="$(detect_qt_version_in_prefix "$QT_PREFIX")"
                log_info "Found Qt $QT_VER ($QT_PREFIX)"
            fi
        fi
    elif [[ "$DRY_RUN" -eq 1 ]]; then
        log_info "[dry-run] Qt 6.8+ would be verified after dependency install"
    else
        log_err "Could not detect Qt 6.8+ installation${SYS_QT_VER:+ (found Qt $SYS_QT_VER)}. Install Qt 6.8+ or pass --qt-prefix <dir>."
        exit 1
    fi
fi

# Step 3: Check or build/install libghostty-vt
FOUND_GHOSTTY_VT_PREFIX=""

check_ghostty_vt_prefix() {
    local p="$1"
    [[ -n "$p" ]] || return 1
    [[ -r "$p/include/ghostty/vt.h" ]] || return 1
    local libdir
    for libdir in "$p/lib" "$p/lib64" "$p/lib/x86_64-linux-gnu" "$p/lib/aarch64-linux-gnu"; do
        if [[ -d "$libdir" ]] && compgen -G "$libdir/libghostty-vt.*" >/dev/null 2>&1; then
            return 0
        fi
    done
    return 1
}

for p in "$GHOSTTY_VT_PREFIX_ARG" "${GHOSTTY_VT_PREFIX:-}" "$PREFIX" /usr /usr/local /opt/homebrew "$HOME/.local"; do
    if check_ghostty_vt_prefix "$p"; then
        FOUND_GHOSTTY_VT_PREFIX="$p"
        break
    fi
done

if [[ -n "$FOUND_GHOSTTY_VT_PREFIX" ]]; then
    log_info "Found libghostty-vt in $FOUND_GHOSTTY_VT_PREFIX"
else
    log_info "libghostty-vt not found; preparing to build from ghostty-org/ghostty..."
    GHOSTTY_SRC="$CACHE_DIR/ghostty"
    if [[ -d "$GHOSTTY_SRC/.git" ]]; then
        log_info "Updating cached ghostty checkout in $GHOSTTY_SRC"
        run_cmd git -C "$GHOSTTY_SRC" fetch --depth 1 origin main
        run_cmd git -C "$GHOSTTY_SRC" checkout -f FETCH_HEAD
    else
        run_cmd mkdir -p "$CACHE_DIR"
        run_cmd git clone --depth 1 https://github.com/ghostty-org/ghostty.git "$GHOSTTY_SRC"
    fi

    ZIG_REQ_VERSION=""
    if [[ -r "$GHOSTTY_SRC/build.zig.zon" ]]; then
        ZIG_REQ_VERSION="$(sed -n 's/.*\.minimum_zig_version[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$GHOSTTY_SRC/build.zig.zon" | head -n 1)"
    fi
    if [[ -z "$ZIG_REQ_VERSION" ]]; then
        if [[ "$DRY_RUN" -eq 1 ]]; then
            ZIG_REQ_VERSION="0.17.0"
        else
            log_err "Could not parse minimum_zig_version from $GHOSTTY_SRC/build.zig.zon"
            exit 1
        fi
    fi

    # Check if system or cached zig already satisfies ZIG_REQ_VERSION
    USE_ZIG_BIN=""
    if command -v zig >/dev/null 2>&1; then
        SYS_ZIG_VER="$(zig version 2>/dev/null || true)"
        if [[ -n "$SYS_ZIG_VER" ]] && version_same_minor_ge "$SYS_ZIG_VER" "$ZIG_REQ_VERSION"; then
            USE_ZIG_BIN="$(command -v zig)"
            log_info "Using system Zig $SYS_ZIG_VER ($USE_ZIG_BIN)"
        fi
    fi

    if [[ -z "$USE_ZIG_BIN" ]]; then
        CACHED_ZIG_DIR="$CACHE_DIR/zig-$ZIG_REQ_VERSION"
        if [[ -x "$CACHED_ZIG_DIR/zig" ]]; then
            CACHED_ZIG_VER="$("$CACHED_ZIG_DIR/zig" version 2>/dev/null || true)"
            if [[ -n "$CACHED_ZIG_VER" ]] && version_same_minor_ge "$CACHED_ZIG_VER" "$ZIG_REQ_VERSION"; then
                USE_ZIG_BIN="$CACHED_ZIG_DIR/zig"
                log_info "Using cached Zig $CACHED_ZIG_VER ($USE_ZIG_BIN)"
            fi
        fi
    fi

    if [[ -z "$USE_ZIG_BIN" ]]; then
        log_info "Downloading official Zig $ZIG_REQ_VERSION for $ZIG_ARCH-$ZIG_OS..."
        ZIG_URL="https://ziglang.org/download/${ZIG_REQ_VERSION}/zig-${ZIG_ARCH}-${ZIG_OS}-${ZIG_REQ_VERSION}.tar.xz"
        ZIG_SHA=""
        if [[ "$DRY_RUN" -eq 0 ]] && command -v python3 >/dev/null 2>&1; then
            ZIG_META="$(curl -fsSL https://ziglang.org/download/index.json | python3 -c '
import json, sys
data = json.load(sys.stdin)
ver, target = sys.argv[1], sys.argv[2]
entry = data.get(ver, {}).get(target)
if not entry:
    # Check latest matching major.minor release in index.json
    req_parts = ver.split(".")[:2]
    for k, v in data.items():
        if k == "master" or not isinstance(v, dict):
            continue
        if k.split(".")[:2] == req_parts and target in v:
            entry = v[target]
            break
if entry:
    print(entry.get("tarball", ""))
    print(entry.get("shasum", ""))
' "$ZIG_REQ_VERSION" "${ZIG_ARCH}-${ZIG_OS}" || true)"
            PARSED_URL="$(printf '%s\n' "$ZIG_META" | sed -n '1p')"
            PARSED_SHA="$(printf '%s\n' "$ZIG_META" | sed -n '2p')"
            if [[ -n "$PARSED_URL" ]]; then
                ZIG_URL="$PARSED_URL"
                ZIG_SHA="$PARSED_SHA"
            fi
        fi

        ZIG_TARBALL="$CACHE_DIR/zig-${ZIG_REQ_VERSION}.tar.xz"
        CACHED_ZIG_DIR="$CACHE_DIR/zig-${ZIG_REQ_VERSION}"
        run_cmd mkdir -p "$CACHE_DIR"
        run_cmd curl -fsSL "$ZIG_URL" -o "$ZIG_TARBALL"

        if [[ "$DRY_RUN" -eq 0 && -n "$ZIG_SHA" ]]; then
            ACTUAL_SHA=""
            if command -v sha256sum >/dev/null 2>&1; then
                ACTUAL_SHA="$(sha256sum "$ZIG_TARBALL" | awk '{print $1}')"
            elif command -v shasum >/dev/null 2>&1; then
                ACTUAL_SHA="$(shasum -a 256 "$ZIG_TARBALL" | awk '{print $1}')"
            fi
            if [[ -n "$ACTUAL_SHA" && "$ACTUAL_SHA" != "$ZIG_SHA" ]]; then
                log_err "Zig tarball SHA256 mismatch! Expected $ZIG_SHA, got $ACTUAL_SHA"
                rm -f "$ZIG_TARBALL"
                exit 1
            fi
        fi

        run_cmd rm -rf "$CACHED_ZIG_DIR"
        run_cmd mkdir -p "$CACHED_ZIG_DIR"
        run_cmd tar -xJ --strip-components=1 -C "$CACHED_ZIG_DIR" -f "$ZIG_TARBALL"
        run_cmd rm -f "$ZIG_TARBALL"
        USE_ZIG_BIN="$CACHED_ZIG_DIR/zig"
    fi

    VT_INSTALL_PREFIX="$PREFIX"
    log_info "Building libghostty-vt into $VT_INSTALL_PREFIX..."
    if dir_needs_priv "$VT_INSTALL_PREFIX"; then
        VT_STAGE="$CACHE_DIR/libghostty-vt-stage"
        run_cmd rm -rf "$VT_STAGE"
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "[dry-run] (cd $GHOSTTY_SRC && $USE_ZIG_BIN build -Demit-lib-vt -Doptimize=ReleaseFast --prefix $VT_STAGE)"
        else
            (cd "$GHOSTTY_SRC" && "$USE_ZIG_BIN" build -Demit-lib-vt -Doptimize=ReleaseFast --prefix "$VT_STAGE")
        fi
        run_priv cp -a "$VT_STAGE/." "$VT_INSTALL_PREFIX/"
        if [[ "$OS_KERNEL" == "Linux" ]]; then
            run_priv ldconfig
        fi
        run_cmd rm -rf "$VT_STAGE"
    else
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "[dry-run] (cd $GHOSTTY_SRC && $USE_ZIG_BIN build -Demit-lib-vt -Doptimize=ReleaseFast --prefix $VT_INSTALL_PREFIX)"
        else
            (cd "$GHOSTTY_SRC" && "$USE_ZIG_BIN" build -Demit-lib-vt -Doptimize=ReleaseFast --prefix "$VT_INSTALL_PREFIX")
        fi
    fi
    FOUND_GHOSTTY_VT_PREFIX="$VT_INSTALL_PREFIX"
fi

# Step 4: Prepare ghostty-union source tree
if [[ -n "$LOCAL_REPO_DIR" ]]; then
    SRC_DIR="$LOCAL_REPO_DIR"
    BUILD_DIR="$SRC_DIR/build"
    log_info "Building from local checkout: $SRC_DIR"
else
    SRC_DIR="$CACHE_DIR/ghostty-union"
    BUILD_DIR="$CACHE_DIR/ghostty-union-build"
    if [[ -d "$SRC_DIR/.git" ]]; then
        log_info "Updating cached ghostty-union checkout ($REF) in $SRC_DIR"
        run_cmd git -C "$SRC_DIR" fetch --depth 1 origin "$REF"
        run_cmd git -C "$SRC_DIR" checkout -f FETCH_HEAD
    else
        log_info "Cloning ghostty-union ($REF) into $SRC_DIR"
        run_cmd mkdir -p "$CACHE_DIR"
        run_cmd git clone --depth 1 --branch "$REF" "$REPO_URL" "$SRC_DIR"
    fi
fi

# Step 5: Configure, build, test, and install ghostty-union
CMAKE_PREFIX_PATHS="$PREFIX"
if [[ -n "$FOUND_GHOSTTY_VT_PREFIX" && "$FOUND_GHOSTTY_VT_PREFIX" != "$PREFIX" ]]; then
    CMAKE_PREFIX_PATHS="$FOUND_GHOSTTY_VT_PREFIX;$CMAKE_PREFIX_PATHS"
fi
if [[ -n "$QT_PREFIX" ]]; then
    CMAKE_PREFIX_PATHS="$QT_PREFIX;$CMAKE_PREFIX_PATHS"
fi

if [[ "$OS_KERNEL" == "Darwin" ]]; then
    NPROC="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
    RPATH_DIRS="@executable_path/../lib;$PREFIX/lib"
    if [[ -n "$FOUND_GHOSTTY_VT_PREFIX" && "$FOUND_GHOSTTY_VT_PREFIX" != "$PREFIX" ]]; then
        RPATH_DIRS="$RPATH_DIRS;$FOUND_GHOSTTY_VT_PREFIX/lib"
    fi
    if [[ -n "$QT_PREFIX" ]]; then
        RPATH_DIRS="$RPATH_DIRS;$QT_PREFIX/lib"
    fi
else
    NPROC="$(nproc 2>/dev/null || echo 4)"
    RPATH_DIRS="\$ORIGIN/../lib;$PREFIX/lib"
    if [[ -n "$FOUND_GHOSTTY_VT_PREFIX" && "$FOUND_GHOSTTY_VT_PREFIX" != "$PREFIX" && "$FOUND_GHOSTTY_VT_PREFIX" != "/usr" ]]; then
        RPATH_DIRS="$RPATH_DIRS;$FOUND_GHOSTTY_VT_PREFIX/lib"
    fi
    if [[ -n "$QT_PREFIX" && "$QT_PREFIX" != "/usr" ]]; then
        RPATH_DIRS="$RPATH_DIRS;$QT_PREFIX/lib"
    fi
fi

export GHOSTTY_VT_PREFIX="${FOUND_GHOSTTY_VT_PREFIX:-${GHOSTTY_VT_PREFIX:-}}"

CMAKE_EXTRA_ARGS=()
if [[ -n "$QT_PREFIX" && -d "$QT_PREFIX/lib/cmake/Qt6" ]]; then
    CMAKE_EXTRA_ARGS+=(-DQt6_DIR="$QT_PREFIX/lib/cmake/Qt6")
fi

log_info "Configuring ghostty-union (CMake Release)..."
run_cmd cmake -S "$SRC_DIR" -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATHS" \
    -DCMAKE_INSTALL_RPATH="$RPATH_DIRS" \
    -DCMAKE_INSTALL_RPATH_USE_LINK_PATH=ON \
    ${CMAKE_EXTRA_ARGS[@]+"${CMAKE_EXTRA_ARGS[@]}"}

log_info "Building ghostty-union ($NPROC parallel jobs)..."
if [[ "$RUN_TESTS" -eq 1 ]]; then
    run_cmd cmake --build "$BUILD_DIR" -j"$NPROC"
else
    run_cmd cmake --build "$BUILD_DIR" --target ghostty-union -j"$NPROC"
fi

if [[ "$RUN_TESTS" -eq 1 ]]; then
    if [[ "$OS_KERNEL" == "Linux" && "$DRY_RUN" -eq 0 ]] && command -v systemctl >/dev/null 2>&1; then
        systemctl --user daemon-reload >/dev/null 2>&1 || true
    fi
    log_info "Running test suite (ctest)..."
    if [[ "$DRY_RUN" -eq 1 ]]; then
        echo "[dry-run] ctest --test-dir $BUILD_DIR --output-on-failure"
    else
        (
            if [[ -n "$FOUND_GHOSTTY_VT_PREFIX" && "$FOUND_GHOSTTY_VT_PREFIX" != "/usr" ]]; then
                if [[ "$OS_KERNEL" == "Darwin" ]]; then
                    export DYLD_LIBRARY_PATH="$FOUND_GHOSTTY_VT_PREFIX/lib${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
                else
                    export LD_LIBRARY_PATH="$FOUND_GHOSTTY_VT_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
                fi
            fi
            if [[ -n "$QT_PREFIX" && "$QT_PREFIX" != "/usr" ]]; then
                if [[ "$OS_KERNEL" == "Darwin" ]]; then
                    export DYLD_LIBRARY_PATH="$QT_PREFIX/lib${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
                else
                    export LD_LIBRARY_PATH="$QT_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
                fi
            fi
            ctest --test-dir "$BUILD_DIR" --output-on-failure
        )
    fi
else
    log_info "Skipping test suite on install (pass --run-tests to run ctest)."
fi

log_info "Installing ghostty-union into $PREFIX..."
if [[ "$SYSTEM_INSTALL" -eq 1 ]] || dir_needs_priv "$PREFIX"; then
    run_priv cmake --install "$BUILD_DIR" --prefix "$PREFIX"
else
    run_cmd cmake --install "$BUILD_DIR" --prefix "$PREFIX"
fi

if [[ "$OS_KERNEL" == "Linux" && "$DRY_RUN" -eq 0 ]]; then
    command -v kbuildsycoca6 >/dev/null 2>&1 && kbuildsycoca6 --noincremental >/dev/null 2>&1 || true
    command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
    command -v gtk-update-icon-cache >/dev/null 2>&1 && gtk-update-icon-cache -q "$PREFIX/share/icons/hicolor" >/dev/null 2>&1 || true
fi

if [[ "$DRY_RUN" -eq 0 ]]; then
    META_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/ghostty-union"
    META_FILE="$META_DIR/install-meta.env"
    if mkdir -p "$META_DIR" 2>/dev/null; then
        {
            printf 'INSTALL_PREFIX=%q\n' "$PREFIX"
            printf 'REPO_URL=%q\n' "$REPO_URL"
            printf 'QT_PREFIX=%q\n' "${QT_PREFIX:-}"
            printf 'GHOSTTY_VT_PREFIX=%q\n' "${FOUND_GHOSTTY_VT_PREFIX:-}"
            printf 'SYSTEM_INSTALL=%q\n' "$SYSTEM_INSTALL"
        } > "${META_FILE}.tmp" && mv -f "${META_FILE}.tmp" "$META_FILE"
    fi
fi

BIN_DIR="$PREFIX/bin"
log_info "Successfully installed: $BIN_DIR/ghostty-union"
case ":$PATH:" in
    *":$BIN_DIR:"*) ;;
    *)
        log_warn "$BIN_DIR is not in your current PATH."
        log_warn "Add it to your shell profile: export PATH=\"$BIN_DIR:\$PATH\""
        ;;
esac
