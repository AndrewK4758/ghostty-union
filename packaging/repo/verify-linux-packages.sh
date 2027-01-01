#!/usr/bin/env bash
set -euo pipefail

# Verify structural hygiene and GPG/install integrity of Ghostty Union
# Linux packages and signed pacman/apt/rpm repositories.

ARTIFACTS_DIR=""
REPO_DIR=""
CHECK_DESKTOP=""
CHECK_WINGET_MANIFEST=""
CONTAINER_SMOKE=0
REQUIRE_CHECKSUMS=0
CHECKSUMS_ONLY=0
TEMP_DIRS=()
TEMP_GPGHOMES=()

cleanup_temps() {
    local g d
    for g in "${TEMP_GPGHOMES[@]+"${TEMP_GPGHOMES[@]}"}"; do
        gpgconf --homedir "$g" --kill gpg-agent >/dev/null 2>&1 || true
    done
    for d in "${TEMP_DIRS[@]+"${TEMP_DIRS[@]}"}"; do
        rm -rf "$d"
    done
}
trap cleanup_temps EXIT INT TERM

usage() {
    cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Options:
  --artifacts-dir <dir>         Inspect *.pkg.tar.zst, *.deb, and/or *.rpm for path leaks
  --check-desktop <file>        Standalone desktop entry hygiene check
  --check-winget-manifest <f>   Standalone winget installer YAML validation
  --repo-dir <dir>              Verify GPG signatures & zero-symlink layout
  --require-checksums    Fail if SHA256SUMS or SHA256SUMS.asc is absent (requires --repo-dir)
  --checksums-only       Verify SHA256SUMS{,.asc} via ghostty-union.asc without repo subdirs
  --container-smoke      Run fresh Arch/Debian/Fedora Docker install & runtime checks
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --artifacts-dir)     [[ $# -ge 2 ]] || { usage >&2; exit 2; }; ARTIFACTS_DIR="$2"; shift 2 ;;
        --repo-dir)          [[ $# -ge 2 ]] || { usage >&2; exit 2; }; REPO_DIR="$2"; shift 2 ;;
        --check-desktop)         [[ $# -ge 2 ]] || { usage >&2; exit 2; }; CHECK_DESKTOP="$2"; shift 2 ;;
        --check-winget-manifest) [[ $# -ge 2 ]] || { usage >&2; exit 2; }; CHECK_WINGET_MANIFEST="$2"; shift 2 ;;
        --require-checksums) REQUIRE_CHECKSUMS=1; shift ;;
        --checksums-only)    CHECKSUMS_ONLY=1; shift ;;
        --container-smoke)   CONTAINER_SMOKE=1; shift ;;
        -h|--help)           usage; exit 0 ;;
        *)                   echo "Error: Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

fail_leak() {
    echo "packaging.desktop.host_path_leak_guard: $*" >&2
    exit 1
}

fail_sig() {
    echo "release.repo.signature_verification_failed: $*" >&2
    exit 1
}

check_desktop_content() {
    local label="$1"
    local file="$2"
    local bad_re='/home/|/tmp/|/__w/|/github/workspace/|/usr/local/|/var/tmp/|/build\b|\$DESTDIR|@GHOSTTY_UNION_|ghostty-union-update'
    if grep -qE "$bad_re" "$file"; then
        fail_leak "Forbidden host/staging/updater token in $label: $(grep -E "$bad_re" "$file" | head -n 5)"
    fi
    local exec_lines icon_lines
    exec_lines="$(grep '^Exec=' "$file" || true)"
    icon_lines="$(grep '^Icon=' "$file" || true)"
    [[ -n "$exec_lines" ]] || fail_leak "$label missing Exec=ghostty-union"
    [[ -n "$icon_lines" ]] || fail_leak "$label missing Icon=ghostty-union"
    ! grep -qv '^Exec=ghostty-union$' <<<"$exec_lines" || fail_leak "$label contains non-packaged Exec= entry"
    ! grep -qv '^Icon=ghostty-union$' <<<"$icon_lines" || fail_leak "$label contains non-packaged Icon= entry"
    grep -qx 'TryExec=ghostty-union' "$file" || fail_leak "$label missing TryExec=ghostty-union"
}

check_filelist() {
    local label="$1"
    local list_file="$2"
    local bad_re='(^|/)(ghostty-union-update|home/|tmp/|__w/|github/workspace/|usr/local/|var/tmp/)'
    if grep -qE "$bad_re" "$list_file"; then
        fail_leak "Forbidden path or self-updater in $label: $(grep -E "$bad_re" "$list_file" | head -n 5)"
    fi
}

check_winget_manifest() {
    local manifest="$1"
    python3 - "$manifest" <<'PY' || fail_sig "winget installer manifest validation failed"
import pathlib, re, sys, yaml
ALLOWED_TAGS = {"tag:yaml.org,2002:map": yaml.MappingNode, "tag:yaml.org,2002:seq": yaml.SequenceNode, "tag:yaml.org,2002:str": yaml.ScalarNode}
class StrictLoader(yaml.SafeLoader):
    def compose_node(self, parent, index):
        ev = self.peek_event()
        if isinstance(ev, yaml.AliasEvent) or getattr(ev, "anchor", None) is not None: raise SystemExit("YAML anchors/aliases forbidden")
        node = super().compose_node(parent, index)
        if node is None or node.tag not in ALLOWED_TAGS or not isinstance(node, ALLOWED_TAGS[node.tag]): raise SystemExit("Forbidden YAML tag or node shape")
        return node
    def construct_mapping(self, node, deep=False):
        if not isinstance(node, yaml.MappingNode): raise SystemExit("Expected mapping node")
        out = {}
        for kn, vn in node.value:
            k = self.construct_object(kn, deep=True)
            if not isinstance(k, str) or k == "<<" or k in out: raise SystemExit(f"Invalid/duplicate key ({type(k).__name__})")
            out[k] = self.construct_object(vn, deep=True)
        return out
path = pathlib.Path(sys.argv[1])
if path.is_symlink(): raise SystemExit("Refusing symlinked winget installer manifest")
if not path.is_file(): raise SystemExit(f"winget installer manifest not found: {path}")
try: doc = yaml.load(path.read_text(encoding="utf-8"), Loader=StrictLoader)
except (yaml.YAMLError, RecursionError, UnicodeDecodeError, ValueError, KeyError, IndexError): raise SystemExit("Invalid winget YAML")
if not isinstance(doc, dict): raise SystemExit("winget YAML root must be a mapping")
pkg_id = doc.get("PackageIdentifier")
pkg_ver = doc.get("PackageVersion")
if not isinstance(pkg_id, str) or not pkg_id: raise SystemExit("Invalid PackageIdentifier")
if not isinstance(pkg_ver, str) or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", pkg_ver): raise SystemExit("Invalid PackageVersion")
if doc.get("ManifestType") != "installer": raise SystemExit("Expected ManifestType: installer")
mv = doc.get("ManifestVersion")
if not isinstance(mv, str) or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", mv) or tuple(int(x) for x in mv.split(".")) < (1, 12, 0):
    raise SystemExit(f"Unsupported ManifestVersion {mv!r} (must be >= 1.12.0)")
insts = doc.get("Installers")
sha = insts[0].get("InstallerSha256") if isinstance(insts, list) and len(insts) == 1 and isinstance(insts[0], dict) else None
if not isinstance(sha, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", sha): raise SystemExit("Invalid InstallerSha256")
entries = doc.get("AppsAndFeaturesEntries")
if entries is not None:
    if not isinstance(entries, list) or not all(isinstance(e, dict) for e in entries):
        raise SystemExit("AppsAndFeaturesEntries must be a list of mappings")
    for e in entries:
        if e.get("DisplayVersion") == pkg_ver:
            raise SystemExit(f"Redundant AppsAndFeaturesEntries.DisplayVersion matches PackageVersion ({pkg_ver})")
PY
}

verify_artifacts() {
    local dir="$1"
    [[ -d "$dir" ]] || fail_leak "Artifacts directory not found: $dir"
    dir="$(cd "$dir" && pwd)"
    local work
    work="$(mktemp -d)"
    TEMP_DIRS+=("$work")

    local found=0
    shopt -s nullglob
    local pkg
    for pkg in "$dir"/*.pkg.tar.zst; do
        found=1
        echo "[verify] Checking Arch package $(basename "$pkg")"
        tar --zstd -tf "$pkg" > "$work/arch.list"
        check_filelist "$(basename "$pkg")" "$work/arch.list"
        tar --zstd -xOf "$pkg" usr/share/applications/ghostty-union.desktop > "$work/arch.desktop" \
            || fail_leak "Missing usr/share/applications/ghostty-union.desktop in $(basename "$pkg")"
        check_desktop_content "$(basename "$pkg"):ghostty-union.desktop" "$work/arch.desktop"
    done

    for pkg in "$dir"/*.deb; do
        found=1
        echo "[verify] Checking Debian package $(basename "$pkg")"
        command -v dpkg-deb >/dev/null 2>&1 || fail_leak "dpkg-deb required to verify $(basename "$pkg")"
        dpkg-deb --contents "$pkg" | awk '{print $6}' | sed 's|^\./||' > "$work/deb.list"
        check_filelist "$(basename "$pkg")" "$work/deb.list"
        grep -q '^usr/lib/ghostty-union/libghostty-vt\.so\.1' "$work/deb.list" \
            || fail_leak "Missing private libghostty-vt.so.1 in $(basename "$pkg")"
        if dpkg-deb --field "$pkg" Depends | grep -qi 'ksysguard'; then
            fail_leak "Unexpected libksysguard dependency in $(basename "$pkg")"
        fi
        mkdir -p "$work/deb-x"
        dpkg-deb --fsys-tarfile "$pkg" | tar -xOf - ./usr/share/applications/ghostty-union.desktop > "$work/deb.desktop" \
            || fail_leak "Missing desktop entry in $(basename "$pkg")"
        check_desktop_content "$(basename "$pkg"):ghostty-union.desktop" "$work/deb.desktop"
    done

    for pkg in "$dir"/*.rpm; do
        found=1
        echo "[verify] Checking RPM package $(basename "$pkg")"
        if command -v rpm >/dev/null 2>&1; then
            rpm -qlp "$pkg" > "$work/rpm.list"
            check_filelist "$(basename "$pkg")" "$work/rpm.list"
            grep -q '/lib64/ghostty-union/libghostty-vt\.so\.1' "$work/rpm.list" \
                || fail_leak "Missing private libghostty-vt.so.1 in $(basename "$pkg")"
            if rpm -qp --provides "$pkg" | grep -q 'libghostty-vt\.so\.1'; then
                fail_leak "Private libghostty-vt.so.1 leaked into RPM Provides in $(basename "$pkg")"
            fi
            if rpm -qp --requires "$pkg" | grep -qE 'libghostty-vt\.so\.1|ksysguard'; then
                fail_leak "Forbidden RPM Requires (libghostty-vt or ksysguard) in $(basename "$pkg")"
            fi
            rpm2cpio "$pkg" | cpio -i --to-stdout './usr/share/applications/ghostty-union.desktop' > "$work/rpm.desktop" 2>/dev/null \
                || fail_leak "Missing desktop entry in $(basename "$pkg")"
            check_desktop_content "$(basename "$pkg"):ghostty-union.desktop" "$work/rpm.desktop"
        else
            docker run --rm -v "$dir:/pkgs:ro" fedora:41 bash -euo pipefail -c '
                p="/pkgs/$1"
                rpm -qlp "$p" > /tmp/rpm.list
                if grep -qE "(^|/)(ghostty-union-update|home/|tmp/|__w/|github/workspace/|usr/local/|var/tmp/)" /tmp/rpm.list; then
                    echo "packaging.desktop.host_path_leak_guard: Forbidden path in $p" >&2; exit 1
                fi
                grep -q "/lib64/ghostty-union/libghostty-vt\.so\.1" /tmp/rpm.list
                prov="$(rpm -qp --provides "$p")"
                req="$(rpm -qp --requires "$p")"
                if grep -q "libghostty-vt\.so\.1" <<<"$prov"; then
                    echo "packaging.desktop.host_path_leak_guard: Private libghostty-vt.so.1 leaked into Provides in $p" >&2; exit 1
                fi
                if grep -qE "libghostty-vt\.so\.1|ksysguard" <<<"$req"; then
                    echo "packaging.desktop.host_path_leak_guard: Forbidden Requires in $p" >&2; exit 1
                fi
                command -v cpio >/dev/null 2>&1 || dnf install -y -q cpio >/dev/null
                rpm2cpio "$p" | cpio -i --to-stdout "./usr/share/applications/ghostty-union.desktop" > /tmp/rpm.desktop 2>/dev/null
                if grep -qE "/home/|/tmp/|/__w/|/github/workspace/|/usr/local/|/var/tmp/|/build\b|\$DESTDIR|@GHOSTTY_UNION_|ghostty-union-update" /tmp/rpm.desktop; then
                    echo "packaging.desktop.host_path_leak_guard: Forbidden token in desktop entry of $p" >&2; exit 1
                fi
                grep -qx "TryExec=ghostty-union" /tmp/rpm.desktop
                exec_lines="$(grep "^Exec=" /tmp/rpm.desktop || true)"
                icon_lines="$(grep "^Icon=" /tmp/rpm.desktop || true)"
                test -n "$exec_lines" && test -n "$icon_lines"
                if grep -qv "^Exec=ghostty-union$" <<<"$exec_lines"; then
                    echo "packaging.desktop.host_path_leak_guard: Non-packaged Exec= in $p" >&2; exit 1
                fi
                if grep -qv "^Icon=ghostty-union$" <<<"$icon_lines"; then
                    echo "packaging.desktop.host_path_leak_guard: Non-packaged Icon= in $p" >&2; exit 1
                fi
            ' _ "$(basename "$pkg")" || fail_leak "RPM inspection failed for $(basename "$pkg")"
        fi
    done
    shopt -u nullglob
    [[ "$found" -eq 1 ]] || fail_leak "No Linux package artifacts found in $dir"
}

verify_repo_signatures() {
    local repo="$1"
    [[ -d "$repo" ]] || fail_sig "Repo directory not found: $repo"
    repo="$(cd "$repo" && pwd)"
    [[ -f "$repo/ghostty-union.asc" && ! -L "$repo/ghostty-union.asc" ]] || fail_sig "Missing or symlinked $repo/ghostty-union.asc"

    local gpghome
    gpghome="$(mktemp -d)"
    chmod 700 "$gpghome"
    TEMP_GPGHOMES+=("$gpghome")
    TEMP_DIRS+=("$gpghome")

    gpg --homedir "$gpghome" --batch --quiet --import "$repo/ghostty-union.asc" \
        || fail_sig "Failed to import public key $repo/ghostty-union.asc"

    local checked_repos=0
    if [[ -d "$repo/pacman" ]]; then
        checked_repos=1
        [[ -z "$(find "$repo/pacman" -type l)" ]] || fail_sig "Symlinks found inside $repo/pacman"
        cmp -s "$repo/ghostty-union.asc" "$repo/pacman/ghostty-union.asc" \
            || fail_sig "pacman/ghostty-union.asc differs from root ghostty-union.asc"
        local f
        for f in ghostty-union.db ghostty-union.files ghostty-union.db.tar.gz ghostty-union.files.tar.gz; do
            [[ -f "$repo/pacman/$f" && -f "$repo/pacman/${f}.sig" ]] || fail_sig "Missing pacman file or .sig: $f"
            gpg --homedir "$gpghome" --batch --verify "$repo/pacman/${f}.sig" "$repo/pacman/$f" \
                || fail_sig "Invalid pacman signature: ${f}.sig"
        done
        shopt -s nullglob
        local pkg
        for pkg in "$repo/pacman"/*.pkg.tar.zst; do
            [[ -f "${pkg}.sig" ]] || fail_sig "Missing package signature: ${pkg}.sig"
            gpg --homedir "$gpghome" --batch --verify "${pkg}.sig" "$pkg" \
                || fail_sig "Invalid package signature: ${pkg}.sig"
        done
        shopt -u nullglob
    fi

    if [[ -d "$repo/apt" ]]; then
        checked_repos=1
        [[ -f "$repo/apt/ghostty-union.gpg" ]] || fail_sig "Missing binary keyring $repo/apt/ghostty-union.gpg"
        local expected_gpg="$gpghome/expected.gpg"
        gpg --homedir "$gpghome" --batch --yes --export > "$expected_gpg"
        cmp -s "$expected_gpg" "$repo/apt/ghostty-union.gpg" \
            || fail_sig "apt/ghostty-union.gpg does not match root ghostty-union.asc"
        [[ -f "$repo/apt/dists/stable/Release" && -f "$repo/apt/dists/stable/Release.gpg" && -f "$repo/apt/dists/stable/InRelease" ]] \
            || fail_sig "Missing APT Release / Release.gpg / InRelease"
        gpg --homedir "$gpghome" --batch --verify "$repo/apt/dists/stable/Release.gpg" "$repo/apt/dists/stable/Release" \
            || fail_sig "Invalid APT Release.gpg"
        gpg --homedir "$gpghome" --batch --verify "$repo/apt/dists/stable/InRelease" \
            || fail_sig "Invalid APT InRelease"
    fi

    if [[ -d "$repo/rpm" ]]; then
        checked_repos=1
        [[ -f "$repo/rpm/ghostty-union.asc" && -f "$repo/rpm/repodata/repomd.xml" && -f "$repo/rpm/repodata/repomd.xml.asc" ]] \
            || fail_sig "Missing RPM repomd.xml or repomd.xml.asc"
        cmp -s "$repo/ghostty-union.asc" "$repo/rpm/ghostty-union.asc" \
            || fail_sig "rpm/ghostty-union.asc differs from root ghostty-union.asc"
        gpg --homedir "$gpghome" --batch --verify "$repo/rpm/repodata/repomd.xml.asc" "$repo/rpm/repodata/repomd.xml" \
            || fail_sig "Invalid RPM repomd.xml.asc"
    fi

    if [[ "$CHECKSUMS_ONLY" -eq 0 ]]; then
        [[ "$checked_repos" -eq 1 ]] || fail_sig "No pacman/, apt/, or rpm/ subdirectories found in $repo"
    fi

    if [[ "$REQUIRE_CHECKSUMS" -eq 1 && ( -z "$ARTIFACTS_DIR" || ! -f "$ARTIFACTS_DIR/SHA256SUMS" || ! -f "$ARTIFACTS_DIR/SHA256SUMS.asc" ) ]]; then
        fail_sig "Required SHA256SUMS or SHA256SUMS.asc missing in ${ARTIFACTS_DIR:-<unset>}"
    fi
    if [[ -n "$ARTIFACTS_DIR" && -f "$ARTIFACTS_DIR/SHA256SUMS" ]]; then
        [[ ! -L "$ARTIFACTS_DIR/SHA256SUMS" && ! -L "$ARTIFACTS_DIR/SHA256SUMS.asc" ]] \
            || fail_sig "Refusing symlinked SHA256SUMS or SHA256SUMS.asc file"
        [[ -f "$ARTIFACTS_DIR/SHA256SUMS.asc" ]] || fail_sig "Missing SHA256SUMS.asc"
        gpg --homedir "$gpghome" --batch --verify "$ARTIFACTS_DIR/SHA256SUMS.asc" "$ARTIFACTS_DIR/SHA256SUMS" \
            || fail_sig "Invalid SHA256SUMS.asc"
        if [[ -e "$ARTIFACTS_DIR/AndrewK4758.GhosttyUnion.installer.yaml" || -L "$ARTIFACTS_DIR/AndrewK4758.GhosttyUnion.installer.yaml" ]]; then
            check_winget_manifest "$ARTIFACTS_DIR/AndrewK4758.GhosttyUnion.installer.yaml"
        fi
        python3 - "$ARTIFACTS_DIR" <<'PY' || fail_sig "SHA256SUMS path or Windows installer parity check failed"
import pathlib, re, sys, yaml
ALLOWED_TAGS = {"tag:yaml.org,2002:map": yaml.MappingNode, "tag:yaml.org,2002:seq": yaml.SequenceNode, "tag:yaml.org,2002:str": yaml.ScalarNode}
class StrictLoader(yaml.SafeLoader):
    def compose_node(self, parent, index):
        ev = self.peek_event()
        if isinstance(ev, yaml.AliasEvent) or getattr(ev, "anchor", None) is not None: raise SystemExit("YAML anchors/aliases forbidden")
        node = super().compose_node(parent, index)
        if node is None or node.tag not in ALLOWED_TAGS or not isinstance(node, ALLOWED_TAGS[node.tag]): raise SystemExit("Forbidden YAML tag or node shape")
        return node
    def construct_mapping(self, node, deep=False):
        if not isinstance(node, yaml.MappingNode): raise SystemExit("Expected mapping node")
        out = {}
        for kn, vn in node.value:
            k = self.construct_object(kn, deep=True)
            if not isinstance(k, str) or k == "<<" or k in out: raise SystemExit(f"Invalid/duplicate key ({type(k).__name__})")
            out[k] = self.construct_object(vn, deep=True)
        return out
adir = pathlib.Path(sys.argv[1])
if (adir / "ghostty-union.exe").is_symlink() or (adir / "ghostty-union.exe").exists(): raise SystemExit("Unexpected ghostty-union.exe")
sums = {}
for raw in (adir / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
    m = re.fullmatch(r"([0-9a-fA-F]{64})  ([^/\s]+)", raw)
    if not m or m.group(2) in (".", "..") or m.group(2) in sums or (adir / m.group(2)).is_symlink(): raise SystemExit(f"Bad SHA256SUMS entry: {raw!r}")
    sums[m.group(2)] = m.group(1).lower()
inst_yaml = adir / "AndrewK4758.GhosttyUnion.installer.yaml"
if inst_yaml.is_symlink(): raise SystemExit("Refusing symlinked winget installer manifest")
if inst_yaml.is_file():
    if inst_yaml.name not in sums: raise SystemExit("winget installer manifest missing from SHA256SUMS")
    try: doc = yaml.load(inst_yaml.read_text(encoding="utf-8"), Loader=StrictLoader)
    except (yaml.YAMLError, RecursionError, UnicodeDecodeError, ValueError, KeyError, IndexError): raise SystemExit("Invalid winget YAML")
    insts = doc.get("Installers") if isinstance(doc, dict) else None
    sha = insts[0].get("InstallerSha256") if isinstance(insts, list) and len(insts) == 1 and isinstance(insts[0], dict) else None
    setups = [k for k in sums if re.fullmatch(r"ghostty-union-[0-9]+\.[0-9]+\.[0-9]+-windows-x64-setup\.exe", k)]
    if not isinstance(sha, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", sha) or len(setups) != 1 or sums[setups[0]] != sha.lower(): raise SystemExit("InstallerSha256 mismatch")
PY
        (cd "$ARTIFACTS_DIR" && sha256sum -c SHA256SUMS) || fail_sig "SHA256SUMS checksum mismatch"
    fi
    echo "[verify] All GPG signatures and metadata verified cleanly."
}

run_container_smoke() {
    local repo="$1"
    [[ -d "$repo" ]] || fail_sig "Repo directory not found: $repo"
    repo="$(cd "$repo" && pwd)"
    command -v docker >/dev/null 2>&1 || fail_sig "docker is required for --container-smoke"

    if [[ -d "$repo/pacman" ]]; then
        echo "[smoke] Arch pacman signed repo install..."
        docker run --rm -v "$repo:/repo:ro" archlinux:base-devel bash -euo pipefail -c '
            pacman-key --init >/dev/null 2>&1
            pacman-key --add /repo/pacman/ghostty-union.asc
            KEY_FP="$(gpg --show-keys --with-colons /repo/pacman/ghostty-union.asc | awk -F: "\$1 == \"fpr\" { print \$10; exit }")"
            pacman-key --lsign-key "$KEY_FP" >/dev/null
            printf "\n[ghostty-union]\nSigLevel = Required DatabaseRequired\nServer = file:///repo/pacman\n" >> /etc/pacman.conf
            pacman -Sy --noconfirm ghostty-union
            test ! -e /usr/bin/ghostty-union-update
            if readelf -d /usr/bin/ghostty-union | grep -qi ksysguard; then
                echo "Unexpected ksysguard DT_NEEDED" >&2; exit 1
            fi
            ldd_out="$(ldd /usr/bin/ghostty-union)"
            if grep -q "not found" <<<"$ldd_out"; then
                echo "$ldd_out" >&2; exit 1
            fi
            QT_QPA_PLATFORM=offscreen /usr/bin/ghostty-union --version
        ' || fail_sig "Arch pacman container smoke test failed"
    fi

    if [[ -d "$repo/apt" ]]; then
        echo "[smoke] Debian trixie signed APT repo install..."
        docker run --rm -v "$repo:/repo:ro" debian:trixie bash -euo pipefail -c '
            install -d /usr/share/keyrings
            cp /repo/apt/ghostty-union.gpg /usr/share/keyrings/ghostty-union.gpg
            cat > /etc/apt/sources.list.d/ghostty-union.sources <<SRC
Types: deb
URIs: file:///repo/apt
Suites: stable
Components: main
Architectures: amd64
Signed-By: /usr/share/keyrings/ghostty-union.gpg
SRC
            apt-get update
            DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends ghostty-union binutils
            test ! -e /usr/bin/ghostty-union-update
            readelf -d /usr/bin/ghostty-union | grep -q "lib/ghostty-union"
            ldd_out="$(ldd /usr/bin/ghostty-union)"
            if grep -q "not found" <<<"$ldd_out"; then
                echo "$ldd_out" >&2; exit 1
            fi
            QT_QPA_PLATFORM=offscreen /usr/bin/ghostty-union --version
        ' || fail_sig "Debian APT container smoke test failed"
    fi

    if [[ -d "$repo/rpm" ]]; then
        echo "[smoke] Fedora 41 signed DNF repo install..."
        docker run --rm -v "$repo:/repo:ro" fedora:41 bash -euo pipefail -c '
            rpm --import /repo/rpm/ghostty-union.asc
            for rp in /repo/rpm/packages/*.rpm; do
                rpm_k="$(rpm -K "$rp")"
                grep -q "digests signatures OK" <<<"$rpm_k"
            done
            cat > /etc/yum.repos.d/ghostty-union.repo <<REPO
[ghostty-union]
name=Ghostty Union
baseurl=file:///repo/rpm
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=file:///repo/rpm/ghostty-union.asc
REPO
            dnf install -y ghostty-union binutils
            test ! -e /usr/bin/ghostty-union-update
            readelf -d /usr/bin/ghostty-union | grep -q "ghostty-union"
            ldd_out="$(ldd /usr/bin/ghostty-union)"
            if grep -q "not found" <<<"$ldd_out"; then
                echo "$ldd_out" >&2; exit 1
            fi
            QT_QPA_PLATFORM=offscreen /usr/bin/ghostty-union --version
        ' || fail_sig "Fedora DNF container smoke test failed"
    fi
    echo "[smoke] All container smoke tests passed."
}

if [[ -n "$CHECK_DESKTOP" ]]; then
    [[ -f "$CHECK_DESKTOP" ]] || fail_leak "Desktop file not found: $CHECK_DESKTOP"
    check_desktop_content "$CHECK_DESKTOP" "$CHECK_DESKTOP"
fi
if [[ -n "$CHECK_WINGET_MANIFEST" ]]; then
    check_winget_manifest "$CHECK_WINGET_MANIFEST"
fi
if [[ "$REQUIRE_CHECKSUMS" -eq 1 && -z "$REPO_DIR" ]]; then fail_sig "--require-checksums requires --repo-dir containing ghostty-union.asc"; fi
if [[ "$CHECKSUMS_ONLY" -eq 1 ]]; then
    REQUIRE_CHECKSUMS=1
    if [[ -z "$REPO_DIR" || -z "$ARTIFACTS_DIR" ]]; then fail_sig "--checksums-only requires --repo-dir and --artifacts-dir"; fi
fi
if [[ -n "$ARTIFACTS_DIR" && "$CHECKSUMS_ONLY" -eq 0 ]]; then verify_artifacts "$ARTIFACTS_DIR"; fi
if [[ -n "$REPO_DIR" ]]; then verify_repo_signatures "$REPO_DIR"; fi
if [[ "$CONTAINER_SMOKE" -eq 1 ]]; then
    [[ -n "$REPO_DIR" ]] || fail_sig "--container-smoke requires --repo-dir"
    run_container_smoke "$REPO_DIR"
fi
