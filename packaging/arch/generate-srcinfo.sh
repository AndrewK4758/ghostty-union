#!/usr/bin/env bash
set -euo pipefail

# Generate AUR-ready .SRCINFO next to packaging/arch/PKGBUILD.
# Note: replace sha256sums=('SKIP') with the verified release tarball SHA-256
# before submitting an updated PKGBUILD/.SRCINFO to the AUR.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
    echo "Error: makepkg --printsrcinfo must be run as a non-root user." >&2
    exit 1
fi

if ! command -v makepkg >/dev/null 2>&1; then
    echo "Error: makepkg not found. Run this script on Arch Linux or in an archlinux:base-devel container." >&2
    exit 1
fi

if [[ ! -f "$SCRIPT_DIR/PKGBUILD" ]]; then
    echo "Error: PKGBUILD not found in $SCRIPT_DIR" >&2
    exit 1
fi

(cd "$SCRIPT_DIR" && makepkg --printsrcinfo > .SRCINFO)
echo "Wrote $SCRIPT_DIR/.SRCINFO"
