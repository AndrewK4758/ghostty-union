# Privacy Policy for Ghostty Union (Android)

**Effective date:** December 27, 2026  
**Application ID:** `io.github.andrewk4758.ghosttyunion`  
**Project repository:** <https://github.com/AndrewK4758/ghostty-union>

Ghostty Union for Android is an independent, open-source companion app for the Ghostty Union desktop terminal. Ghostty Union is not affiliated with, sponsored by, or endorsed by the upstream Ghostty project.

## Summary

- **No personal data collection:** Ghostty Union does not collect, sell, rent, or share personal information, analytics, telemetry, crash reports, advertising identifiers, or usage metrics.
- **No accounts or ads:** The app requires no account registration and contains no advertisements or third-party tracking SDKs.
- **End-to-end encrypted transport:** Terminal sessions are encrypted end-to-end between your Android device and your own Ghostty Union desktop host.
- **On-device processing:** Camera QR scanning, terminal emulation, and credential storage happen locally on your device.

## Information Processed on Your Device

### 1. Camera Access (`android.permission.CAMERA`)
Camera access is optional and requested only when you tap **Scan Desktop QR Code** on the Pairing screen.

- Camera frames are analyzed strictly in memory on your device using AndroidX CameraX and ZXing to decode a `ghostty-union://pair/v1` pairing QR code shown by your desktop Ghostty Union app.
- No photos, videos, or camera frames are saved to device storage or transmitted to any server.
- You can decline camera access and pair manually by pasting a pairing URI instead.

### 2. Local Paired Host Storage & Display Preferences
When you pair with a desktop host, the app stores the host profile (host label, relay URL, host public key, room derivation secret, and this device's generated X25519 keypair) locally in app-private storage (`paired_hosts.enc`), encrypted with an `AndroidKeyStore` AES-GCM key.

- Non-sensitive UI preferences (font size, column fit mode, and the screenshot protection toggle) are stored locally in app-private preferences.
- Android cloud backup (`android:allowBackup="false"`) and device-to-device data extraction are disabled so pairing keys are never backed up to cloud storage or transferred off the device.
- Screenshot and screen-recording protection (`FLAG_SECURE`) is enabled by default until you explicitly toggle **Allow screenshots** in Settings.

### 3. Network Access & End-to-End Encrypted Relay (`INTERNET`, `ACCESS_NETWORK_STATE`)
Network permissions are used solely to connect to the `wss://` relay endpoint that you configure during pairing and to detect network changes (such as Wi-Fi to cellular roaming) so sessions reconnect cleanly.

- Cleartext HTTP and `ws://` connections are disabled by network security configuration (`usesCleartextTraffic="false"`).
- Initial pairing uses `Noise_XX_25519_ChaChaPoly_BLAKE2b` pinned to your desktop host's static public key; subsequent reconnects use `Noise_IK_25519_ChaChaPoly_BLAKE2b`.
- All terminal input, terminal output, and workspace metadata are encrypted before leaving your device. The blind WebSocket relay forwards opaque ciphertext frames and does not possess decryption keys or access to plaintext session data.
- Because you configure and host (or choose) the relay endpoint, operational network metadata such as connection IP addresses and timestamps on that relay are governed by the operator of your chosen relay server.

### 4. Clipboard Access
The app reads the system clipboard only when you explicitly tap the **Paste** control inside an active terminal session. Clipboard contents are never read in the background and are transmitted only inside your end-to-end encrypted terminal session.

## Data Retention & Deletion

Ghostty Union does not maintain remote user databases or server-side user profiles.

- To delete a single paired desktop host and its keys from your device, tap **Forget** next to that host on the Pairing screen.
- To delete all local app data and keys, clear the app's storage in Android system settings or uninstall the app.

## Third-Party Services & Open-Source Components

Ghostty Union does not integrate analytics, crash reporting, advertising, or social login SDKs. Open-source components bundled inside the app (including `libghostty-vt`, `libsodium`, AndroidX/Jetpack libraries, OkHttp, ZXing, and FiraCode Nerd Font Mono) execute locally on your device.

## Children's Privacy

Ghostty Union is a developer tool intended for general technical audiences and does not knowingly collect personal information from anyone, including children under 13 (or the applicable age of digital consent in your jurisdiction).

## Changes to This Policy

If this privacy policy changes, the updated policy will be published at this URL with a revised effective date.

## Contact

Questions or privacy inquiries can be submitted via the public issue tracker:

- GitHub Issues: <https://github.com/AndrewK4758/ghostty-union/issues>
