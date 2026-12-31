# Google Play Store Release Guide (Ghostty Union Android)

This guide covers building, signing, verifying, and publishing the Ghostty Union Android companion app (`mobile/android/`) to Google Play as an Android App Bundle (`.aab`).

Ghostty Union for Android is an independent open-source companion app for the Ghostty Union desktop terminal and is not affiliated with the upstream Ghostty project.

## Application Identity & Compliance Baseline

| Property | Value |
|---|---|
| `applicationId` | `io.github.andrewk4758.ghosttyunion` |
| Gradle `namespace` | `com.ghosttyunion.android` (kept stable for static JNI symbols) |
| App display name | `Ghostty Union` |
| `minSdk` / `compileSdk` / `targetSdk` | `26` / `36` / `36` |
| ABIs | `arm64-v8a`, `x86_64` (16 KB ELF `PT_LOAD` aligned) |
| Release minification & shrinking | R8 enabled (`isMinifyEnabled = true`, `isShrinkResources = true`) |
| Native debug symbols | `SYMBOL_TABLE` bundled inside `.aab` metadata |
| Edge-to-edge | `enableEdgeToEdge` dark transparent system bars + `safeDrawingPadding()` |
| Privacy policy | [`PRIVACY.md`](../PRIVACY.md) |

## 1. Generate an Upload Keystore

Google Play uses **Play App Signing**, where Google holds the final app signing key and you sign every `.aab` upload with your **upload key**. Generate the upload keystore once and store it outside the git repository with an encrypted offline backup.

```bash
mkdir -p "$HOME/.config/ghostty-union/android-signing"
chmod 700 "$HOME/.config/ghostty-union/android-signing"

keytool -genkeypair \
  -v \
  -storetype PKCS12 \
  -keystore "$HOME/.config/ghostty-union/android-signing/upload-keystore.p12" \
  -alias ghostty-union-upload \
  -keyalg RSA \
  -keysize 4096 \
  -validity 10000 \
  -dname "CN=Ghostty Union Android, OU=Open Source, O=Ghostty Union, C=US"

chmod 600 "$HOME/.config/ghostty-union/android-signing/upload-keystore.p12"
```

Never commit any `.p12`, `.jks`, `.keystore`, or `local.properties` file to git.

## 2. Configure Signing Credentials

Gradle reads release signing credentials from environment variables first, then from the gitignored `mobile/android/local.properties` file:

| Variable / Property | Description |
|---|---|
| `GHOSTTY_UNION_PLAY_KEYSTORE_FILE` | Absolute path (or path relative to `mobile/android/`) to `upload-keystore.p12` |
| `GHOSTTY_UNION_PLAY_KEYSTORE_PASSWORD` | Keystore password |
| `GHOSTTY_UNION_PLAY_KEY_ALIAS` | Key alias (for example `ghostty-union-upload`) |
| `GHOSTTY_UNION_PLAY_KEY_PASSWORD` | Key password (same as keystore password for PKCS12) |

Example `mobile/android/local.properties` (never commit):

```properties
GHOSTTY_UNION_PLAY_KEYSTORE_FILE=/path/to/upload-keystore.p12
GHOSTTY_UNION_PLAY_KEYSTORE_PASSWORD=your-strong-keystore-password
GHOSTTY_UNION_PLAY_KEY_ALIAS=ghostty-union-upload
GHOSTTY_UNION_PLAY_KEY_PASSWORD=your-strong-key-password
```

Fail-closed signing contract:

- Passing `-PrequireReleaseSigning=true` (or `GHOSTTY_UNION_REQUIRE_RELEASE_SIGNING=true`) fails the Gradle build with a `GradleException` if any of the four values is missing or the keystore file does not exist.
- Providing a partial set of credentials or a missing keystore path also fails closed.
- When all four credentials are absent and signing is not required, `:app:bundleRelease` and `:app:assembleRelease` produce unsigned release outputs for local verification and never fall back to the debug keystore.

## 3. Build & Verify the Release App Bundle Locally

Version metadata is parameterized via Gradle properties (`-PversionCode=<int>`, `-PversionName=<semver>`) or environment variables (`GHOSTTY_UNION_ANDROID_VERSION_CODE`, `GHOSTTY_UNION_ANDROID_VERSION_NAME`). When omitted, `versionCode` defaults to `1` and `versionName` defaults to the top-level `CMakeLists.txt` version.

```bash
export ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
cd mobile/android

# 1. Stage pinned native dependencies (libghostty-vt, libsodium, Android 36 SDK, NDK 27.2)
./scripts/build-native-deps.sh

# 2. Run unit tests
./gradlew --rerun-tasks testDebugUnitTest --no-daemon

# 3. Build signed release App Bundle (increment versionCode on every Play upload)
./gradlew :app:bundleRelease \
  -PversionCode=1 \
  -PversionName=1.7.3 \
  -PrequireReleaseSigning=true \
  --no-daemon

# 4. Run automated Google Play compliance checks on the built .aab
./scripts/check-play-compliance.sh app/build/outputs/bundle/release/app-release.aab
```

Key release outputs:

- App Bundle for Play Console upload: `mobile/android/app/build/outputs/bundle/release/app-release.aab`
- R8 deobfuscation mapping (also bundled inside the `.aab`): `mobile/android/app/build/outputs/mapping/release/mapping.txt`
- Native debug symbol table (also bundled inside the `.aab`): `mobile/android/app/build/outputs/native-debug-symbols/release/native-debug-symbols.zip`

### GitHub Actions Workflow (Play Store Artifacts & GitHub Release APK)

`.github/workflows/release-android.yml` supports both manual dispatch (**Actions -> Release Android (Play Store) -> Run workflow**) and automated `v*.*.*` tag publishing (gated by repository variable `ANDROID_RELEASE_PUBLISH=true`):

- `version_code`: positive integer (for example `1`)
- `version_name`: semantic version (blank defaults to the tag or top-level `CMakeLists.txt`)
- `sign_release`: `true` to require signing with repository secrets (fail-closed), or `false` for unsigned verification builds
- `publish_to_release`: `true` (with `sign_release=true`) to upload `ghostty-union-<version>-android.apk` and `.sha256` directly to the GitHub Release
- `release_tag`: target `vX.Y.Z` GitHub Release tag (defaults to the pushed tag on tag events)

To enable signed CI builds and automatic APK publishing on every `v*.*.*` tag, add these four repository secrets (encode the keystore with `base64 -w 0 upload-keystore.p12`) and set the repository variable `ANDROID_RELEASE_PUBLISH=true`:

- `ANDROID_KEYSTORE_BASE64`
- `ANDROID_KEYSTORE_PASSWORD`
- `ANDROID_KEY_ALIAS`
- `ANDROID_KEY_PASSWORD`

## 4. Play Console Setup & Play App Signing

1. Create a new app in Google Play Console named **Ghostty Union** (Default language: English (United States), App type: App, Free).
2. Under **Test and release -> Setup -> App signing**, keep **Play App Signing** enabled (Google manages and protects your app signing key).
3. On your first `.aab` upload, Google Play automatically registers the certificate from your `upload-keystore.p12` as your upload key.
4. Keep your upload keystore backed up securely; if it is ever lost or compromised, request an upload key reset through Play Console support without losing the ability to update existing installs.

## 5. Copy-Paste Play Console Declarations

### Store Listing

- **App name:** `Ghostty Union`
- **Short description (78 chars):**
  `Independent open-source mobile terminal companion for Ghostty Union desktops.`
- **Full description:**

```text
Ghostty Union for Android is an independent, open-source companion app that lets you continue live Ghostty Union desktop terminal sessions from your phone over a zero-knowledge, end-to-end encrypted relay.

Note: Ghostty Union is an independent open-source project and is not affiliated with or endorsed by the upstream Ghostty project.

Key Features:
- Native libghostty-vt terminal rendering over JNI with bundled FiraCode Nerd Font Mono.
- End-to-end encrypted Noise_XX pairing and Noise_IK reconnects between your phone and your Ghostty Union desktop daemon.
- On-device QR code pairing (or manual pairing URI entry) with local Android Keystore AES-GCM credential storage.
- Single-active-writer pane lease control with Take Control and mirrored desktop workspace tab/pane switching.
- Mobile-friendly direct input strip, multiline prompt composer, thumb accessory keys (Ctrl, Esc, Tab, arrows, paste), pinch-to-zoom, and screen-fit display settings.
- Fail-closed privacy defaults: zero telemetry, zero ads, no cloud backup of keys, and FLAG_SECURE screenshot protection enabled by default.

Requirements:
- Requires Ghostty Union desktop with session handoff enabled and a reachable wss:// Ghostty Union relay.
- Source code and setup documentation: https://github.com/AndrewK4758/ghostty-union
```

### Privacy Policy URL

```text
https://github.com/AndrewK4758/ghostty-union/blob/main/PRIVACY.md
```

### Data Safety Form

- **Does your app collect or share any of the required user data types?** `No`
- **Data collected:** None (no personal info, location, analytics, diagnostics, device IDs, or financial data collected by the developer).
- **Data shared with third parties:** None.
- **Security practices (informational):**
  - Data is encrypted in transit using TLS (`wss://`, cleartext disabled) and Noise end-to-end encryption.
  - No user accounts are created; users can remove paired hosts in-app (**Forget**) or uninstall to erase all local data.

### App Content Declarations

- **Ads:** `No, my app does not contain ads.`
- **App access:** `All functionality is available without special access` (if Play Console prompts for demo instructions because pairing connects to a user-owned desktop host, paste the Reviewer Notes below).
- **Content rating (IARC):** Developer utility, no violence/sexual content/gambling/user-generated public social feed -> `Everyone` / `PEGI 3`.
- **Target audience:** `18 and over` (developer/system administrator utility; not designed for children).
- **News / COVID-19 / Financial / Health / Government apps:** `No` for all.
- **Advertising ID:** `No` (no `AD_ID` permission declared or merged).
- **Permissions declared:** `INTERNET`, `ACCESS_NETWORK_STATE`, and optional `CAMERA` (used only for on-device QR pairing; app works via manual URI paste without camera permission).

### App Review / Reviewer Notes

```text
Ghostty Union is an independent open-source mobile companion client for the Ghostty Union desktop terminal (source code: https://github.com/AndrewK4758/ghostty-union).

No account login or paid subscription is required. On launch, reviewers can immediately inspect:
1. The Pairing screen (manual pairing URI validation, saved host list, and optional on-device QR camera scanner).
2. The Settings sheet (gear icon in the top-right corner) showing screenshot protection (FLAG_SECURE on by default), fit-to-width, minimum columns, and font-size controls.

Camera permission is requested only when tapping "Scan Desktop QR Code" and is processed entirely on-device to decode a ghostty-union://pair/v1 QR code. Users can also paste a pairing URI manually without granting camera permission.

Connecting to a live terminal session requires pairing with a user's own Ghostty Union desktop instance and a self-hosted wss:// relay (documented in docs/mobile-handoff.md in the public repository). No test credentials are needed to review the app screens, permission flows, or local validation.
```

## 6. Release Rollout Checklist

### Internal Testing (Recommended First Step)
1. Open **Test and release -> Testing -> Internal testing** and create a new release.
2. Upload `app-release.aab` (confirm Play Console shows `io.github.andrewk4758.ghosttyunion`, `targetSdk 36`, native debug symbols uploaded, and R8 mapping file detected).
3. Add internal testers by email, copy the opt-in link, install from Google Play on a physical Android device, and verify launch, QR permission flow, Settings sheet, edge-to-edge insets, and live pairing.
4. Review the automated **Pre-launch report** under **Test and release -> Testing -> Pre-launch report** for zero crashes, zero accessibility/layout clipping issues, and zero security warnings.

### Closed Testing (Required for Personal Play Developer Accounts)
Personal Google Play Developer accounts created after November 2023 must complete a closed test before applying for Production access:

1. Create a **Closed testing** track and promote the verified Internal Testing `.aab` (or upload a newer `versionCode`).
2. Recruit at least **12 testers** who opt in via your Google Group or tester email list and install the app.
3. Keep at least **12 testers opted in continuously for 14 consecutive days** (recruit 15 to 20 testers for buffer in case someone opts out).
4. Collect tester feedback and ship any fixes as incremented `versionCode` updates on the closed track.

### Production Access & Rollout
1. After the 14-day closed testing period completes, click **Apply for production** in Play Console and answer the closed-test summary questions accurately.
2. Once approved, promote the verified release to **Production** (optionally starting with a staged rollout such as 20% -> 50% -> 100%).
3. Monitor **Android Vitals** (crash rate, ANR rate) and **Pre-launch reports** using the bundled R8 mapping and native `SYMBOL_TABLE` debug symbols.
