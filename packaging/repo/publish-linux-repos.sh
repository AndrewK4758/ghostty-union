#!/usr/bin/env bash
set -euo pipefail

# Sign Ghostty Union Linux packages and build/update GPG-signed pacman, apt, and
# rpm repositories plus SHA256SUMS.asc using an ephemeral chmod-700 GNUPGHOME.
# Fails closed when REPO_GPG_PRIVATE_KEY (or required passphrase) is missing.

ARTIFACTS_DIR=""
REPO_DIR=""
BASE_URL="https://andrewk4758.github.io/ghostty-union-packages"
ONLY="all"

usage() {
    cat <<EOF
Usage: $(basename "$0") --artifacts-dir <dir> --repo-dir <dir> [OPTIONS]

Environment:
  REPO_GPG_PRIVATE_KEY  ASCII-armored GPG signing subkey (required)
  REPO_GPG_PASSPHRASE   Passphrase for the GPG key if encrypted (optional)

Options:
  --artifacts-dir <dir> Directory containing *.pkg.tar.zst, *.deb, and/or *.rpm
  --repo-dir <dir>      Target staged repository root (pacman/, apt/, rpm/)
  --base-url <url>      Public base URL for generated .sources / .repo snippets
  --only <scope>        One of: all, pacman, apt, rpm, checksums (default: all)
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --artifacts-dir) [[ $# -ge 2 ]] || { usage >&2; exit 2; }; ARTIFACTS_DIR="$2"; shift 2 ;;
        --repo-dir)      [[ $# -ge 2 ]] || { usage >&2; exit 2; }; REPO_DIR="$2"; shift 2 ;;
        --base-url)      [[ $# -ge 2 ]] || { usage >&2; exit 2; }; BASE_URL="${2%/}"; shift 2 ;;
        --only)          [[ $# -ge 2 ]] || { usage >&2; exit 2; }; ONLY="$2"; shift 2 ;;
        -h|--help)       usage; exit 0 ;;
        *)               echo "Error: Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

case "$ONLY" in
    all|pacman|apt|rpm|checksums) ;;
    *) echo "Error: Invalid --only value: $ONLY" >&2; exit 2 ;;
esac

if [[ -z "$ARTIFACTS_DIR" || -z "$REPO_DIR" ]]; then
    usage >&2
    exit 2
fi

fail_sig() {
    echo "release.repo.signature_verification_failed: $*" >&2
    exit 1
}

if [[ "$BASE_URL" == *$'\n'* || "$BASE_URL" == *$'\r'* || ! "$BASE_URL" =~ ^(https|file):// ]]; then
    echo "Error: Invalid --base-url (must start with https:// or file:// and contain no newlines)." >&2
    exit 2
fi

if [[ -z "${REPO_GPG_PRIVATE_KEY:-}" ]]; then
    fail_sig "REPO_GPG_PRIVATE_KEY is unset or empty; refusing to publish unsigned repositories."
fi

ARTIFACTS_DIR="$(cd "$ARTIFACTS_DIR" && pwd)"
mkdir -p "$REPO_DIR"
REPO_DIR="$(cd "$REPO_DIR" && pwd)"

GNUPGHOME="$(mktemp -d)"
export GNUPGHOME
chmod 700 "$GNUPGHOME"

cleanup() {
    gpgconf --kill gpg-agent >/dev/null 2>&1 || true
    rm -rf "$GNUPGHOME"
}
trap cleanup EXIT INT TERM

{
    echo "batch"
    echo "yes"
    echo "no-tty"
    echo "pinentry-mode loopback"
    echo "digest-algo SHA256"
} > "$GNUPGHOME/gpg.conf"
chmod 600 "$GNUPGHOME/gpg.conf"

PASS_FILE=""
if [[ -n "${REPO_GPG_PASSPHRASE:-}" ]]; then
    PASS_FILE="$GNUPGHOME/passphrase"
    (umask 077 && printf '%s' "$REPO_GPG_PASSPHRASE" > "$PASS_FILE")
    chmod 600 "$PASS_FILE"
    printf 'passphrase-file %s\n' "$PASS_FILE" >> "$GNUPGHOME/gpg.conf"
fi

echo "allow-loopback-pinentry" > "$GNUPGHOME/gpg-agent.conf"
chmod 600 "$GNUPGHOME/gpg-agent.conf"

# Import private key via stdin without printing key material.
if ! printf '%s' "$REPO_GPG_PRIVATE_KEY" | gpg --batch --quiet --import >/dev/null 2>&1; then
    fail_sig "Failed to import REPO_GPG_PRIVATE_KEY into ephemeral GNUPGHOME."
fi

KEY_FP="$(gpg --batch --with-colons --list-secret-keys 2>/dev/null \
    | awk -F: '$1 == "fpr" { print $10; exit }')"
if [[ -z "$KEY_FP" ]]; then
    fail_sig "No secret key fingerprint found after importing REPO_GPG_PRIVATE_KEY."
fi

# Self-test signing immediately so encrypted keys missing REPO_GPG_PASSPHRASE fail closed.
if ! printf 'ghostty-union-sign-probe\n' \
    | gpg --batch --yes --local-user "$KEY_FP" --detach-sign --output "$GNUPGHOME/probe.sig" >/dev/null 2>&1; then
    fail_sig "GPG signing self-test failed (check REPO_GPG_PASSPHRASE and subkey capability)."
fi
rm -f "$GNUPGHOME/probe.sig"

gpg --batch --yes --armor --export "$KEY_FP" > "$REPO_DIR/ghostty-union.asc"

publish_pacman() {
    command -v repo-add >/dev/null 2>&1 || fail_sig "repo-add not found for pacman repo publishing."
    local -a pkgs=()
    shopt -s nullglob
    pkgs=("$ARTIFACTS_DIR"/*.pkg.tar.zst)
    shopt -u nullglob
    [[ ${#pkgs[@]} -gt 0 ]] || fail_sig "No *.pkg.tar.zst artifact found in $ARTIFACTS_DIR."

    local pac_dir="$REPO_DIR/pacman"
    mkdir -p "$pac_dir"
    cp -f "$REPO_DIR/ghostty-union.asc" "$pac_dir/ghostty-union.asc"

    local src base dst
    for src in "${pkgs[@]}"; do
        base="$(basename "$src")"
        dst="$pac_dir/$base"
        cp -f "$src" "$dst"
        gpg --batch --yes --local-user "$KEY_FP" --detach-sign --output "${dst}.sig" "$dst"
        cp -f "${dst}.sig" "$ARTIFACTS_DIR/${base}.sig"
    done

    export GPGKEY="$KEY_FP"
    # Rebuild database cleanly in version order with --prevent-downgrade so
    # multi-version repos (e.g. 1.9.0 + 1.10.0) and older tag re-runs never downgrade.
    rm -f "$pac_dir"/ghostty-union.db* "$pac_dir"/ghostty-union.files*
    local -a all_pkgs=()
    mapfile -t all_pkgs < <(find "$pac_dir" -maxdepth 1 -type f -name '*.pkg.tar.zst' | sort -V)
    repo-add --prevent-downgrade --sign --verify --key "$KEY_FP" \
        "$pac_dir/ghostty-union.db.tar.gz" "${all_pkgs[@]}"

    # GitHub Pages does not preserve symlinks reliably: copy concrete targets
    # BEFORE deleting any symlinks created by repo-add.
    local name
    for name in ghostty-union.db ghostty-union.db.sig ghostty-union.files ghostty-union.files.sig; do
        local src_target=""
        case "$name" in
            ghostty-union.db)        src_target="$pac_dir/ghostty-union.db.tar.gz" ;;
            ghostty-union.db.sig)    src_target="$pac_dir/ghostty-union.db.tar.gz.sig" ;;
            ghostty-union.files)     src_target="$pac_dir/ghostty-union.files.tar.gz" ;;
            ghostty-union.files.sig) src_target="$pac_dir/ghostty-union.files.tar.gz.sig" ;;
        esac
        [[ -f "$src_target" ]] || fail_sig "Missing expected pacman repo file: $src_target"
        cp -fL "$src_target" "$pac_dir/${name}.concrete"
    done
    find "$pac_dir" -type l -delete
    for name in ghostty-union.db ghostty-union.db.sig ghostty-union.files ghostty-union.files.sig; do
        mv -f "$pac_dir/${name}.concrete" "$pac_dir/$name"
    done

    if [[ -n "$(find "$pac_dir" -type l)" ]]; then
        fail_sig "Symlinks unexpectedly remained in $pac_dir after concrete copy."
    fi
    echo "[repo] Signed pacman repository at $pac_dir (key=$KEY_FP)"
}

publish_apt() {
    command -v apt-ftparchive >/dev/null 2>&1 || fail_sig "apt-ftparchive not found for apt repo publishing."
    local -a debs=()
    shopt -s nullglob
    debs=("$ARTIFACTS_DIR"/*.deb)
    shopt -u nullglob
    [[ ${#debs[@]} -gt 0 ]] || fail_sig "No *.deb artifact found in $ARTIFACTS_DIR."

    local apt_dir="$REPO_DIR/apt"
    local pool_dir="$apt_dir/pool/main/g/ghostty-union"
    local bin_dir="$apt_dir/dists/stable/main/binary-amd64"
    mkdir -p "$pool_dir" "$bin_dir"

    local src
    for src in "${debs[@]}"; do
        cp -f "$src" "$pool_dir/$(basename "$src")"
    done

    # Binary dearmored key required for DEB822 Signed-By: .gpg keyrings.
    gpg --batch --yes --export "$KEY_FP" > "$apt_dir/ghostty-union.gpg"

    (
        cd "$apt_dir"
        apt-ftparchive packages pool/main > "$bin_dir/Packages.tmp"
        mv -f "$bin_dir/Packages.tmp" "$bin_dir/Packages"
        gzip -9 -n -c "$bin_dir/Packages" > "$bin_dir/Packages.gz.tmp"
        mv -f "$bin_dir/Packages.gz.tmp" "$bin_dir/Packages.gz"

        rm -f dists/stable/Release dists/stable/Release.gpg dists/stable/InRelease
        apt-ftparchive \
            -o APT::FTPArchive::Release::Origin="Ghostty Union" \
            -o APT::FTPArchive::Release::Label="Ghostty Union" \
            -o APT::FTPArchive::Release::Suite="stable" \
            -o APT::FTPArchive::Release::Codename="stable" \
            -o APT::FTPArchive::Release::Architectures="amd64" \
            -o APT::FTPArchive::Release::Components="main" \
            release dists/stable > .Release.tmp
        mv -f .Release.tmp dists/stable/Release

        gpg --batch --yes --local-user "$KEY_FP" --armor --detach-sign \
            --output dists/stable/Release.gpg dists/stable/Release
        gpg --batch --yes --local-user "$KEY_FP" --clearsign \
            --output dists/stable/InRelease dists/stable/Release
    )

    cat > "$apt_dir/ghostty-union.sources" <<EOF
Types: deb
URIs: ${BASE_URL}/apt
Suites: stable
Components: main
Architectures: amd64
Signed-By: /usr/share/keyrings/ghostty-union.gpg
EOF
    echo "[repo] Signed APT repository at $apt_dir (key=$KEY_FP)"
}

publish_rpm() {
    command -v rpmsign >/dev/null 2>&1 || fail_sig "rpmsign not found for rpm repo publishing."
    command -v createrepo_c >/dev/null 2>&1 || fail_sig "createrepo_c not found for rpm repo publishing."
    local -a rpms=()
    shopt -s nullglob
    rpms=("$ARTIFACTS_DIR"/*.rpm)
    shopt -u nullglob
    [[ ${#rpms[@]} -gt 0 ]] || fail_sig "No *.rpm artifact found in $ARTIFACTS_DIR."

    local rpm_dir="$REPO_DIR/rpm"
    local pkg_dir="$rpm_dir/packages"
    mkdir -p "$pkg_dir"
    cp -f "$REPO_DIR/ghostty-union.asc" "$rpm_dir/ghostty-union.asc"

    local gpg_sign_cmd="%{__gpg} --no-verbose --no-armor --batch --yes --pinentry-mode loopback --digest-algo sha256"
    if [[ -n "$PASS_FILE" ]]; then
        gpg_sign_cmd+=" --passphrase-file '${PASS_FILE}'"
    fi
    gpg_sign_cmd+=" -u '%{_gpg_name}' -sbo %{__signature_filename} %{__plaintext_filename}"

    local src dst
    for src in "${rpms[@]}"; do
        dst="$pkg_dir/$(basename "$src")"
        cp -f "$src" "$dst"
        rpmsign --addsign \
            --define "_gpg_name $KEY_FP" \
            --define "__gpg $(command -v gpg)" \
            --define "__gpg_sign_cmd $gpg_sign_cmd" \
            "$dst"
        cp -f "$dst" "$ARTIFACTS_DIR/$(basename "$src")"
    done

    # Full rebuild (not --update) keeps header hashes coherent across re-signed NVRA re-runs.
    rm -rf "$rpm_dir/repodata"
    createrepo_c "$rpm_dir"
    gpg --batch --yes --local-user "$KEY_FP" --armor --detach-sign \
        --output "$rpm_dir/repodata/repomd.xml.asc" "$rpm_dir/repodata/repomd.xml"

    cat > "$rpm_dir/ghostty-union.repo" <<EOF
[ghostty-union]
name=Ghostty Union
baseurl=${BASE_URL}/rpm
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=${BASE_URL}/rpm/ghostty-union.asc
EOF
    echo "[repo] Signed RPM repository at $rpm_dir (key=$KEY_FP)"
}

publish_checksums() {
    local -a files=()
    shopt -s nullglob
    files=(
        "$ARTIFACTS_DIR"/*.pkg.tar.zst
        "$ARTIFACTS_DIR"/*.pkg.tar.zst.sig
        "$ARTIFACTS_DIR"/*.deb
        "$ARTIFACTS_DIR"/*.rpm
        "$ARTIFACTS_DIR"/*.bottle.tar.gz
        "$ARTIFACTS_DIR"/*.bottle.json
        "$ARTIFACTS_DIR"/*.exe
        "$ARTIFACTS_DIR"/*.msi
        "$ARTIFACTS_DIR"/AndrewK4758.GhosttyUnion*.yaml
    )
    shopt -u nullglob
    [[ ${#files[@]} -gt 0 ]] || fail_sig "No release artifacts found in $ARTIFACTS_DIR for SHA256SUMS."

    (
        cd "$ARTIFACTS_DIR"
        local -a names=()
        local f
        for f in "${files[@]}"; do
            [[ ! -L "$f" ]] || fail_sig "Refusing to checksum symlink artifact: $f"
            names+=("$(basename "$f")")
        done
        mapfile -t names < <(printf '%s\n' "${names[@]}" | LC_ALL=C sort -u)
        sha256sum -- "${names[@]}" > "$ARTIFACTS_DIR/SHA256SUMS"
    )
    gpg --batch --yes --local-user "$KEY_FP" --armor --detach-sign \
        --output "$ARTIFACTS_DIR/SHA256SUMS.asc" "$ARTIFACTS_DIR/SHA256SUMS"
    echo "[repo] Signed SHA256SUMS.asc in $ARTIFACTS_DIR"
}

case "$ONLY" in
    all)       publish_pacman; publish_apt; publish_rpm; publish_checksums ;;
    pacman)    publish_pacman ;;
    apt)       publish_apt ;;
    rpm)       publish_rpm ;;
    checksums) publish_checksums ;;
esac
