#!/usr/bin/env bash
# Automated Google Play Store compliance verifier for Ghostty Union Android .aab / .apk builds.
set -euo pipefail

EXPECTED_APP_ID="io.github.andrewk4758.ghosttyunion"
MIN_SDK_FLOOR=26
TARGET_SDK_FLOOR=36
EXPECTED_ABIS=("arm64-v8a" "x86_64")
REQUIRED_SOS=("libghostty-vt.so" "libghostty_union_jni.so")

usage() {
    cat >&2 <<'EOF'
Usage: check-play-compliance.sh <artifact.aab|artifact.apk> [--apk <artifact.apk>] [--mapping <mapping.txt>]
EOF
    exit 2
}

AAB_PATH=""
APK_PATH=""
MAPPING_PATH=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --apk) [[ $# -ge 2 ]] || usage; APK_PATH="$2"; shift 2 ;;
        --mapping) [[ $# -ge 2 ]] || usage; MAPPING_PATH="$2"; shift 2 ;;
        -h|--help) usage ;;
        -*) echo "Error: unknown option '$1'" >&2; usage ;;
        *.aab) [[ -z "$AAB_PATH" ]] || { echo "Error: multiple .aab args" >&2; exit 2; }; AAB_PATH="$1"; shift ;;
        *.apk) [[ -z "$APK_PATH" ]] || { echo "Error: multiple .apk args" >&2; exit 2; }; APK_PATH="$1"; shift ;;
        *) echo "Error: expected .aab or .apk, got '$1'" >&2; exit 2 ;;
    esac
done
[[ -n "$AAB_PATH" || -n "$APK_PATH" ]] || usage

for tool in python3 unzip readelf; do
    command -v "$tool" >/dev/null 2>&1 || { echo "Error: '$tool' not found in PATH" >&2; exit 1; }
done

find_aapt2() {
    if command -v aapt2 >/dev/null 2>&1; then command -v aapt2; return 0; fi
    local sdk="${ANDROID_HOME:-$HOME/Android/Sdk}" cand=""
    if [[ -d "$sdk/build-tools" ]]; then
        cand="$(find "$sdk/build-tools" -maxdepth 2 -name aapt2 -type f 2>/dev/null | sort -V | tail -n 1 || true)"
    fi
    [[ -n "$cand" && -x "$cand" ]] && printf '%s\n' "$cand"
}

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT
FAILS=0
pass() { printf '  [PASS] %s\n' "$1"; }
fail() { printf '  [FAIL] %s\n' "$1" >&2; FAILS=$((FAILS + 1)); }

check_so_alignment() {
    local archive="$1" lib_prefix="$2" label="$3"
    local extract_dir="$WORK_DIR/so_${label}"
    mkdir -p "$extract_dir"
    unzip -q "$archive" "${lib_prefix}/*" -d "$extract_dir" 2>/dev/null || true

    local total_so=0 bad_so=0
    for abi in "${EXPECTED_ABIS[@]}"; do
        local abi_dir="$extract_dir/${lib_prefix}/${abi}"
        if [[ ! -d "$abi_dir" ]]; then
            fail "$label: missing ABI directory ${lib_prefix}/${abi}"
            continue
        fi
        for req_so in "${REQUIRED_SOS[@]}"; do
            [[ -f "$abi_dir/$req_so" ]] || fail "$label: missing ${lib_prefix}/${abi}/${req_so}"
        done
        while IFS= read -r -d '' so_file; do
            total_so=$((total_so + 1))
            local rel="${so_file#$extract_dir/}" load_count
            load_count="$(readelf -lW "$so_file" | awk '/^[[:space:]]*LOAD/ { c++ } END { print c + 0 }')"
            if [[ "$load_count" -eq 0 ]]; then
                fail "$label: $rel has zero PT_LOAD segments"
                bad_so=$((bad_so + 1))
            elif ! readelf -lW "$so_file" | awk '/^[[:space:]]*LOAD/ { if ($NF != "0x4000") exit 1 }'; then
                local aligns
                aligns="$(readelf -lW "$so_file" | awk '/^[[:space:]]*LOAD/ { printf "%s ", $NF }')"
                fail "$label: $rel has non-16KB PT_LOAD alignment ($aligns)"
                bad_so=$((bad_so + 1))
            fi
        done < <(find "$abi_dir" -maxdepth 1 -name '*.so' -type f -print0 | sort -z)
    done

    if [[ "$total_so" -gt 0 && "$bad_so" -eq 0 ]]; then
        pass "$label: all $total_so native .so libraries (arm64-v8a & x86_64) are 0x4000 (16 KB) aligned"
    elif [[ "$total_so" -eq 0 ]]; then
        fail "$label: no .so libraries found under ${lib_prefix}/"
    fi
}

inspect_archive_python() {
    local mode="$1" archive="$2" xmltree="${3:-}"
    python3 - "$mode" "$archive" "$EXPECTED_APP_ID" "$MIN_SDK_FLOOR" "$TARGET_SDK_FLOOR" "$xmltree" <<'PY'
import re, sys, zipfile

mode, archive, exp_id, min_floor, target_floor, xmltree = sys.argv[1:7]
min_floor, target_floor = int(min_floor), int(target_floor)
label = mode.upper()
errors = []

def read_varint(buf, i):
    shift = val = 0
    while True:
        b = buf[i]; i += 1
        val |= (b & 0x7F) << shift
        if not (b & 0x80): return val, i
        shift += 7

def parse_fields(buf):
    i, out, n = 0, [], len(buf)
    while i < n:
        tag, i = read_varint(buf, i)
        fn, wt = tag >> 3, tag & 7
        if wt == 0: v, i = read_varint(buf, i)
        elif wt == 1: v = buf[i:i+8]; i += 8
        elif wt == 2: ln, i = read_varint(buf, i); v = buf[i:i+ln]; i += ln
        elif wt == 5: v = buf[i:i+4]; i += 4
        else: raise ValueError(f"unsupported protobuf wire type {wt}")
        out.append((fn, wt, v))
    return out

def decode_item(buf):
    for fn, wt, v in parse_fields(buf):
        if fn in (2, 3) and wt == 2:
            for sfn, swt, sv in parse_fields(v):
                if sfn == 1 and swt == 2: return sv.decode("utf-8", "replace")
        elif fn == 7 and wt == 2:
            for pfn, pwt, pv in parse_fields(v):
                if pfn == 6 and pwt == 0: return pv if pv < (1 << 31) else pv - (1 << 32)
                if pfn == 7 and pwt == 0: return pv
                if pfn in (8, 9) and pwt == 0: return bool(pv)
    return None

def decode_elem(buf):
    name, attrs, children = "", {}, []
    for fn, wt, v in parse_fields(buf):
        if fn == 3 and wt == 2: name = v.decode("utf-8")
        elif fn == 4 and wt == 2:
            ans = aname = aval = ""; cval = None
            for afn, awt, av in parse_fields(v):
                if afn == 1 and awt == 2: ans = av.decode("utf-8")
                elif afn == 2 and awt == 2: aname = av.decode("utf-8")
                elif afn == 3 and awt == 2: aval = av.decode("utf-8")
                elif afn == 5 and awt == 2: cval = decode_item(av)
            key = f"android:{aname}" if ans.endswith("/android") else aname
            attrs[key] = aval if aval != "" else cval
        elif fn == 5 and wt == 2:
            for cfn, cwt, cv in parse_fields(v):
                if cfn == 1 and cwt == 2: children.append(decode_elem(cv))
    return {"tag": name, "attrs": attrs, "children": children}

def is_false(val):
    return val in (False, "false", "0", "0x0") or str(val).endswith(")0x0")

with zipfile.ZipFile(archive) as zf:
    if mode == "aab":
        raw = zf.read("base/manifest/AndroidManifest.xml")
        root = [decode_elem(v) for fn, wt, v in parse_fields(raw) if fn == 1 and wt == 2][0]
        uses_sdk = next((c["attrs"] for c in root["children"] if c["tag"] == "uses-sdk"), {})
        app = next((c["attrs"] for c in root["children"] if c["tag"] == "application"), {})
        pkg = root["attrs"].get("package", "")
        min_sdk = int(str(uses_sdk.get("android:minSdkVersion")), 0) if uses_sdk.get("android:minSdkVersion") is not None else None
        target_sdk = int(str(uses_sdk.get("android:targetSdkVersion")), 0) if uses_sdk.get("android:targetSdkVersion") is not None else None
        debuggable = app.get("android:debuggable")
        cleartext = app.get("android:usesCleartextTraffic")
        allow_backup = app.get("android:allowBackup")
        perms = [c["attrs"].get("android:name", "") for c in root["children"] if c["tag"] == "uses-permission"]
        font_prefix = "base/assets/fonts"

        for abi in ("arm64-v8a", "x86_64"):
            pfx = f"BUNDLE-METADATA/com.android.tools.build.debugsymbols/{abi}/"
            syms = [i for i in zf.infolist() if i.filename.startswith(pfx) and i.file_size > 0]
            if syms:
                print(f"  [PASS] AAB: native debug symbols present for {abi} ({len(syms)} file(s))")
            else:
                errors.append(f"missing {pfx} debug symbol entries")
        try:
            msize = zf.getinfo("BUNDLE-METADATA/com.android.tools.build.obfuscation/proguard.map").file_size
        except KeyError:
            msize = -1
        if msize > 0:
            print(f"  [PASS] AAB: R8 proguard.map present in BUNDLE-METADATA ({msize} bytes)")
        else:
            errors.append("missing or empty BUNDLE-METADATA/com.android.tools.build.obfuscation/proguard.map")
    else:
        pkg, min_sdk, target_sdk = "", None, None
        debuggable = cleartext = allow_backup = None
        perms, section, sec_indent = [], None, -1
        for line in xmltree.splitlines():
            indent, s = len(line) - len(line.lstrip(" ")), line.strip()
            if s.startswith("E: "):
                if indent <= sec_indent: section = None
                tag = s.split()[1]
                if tag in ("manifest", "uses-sdk", "uses-permission", "application"):
                    section, sec_indent = tag, indent
                elif section == "application" and indent > sec_indent:
                    section = "application-child"
                continue
            if not s.startswith("A: "): continue
            if section == "manifest":
                m = re.search(r'package="([^"]+)"', s)
                if m: pkg = m.group(1)
            elif section == "uses-sdk":
                m = re.search(r':minSdkVersion\([^)]*\)=([0-9xa-fA-F]+)', s)
                if m: min_sdk = int(m.group(1), 0)
                m = re.search(r':targetSdkVersion\([^)]*\)=([0-9xa-fA-F]+)', s)
                if m: target_sdk = int(m.group(1), 0)
            elif section == "uses-permission":
                m = re.search(r':name\([^)]*\)="([^"]+)"', s)
                if m: perms.append(m.group(1))
            elif section == "application":
                for attr, key in (("debuggable", "d"), ("usesCleartextTraffic", "c"), ("allowBackup", "b")):
                    m = re.search(rf':{attr}\([^)]*\)=(\S+)', s)
                    if m:
                        if key == "d": debuggable = m.group(1)
                        elif key == "c": cleartext = m.group(1)
                        else: allow_backup = m.group(1)
        font_prefix = "assets/fonts"

    for font in ("FiraCodeNerdFontMono-Regular.ttf", "FiraCodeNerdFontMono-Bold.ttf"):
        entry = f"{font_prefix}/{font}"
        try:
            fsize = zf.getinfo(entry).file_size
        except KeyError:
            fsize = -1
        if fsize <= 0:
            errors.append(f"missing or empty font asset {entry}")
    if not any("font asset" in e for e in errors):
        print(f"  [PASS] {label}: bundled FiraCode Nerd Font Mono Regular & Bold present under {font_prefix}/")

if pkg != exp_id:
    errors.append(f"applicationId '{pkg}' != expected '{exp_id}'")
if min_sdk is None or min_sdk < min_floor:
    errors.append(f"minSdk '{min_sdk}' < required {min_floor}")
if target_sdk is None or target_sdk < target_floor:
    errors.append(f"targetSdk '{target_sdk}' < required {target_floor}")
if debuggable is not None and not is_false(debuggable):
    errors.append(f"release artifact must not be debuggable (found android:debuggable={debuggable!r})")
if not is_false(cleartext):
    errors.append(f"android:usesCleartextTraffic must be false (found {cleartext!r})")
if not is_false(allow_backup):
    errors.append(f"android:allowBackup must be false (found {allow_backup!r})")

req_perms = {
    "android.permission.INTERNET",
    "android.permission.ACCESS_NETWORK_STATE",
    "android.permission.CAMERA",
    "android.permission.POST_NOTIFICATIONS",
}
opt_perms = {f"{exp_id}.DYNAMIC_RECEIVER_NOT_EXPORTED_PERMISSION"}
actual_perms = set(perms)
if req_perms - actual_perms:
    errors.append(f"missing expected permissions: {sorted(req_perms - actual_perms)}")
if actual_perms - (req_perms | opt_perms):
    errors.append(f"unexpected merged permissions: {sorted(actual_perms - (req_perms | opt_perms))}")

if errors:
    for err in errors:
        print(f"  [FAIL] {label}: {err}", file=sys.stderr)
    sys.exit(1)

print(
    f"  [PASS] {label}: manifest verified (id={pkg}, minSdk={min_sdk}, targetSdk={target_sdk}, "
    f"debuggable=false, cleartext=false, allowBackup=false, perms={sorted(actual_perms)})"
)
PY
}

if [[ -n "$AAB_PATH" ]]; then
    echo "[play-compliance] Inspecting AAB: $AAB_PATH"
    if [[ ! -f "$AAB_PATH" ]]; then
        fail "AAB: file not found: $AAB_PATH"
    else
        inspect_archive_python "aab" "$AAB_PATH" || FAILS=$((FAILS + 1))
        check_so_alignment "$AAB_PATH" "base/lib" "AAB"
    fi
fi

if [[ -n "$APK_PATH" ]]; then
    echo "[play-compliance] Inspecting APK: $APK_PATH"
    if [[ ! -f "$APK_PATH" ]]; then
        fail "APK: file not found: $APK_PATH"
    elif ! AAPT2_BIN="$(find_aapt2)"; then
        fail "APK: aapt2 not found in PATH or \$ANDROID_HOME/build-tools"
    else
        XMLTREE="$("$AAPT2_BIN" dump xmltree "$APK_PATH" --file AndroidManifest.xml)"
        inspect_archive_python "apk" "$APK_PATH" "$XMLTREE" || FAILS=$((FAILS + 1))
        check_so_alignment "$APK_PATH" "lib" "APK"
    fi
fi

if [[ -n "$MAPPING_PATH" ]]; then
    if [[ -s "$MAPPING_PATH" ]]; then
        pass "R8 mapping file verified non-empty: $MAPPING_PATH ($(wc -c < "$MAPPING_PATH") bytes)"
    else
        fail "R8 mapping file missing or empty: $MAPPING_PATH"
    fi
fi

if [[ "$FAILS" -gt 0 ]]; then
    echo "[play-compliance] FAILED with $FAILS error(s)." >&2
    exit 1
fi
echo "[play-compliance] ALL CHECKS PASSED."
