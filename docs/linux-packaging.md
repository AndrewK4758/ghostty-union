# Linux Signed Packages

Ghostty Union publishes GPG-signed native packages for Arch Linux (`pacman`), Debian 13+ / Ubuntu 25.04+ (`apt`), and Fedora 41+ (`dnf`) from:

`https://andrewk4758.github.io/ghostty-union-packages`

All packaged builds install to `/usr/bin/ghostty-union`, omit the self-updater (`ghostty-union-update`), and redirect in-app update prompts to copy your native package manager upgrade command.

If you prefer building from source, `scripts/install.sh` remains fully supported.

## Arch Linux (`pacman`)

### Option 1: Signed Repository

```bash
KEY_TMP="$(mktemp)"
curl -fsSL https://andrewk4758.github.io/ghostty-union-packages/pacman/ghostty-union.asc -o "$KEY_TMP"
sudo pacman-key --add "$KEY_TMP"
gpg --show-keys --with-fingerprint "$KEY_TMP"
# Replace <FINGERPRINT> with the verified fingerprint printed above:
sudo pacman-key --lsign-key <FINGERPRINT>
rm -f "$KEY_TMP"

sudo tee -a /etc/pacman.conf >/dev/null <<'EOF'

[ghostty-union]
SigLevel = Required DatabaseRequired
Server = https://andrewk4758.github.io/ghostty-union-packages/pacman
EOF

sudo pacman -Syu ghostty-union
```

Arch packages link against the system `qt6-base` and `libghostty-vt` packages and use the built-in `/proc` telemetry backend (`-DGHOSTTY_UNION_ENABLE_KSYSGUARD=OFF`). Optional runtime packages: `networkmanager`, `ghostty-terminfo`, `ghostty-shell-integration`.

### Option 2: Local `makepkg -si`

```bash
cd packaging/arch
makepkg -si
```

> Note: The checked-in `PKGBUILD` uses `sha256sums=('SKIP')` for convenience during development; release CI replaces it with the exact tarball SHA-256. Replace `'SKIP'` with the verified release tarball SHA-256 before publishing to the AUR or installing untrusted tarballs.

To generate an AUR-ready `.SRCINFO` after updating `pkgver` and replacing `sha256sums=('SKIP')` with the release tarball SHA-256:

```bash
./generate-srcinfo.sh
```

## Debian 13 (Trixie)+ and Ubuntu 25.04+ (`apt`)

```bash
sudo install -d -m 0755 /usr/share/keyrings
curl -fsSL https://andrewk4758.github.io/ghostty-union-packages/apt/ghostty-union.gpg \
  | sudo tee /usr/share/keyrings/ghostty-union.gpg >/dev/null

sudo tee /etc/apt/sources.list.d/ghostty-union.sources >/dev/null <<'EOF'
Types: deb
URIs: https://andrewk4758.github.io/ghostty-union-packages/apt
Suites: stable
Components: main
Architectures: amd64
Signed-By: /usr/share/keyrings/ghostty-union.gpg
EOF

sudo apt update
sudo apt install ghostty-union
```

Upgrade later with:

```bash
sudo apt update && sudo apt install --only-upgrade ghostty-union
```

The `.deb` bundles a privately built `libghostty-vt.so.1` under `/usr/lib/ghostty-union/` (resolved via `$ORIGIN/../lib/ghostty-union`) and uses `-DGHOSTTY_UNION_ENABLE_KSYSGUARD=OFF` so it does not pull KDE Plasma 6 libraries.

## Fedora 41+ (`dnf`)

```bash
sudo rpm --import https://andrewk4758.github.io/ghostty-union-packages/rpm/ghostty-union.asc
sudo tee /etc/yum.repos.d/ghostty-union.repo >/dev/null <<'EOF'
[ghostty-union]
name=Ghostty Union
baseurl=https://andrewk4758.github.io/ghostty-union-packages/rpm
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=https://andrewk4758.github.io/ghostty-union-packages/rpm/ghostty-union.asc
EOF

sudo dnf install ghostty-union
```

Upgrade later with:

```bash
sudo dnf upgrade --refresh ghostty-union
```

The `.rpm` bundles a privately built `libghostty-vt.so.1` under `/usr/lib64/ghostty-union/`, filters it from global RPM `Provides`/`Requires`, and keeps both `gpgcheck=1` and `repo_gpgcheck=1` enabled.

## Verifying Release Checksums

Each GitHub Release attaches `SHA256SUMS` and `SHA256SUMS.asc` signed by the dedicated release signing subkey:

```bash
curl -fsSL https://andrewk4758.github.io/ghostty-union-packages/ghostty-union.asc | gpg --import
gpg --verify SHA256SUMS.asc SHA256SUMS
sha256sum -c SHA256SUMS
```

## Switching from a Source Install (`/usr/local` or `~/.local`)

Before installing a native package, remove unmanaged binaries and desktop entries so `PATH` and app launchers resolve `/usr/bin/ghostty-union`:

```bash
sudo rm -f /usr/local/bin/ghostty-union /usr/local/bin/ghostty-union-update \
  /usr/local/share/applications/ghostty-union.desktop \
  /usr/local/share/icons/hicolor/scalable/apps/ghostty-union.svg
rm -f ~/.local/bin/ghostty-union ~/.local/bin/ghostty-union-update \
  ~/.local/share/applications/ghostty-union.desktop \
  ~/.local/share/icons/hicolor/scalable/apps/ghostty-union.svg
```

## Maintainer Setup for Signed Publishing

Release publishing in `.github/workflows/release.yml` requires:

1. Public repository `AndrewK4758/ghostty-union-packages` with GitHub Pages enabled on its default branch.
2. Offline master GPG key with a dedicated CI signing subkey exported into repository secret `REPO_GPG_PRIVATE_KEY` (and optional `REPO_GPG_PASSPHRASE`).
3. Fine-grained token with `Contents: Read and Write` scoped solely to `AndrewK4758/ghostty-union-packages`, stored as `PACKAGES_REPO_DEPLOY_TOKEN`.

Missing secrets fail closed and prevent unsigned publication.

## Metadata Refresh Note

If a release tag is re-run, repository indexes are rebuilt and verified atomically before publishing. Clients refresh updated metadata on the next `pacman -Syu`, `apt update`, or `dnf upgrade --refresh`.
