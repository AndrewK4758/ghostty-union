# Desktop-to-Mobile Session Handoff

Ghostty Union includes an opt-in desktop-to-mobile session handoff stack that lets you continue live desktop terminal sessions from an Android companion app over a zero-knowledge end-to-end encrypted relay. Packaged builds can disable the entire handoff stack and its `libsodium` dependency with `-DGHOSTTY_UNION_PACKAGED=ON`.

## Architecture

```text
ghostty-union (Qt6 desktop)
  <-- local IPC socket / named pipe (0x80..0x86 control + 0x01..0x0F data) -->
ghostty-uniond (persistent C++20 session daemon, PTY owner)
  <-- wss:// Noise_XX / Noise_IK ciphertext (0x01..0x0F only) -->
ghostty-union-relay (stateless blind WebSocket relay)
  <-- wss:// Noise_XX / Noise_IK ciphertext (0x01..0x0F only) -->
mobile/android/ (Kotlin/Compose + JNI libghostty-vt companion app)
```

- **Zero-knowledge relay:** The relay authenticates clients with a shared admission key (`Authorization: Bearer <hex64>`), binds rooms to `SHA-256(X-Room-Token)`, and forwards opaque binary WebSocket frames between the `host` and `client` slots without decryption keys or plaintext visibility.
- **Cryptographic sessions:** Initial QR pairing uses `Noise_XX_25519_ChaChaPoly_BLAKE2b`, pinning the daemon's static X25519 public key from the pairing URI. Subsequent reconnects use `Noise_IK_25519_ChaChaPoly_BLAKE2b` against the stored device identity.
- **Single-active-writer lease:** Each pane tracks one lease holder (`None`, `Desktop`, or `Mobile`) to prevent interleaved writes from desktop and phone simultaneously. Acquiring a mobile lease resizes the daemon PTY to match the phone screen; pulling a pane back returns input control to desktop.
- **Wi-Fi / cellular roaming & epoch overlap:** Rooms rotate on a `3300`-second epoch schedule with `RotatePrepare` sent `60` seconds before each boundary and skew-window tolerance during transition. When a device reconnects on a new network for an occupied role, the relay closes only the stale socket with WebSocket close code `4001` (`role_replaced`) without disconnecting the peer.
- **Delta replay & snapshot fallback:** The daemon retains a `4 MiB` per-pane sequence ring buffer for fast raw or `zlib`-compressed delta replay (`PaneDelta`). When a client falls behind the ring buffer, switches back to a pane without recent state, or hits a decode gap, the daemon streams a chunked snapshot (`PaneSnapshotBegin` / `Chunk` / `End`) using either `GhosttySnapshot` binary state or `FormatterVt` VT output fallback.

## Configuration

Add the opt-in `[session]` and `[mobile]` settings to `config.toml` (see [README.md](../README.md) for OS-specific config paths):

```toml
[session]
auto_restore = true
pane_history_retention_hours = 24
daemon_enabled = true

[mobile]
relay_url = "wss://your-relay.example.com"
idle_timeout_minutes = 30
```

| Section & Key | Type / Bounds | Default | Notes |
|---|---|---|---|
| `[session].auto_restore` | bool | `true` | Restore saved window/tab layouts on launch |
| `[session].pane_history_retention_hours` | int `1..8760` | `24` | Per-pane history retention window |
| `[session].daemon_enabled` | bool | `false` | Attach panes to `ghostty-uniond` for mobile handoff |
| `[mobile].relay_url` | string (`1..2048` B) | `""` | Must use `wss://` with no query string, fragment, or userinfo |
| `[mobile].idle_timeout_minutes` | int `1..240` | `30` | Idle handoff timeout |

### Relay URL Precedence

Desktop resolves the effective relay URL in this order (rejecting remote plaintext `ws://`; loopback `ws://` is restricted to local tests):

1. `GHOSTTY_UNION_RELAY_URL` environment variable
2. `[mobile].relay_url` in `config.toml`
3. `relay.env` (`GHOSTTY_UNION_RELAY_URL`, falling back to `RELAY_URL`)

### Environment Variable Overrides

| Variable | Default | Purpose |
|---|---|---|
| `GHOSTTY_UNION_RELAY_URL` | *(unset)* | Highest-precedence `wss://` relay URL override |
| `GHOSTTY_UNION_RELAY_ENV_PATH` | `<config_dir>/relay.env` | Path to owner-only `0600` relay env file |
| `GHOSTTY_UNION_PAIRED_DEVICES_PATH` | `<config_dir>/paired-devices.json` | Path to paired device registry (`0600`) |
| `GHOSTTY_UNION_DAEMON_KEY_PATH` | `<config_dir>/daemon-identity.key` | Path to daemon static X25519 identity key (`0600`) |
| `GHOSTTY_UNION_DAEMON_SOCKET` | `$XDG_RUNTIME_DIR/ghostty-union/daemon.sock` (fallback `/tmp/gu-<uid>/daemon.sock`; Windows `\\.\pipe\ghostty-union-local`) | Override local IPC endpoint (`ghostty-uniond --socket <path>` also overrides on the daemon CLI) |

`<config_dir>` defaults to `$XDG_CONFIG_HOME/ghostty-union` (or `~/.config/ghostty-union`).

### Opt-Out Packaged Builds

OS package builds omit handoff, `libsodium`, `ghostty-uniond`, and `relay/` targets cleanly when configured with `-DGHOSTTY_UNION_PACKAGED=ON` (requiring `-DGHOSTTY_UNION_PACKAGE_MANAGER` in `{pacman, apt, rpm, homebrew, winget}`):

```bash
cmake -S . -B build-packaged -DCMAKE_BUILD_TYPE=Release \
  -DGHOSTTY_UNION_PACKAGED=ON -DGHOSTTY_UNION_PACKAGE_MANAGER=pacman
cmake --build build-packaged -j"$(nproc)"
```

Individual component flags (`-DGHOSTTY_UNION_BUILD_PROTO`, `-DGHOSTTY_UNION_BUILD_DAEMON`, `-DGHOSTTY_UNION_BUILD_RELAY`) accept `AUTO`, `ON`, or `OFF` and default to `OFF` when `GHOSTTY_UNION_PACKAGED=ON`.

## Self-Hosting the Relay (`relay/`)

See [`../relay/README.md`](../relay/README.md) and [`../relay/Dockerfile`](../relay/Dockerfile) for full operational details and limits (`256` rooms, `1 MiB + 64 B` max WebSocket frame, `4 MiB` per-connection send queue, `64 MiB` global send queue).

### Standalone Build & Container

```bash
cmake -S relay -B relay-build -DCMAKE_BUILD_TYPE=Release
cmake --build relay-build -j"$(nproc)"
ctest --test-dir relay-build --output-on-failure

docker build -f relay/Dockerfile -t ghostty-union-relay:v1 .
```

The runtime image copies a static `libsodium`-linked binary into `FROM scratch` and runs as non-root UID/GID `65532:65532` on `$PORT` (default `8080`).

### Cloud Run Deployment (Placeholders)

Generate a 32-byte admission key (`openssl rand -hex 32`), store it in Secret Manager for project `<YOUR_GCP_PROJECT_ID>`, and deploy with Secret Manager injection so the key never enters image layers or audit logs:

```bash
# 1. Create the Secret Manager secret holding the 64-char hex admission key
gcloud secrets create ghostty-union-relay-admission-key \
  --project="<YOUR_GCP_PROJECT_ID>" \
  --replication-policy="automatic"

# 2. Deploy the blind relay, binding the admission key from Secret Manager
ADMISSION_ENV="RELAY_ADMISSION_KEY"
gcloud run deploy ghostty-union-relay \
  --project="<YOUR_GCP_PROJECT_ID>" \
  --image="us-central1-docker.pkg.dev/<YOUR_GCP_PROJECT_ID>/<REPO>/ghostty-union-relay:v1" \
  --region="us-central1" \
  --cpu=1 --memory=256Mi \
  --min-instances=0 --max-instances=1 \
  --concurrency=100 --timeout=3600 \
  --allow-unauthenticated \
  --set-secrets="${ADMISSION_ENV}=ghostty-union-relay-admission-key:latest"
```

Set `RELAY_IDLE_UNMATCHED_SECONDS` (optional, default `300`, range `1..3600`) to tune unmatched-room cleanup.

### Health & Relay Endpoints

- `GET /health` (recommended on Cloud Run because GFE reserves `/healthz`) and `GET /healthz`: unauthenticated `200 OK` JSON `{"status":"ok"}`.
- `GET /v1/relay?room=<hex32>&role=<host|client>`: RFC 6455 binary WebSocket upgrade requiring `Authorization: Bearer <hex64>` (constant-time `sodium_memcmp`) and `X-Room-Token: <hex64>`.

Store desktop credentials outside version control in `~/.config/ghostty-union/relay.env` with mode `0600`, defining `GHOSTTY_UNION_RELAY_URL` (e.g. `wss://your-relay.example.com`) and `GHOSTTY_UNION_RELAY_ADMISSION_KEY` (the 64-char hex key; `RELAY_URL` and `RELAY_ADMISSION_KEY` keys are also accepted by the loader).

## QR Pairing & Workflow

1. **Pair a device:** Open the desktop top-right setup menu (or tab context menu) and choose **Pair Mobile…**. Ghostty Union displays a short-lived (`300`-second TTL) `ghostty-union://pair/v1` QR code containing the `wss://` relay URL, admission key, daemon static public key, room derivation secret, and host name.
2. **Scan from Android:** On the companion app's pairing screen, scan the QR code (CameraX + ZXing) to complete the `Noise_XX` handshake and persist the encrypted device profile in `AndroidKeyStore`.
3. **Send workspace or pane:**
   - Top-right setup menu: **Send Workspace to Mobile** automatically spawns any pending daemon-backed tabs (using safe fallback dimensions so hidden tabs never collapse to tiny PTY sizes), pushes the desktop tab layout, and starts relay handoff so the full desktop workspace appears on mobile.
   - Right-click context menu: **Send to Mobile…** / **Pull Back from Mobile** on an individual tab's active pane.
   - Top-right setup menu: **Pull Back All from Mobile** reclaims all mobile-leased panes and stops handoff.
4. **Navigate on mobile:** Open the tab-to-pane Material 3 bottom sheet, which mirrors the desktop tab order and displays each pane's running foreground program name (plus working directory basename and an `Exited` badge when a shell exits). Selecting a pane clears the previous viewport buffer, requests a clean resync, and automatically acquires the active mobile lease so you can type immediately.

## Android Companion App

The Android client lives under `mobile/android/` (Play Store `applicationId` `io.github.andrewk4758.ghosttyunion`, Gradle `namespace` `com.ghosttyunion.android`, `minSdk 26`, `targetSdk 36`, `arm64-v8a` and `x86_64`, Kotlin/Compose + C++20 JNI). See [`play-store-release.md`](play-store-release.md) for signed App Bundle (`.aab`) and GitHub Release APK builds, and [`../PRIVACY.md`](../PRIVACY.md) for the public Android privacy policy.

### Download & Install from GitHub Releases

1. **Android:** Download `ghostty-union-<version>-android.apk` and `ghostty-union-<version>-android.apk.sha256` from [`github.com/AndrewK4758/ghostty-union/releases/latest`](https://github.com/AndrewK4758/ghostty-union/releases/latest).
2. *(Optional)* Verify the download integrity: `sha256sum -c ghostty-union-<version>-android.apk.sha256`.
3. On Android, open the APK, allow **Install unknown apps** for your browser or file manager if prompted, and tap **Install**.
4. Pair with your desktop via QR code. If you previously installed a local debug build, uninstall it once before installing a release-signed APK (future release APKs upgrade cleanly in place).
5. **iOS (unsigned IPA):** Download `ghostty-union-<version>-ios-unsigned.ipa` and `ghostty-union-<version>-ios-unsigned.ipa.sha256` from the [latest GitHub Release](https://github.com/AndrewK4758/ghostty-union/releases/latest), verify with `shasum -a 256 -c ghostty-union-<version>-ios-unsigned.ipa.sha256` (or `sha256sum -c`), and sideload onto iOS 17+ with AltStore, SideStore, Sideloadly, TrollStore, or Xcode re-signing. *(The IPA includes the statically linked `libghostty-vt` + `libsodium` + `libs/proto` native bridge; TestFlight / App Store distribution requires an Apple Developer signing identity.)*

> **Idle timeout, startup standby, sleep/wake & login autostart:** When `[session].daemon_enabled = true`, `relay.env` is configured, and at least one device is paired, `ghostty-uniond` automatically enters authenticated **standby** on startup (pass `--no-auto-standby` to disable) and after reopening desktop Ghostty Union, opening zero terminal streams until a confirmed `Noise_IK` handshake wakes it. Periodic RFC 6455 WebSocket Ping/Pong keepalive (`30s` idle interval, `15s` pong timeout) plus automatic suspend/resume wall-vs-monotonic clock-jump detection (`>= 15s`) detects dead or reaped sockets promptly and reconnects cleanly on the current epoch while disconnecting stale pre-sleep direct TCP peers. Manage native login autostart (`systemd --user` on Linux, `LaunchAgent` on macOS, `HKCU\...\Run` on Windows) with `ghostty-uniond --install-autostart`, `--uninstall-autostart`, and `--autostart-status` (or via the system tray **Start Daemon at Login** toggle). After `[mobile].idle_timeout_minutes` without mobile activity, the daemon releases active mobile leases and stops streaming deltas while remaining in standby; explicitly choosing **Pull Back All from Mobile** or revoking the device closes the relay connection immediately.

### Build Native Dependencies & APK

[`../mobile/android/scripts/build-native-deps.sh`](../mobile/android/scripts/build-native-deps.sh) downloads and SHA-256-verifies Android cmdline-tools, NDK `27.2.12479018`, CMake `3.31.6`, Android 36 SDK, pinned Zig and `libghostty-vt` (from [`../packaging/libghostty-vt.env`](../packaging/libghostty-vt.env)), and static `libsodium` `1.0.22` without `sudo`:

```bash
cd mobile/android
./scripts/build-native-deps.sh
./gradlew testDebugUnitTest assembleDebug --no-daemon
```

To build and verify a release App Bundle (`.aab`) for Google Play (`./scripts/check-play-compliance.sh`), see [`play-store-release.md`](play-store-release.md).

Cross-compiled `libghostty-vt.so` libraries are linked with `-Wl,-z,max-page-size=16384` (16 KB ELF LOAD alignment verified automatically by `build-native-deps.sh`) and an unversioned `DT_SONAME` (`libghostty-vt.so`). The JNI bridge library (`libghostty_union_jni.so`) uses the same 16 KB page-size linker flag.

To run the host C++ JNI/bridge and loopback daemon-relay end-to-end tests:

```bash
cmake -S mobile/android/app/src/main/cpp -B /tmp/gu-android-host -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/gu-android-host -j"$(nproc)"
ctest --test-dir /tmp/gu-android-host --output-on-failure
```

### App Features & Font Attribution

- **Native terminal engine:** Uses `libghostty-vt` over JNI with bundled `FiraCode Nerd Font Mono` (`Regular` and `Bold`, Version 6.002 / Nerd Fonts 3.4.0), licensed under the SIL Open Font License 1.1; full attribution ships inside the APK at [`../mobile/android/app/src/main/assets/fonts/OFL-FiraCode-NerdFont.txt`](../mobile/android/app/src/main/assets/fonts/OFL-FiraCode-NerdFont.txt).
- **Keyboard & composer UX:** Uses a Gboard-friendly direct input strip backed by a zero-width `\u200B` sentinel so soft-keyboard backspace and IME composition remain reliable, paired with a toggleable multiline prompt composer.
- **Cursor auto-scroll:** When the soft keyboard opens and shrinks the canvas, the viewport automatically scrolls to keep the active cursor row visible directly above the keyboard.
- **Mobile Settings:** Tap the Settings icon on either the Pairing or Session screen to toggle **Allow screenshots** (defaults **off**, enforcing `FLAG_SECURE` until explicitly enabled).

## Security Model

- **Owner-only keyfiles (`0600`) & directories (`0700`):** On POSIX hosts, `ghostty-union` and `ghostty-uniond` open `relay.env`, `paired-devices.json`, and `daemon-identity.key` with `O_NOFOLLOW`, verify UID ownership and regular-file type, reject symlinks, and enforce exact `0600` file permissions (with `0700` parent directories). Android wraps paired device credentials with `AndroidKeyStore` AES-GCM; iOS stores paired host profiles in the Keychain with `kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly`; mobile UI preferences (`allow_screenshots`, pinned arrows, and secret-filtered local command history) live separately with zero crypto or auth secrets.
- **Fail-closed screenshot protection:** `MainActivity` applies `WindowManager.LayoutParams.FLAG_SECURE` by default on cold start (`allow_screenshots = false`), blocking screenshots, screen recordings, and Recents thumbnails unless the user opts in via Mobile Settings.
- **Strict local-IPC-only frame isolation:** Only remote wire opcodes `0x01..0x0F` (`WorkspaceState` through `RotatePrepare`) are accepted on Noise WAN transports. Local control opcodes `0x80..0x86` (`LocalSpawnPane`, `LocalPaneMeta`, `LocalConfigUpdate`, `LocalPairControl`, `LocalDetachPane`, `LocalTerminatePane`, `LocalWorkspaceLayout`) are rejected unconditionally by both `libs/proto` and `daemon/` on remote links.
- **No plaintext relay access:** The relay never handles plaintext terminal bytes, static private keys, or room derivation secrets. Structured relay logs emit metadata without admission keys, room tokens, or query strings. Pairing URIs expire after `300` seconds, and remote relay URLs must use `wss://`.
