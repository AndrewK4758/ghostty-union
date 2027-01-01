# Ghostty Union iOS Companion App

SwiftUI iOS 17+ companion client reusing the exact C++20 `libs/proto` wire protocol, Noise_XX/IK cryptography, and `libghostty-vt` VT renderer through a pure-C ABI bridge.

## Layout

- `Bridge/` — Pure C ABI wrapper (`GhosttyUnionIOSBridge.{h,cpp}`, `module.modulemap`, `CMakeLists.txt`) reusing `libs/proto` and the shared C++20 bridge sources in `mobile/android/app/src/main/cpp/` (zero duplicated crypto or VT code, zero JNI dependencies).
- `Sources/GhosttyUnionCore/` — Pure Swift 5.9 core package (pairing URI validator with `&direct=`, wire codec `0x01..0x10`, Keychain multi-host store with dedup, `DirectNoiseTcpTransport` + `RelayWebSocketTransport` + `FallbackRelayTransport`, DECCKM-aware `TerminalKeyEncoder`, bounded `CommandHistoryState`, and `SessionStateMachine`).
- `Tests/GhosttyUnionCoreTests/` — Deterministic unit tests runnable with `swift test` (no external SPM packages).
- `App/` — SwiftUI iOS 17+ app (`HostSwitcherView`, `SessionView`, `TerminalCanvasView`, buffered Prompt / Raw toggle, inline history suggestions, searchable `CommandHistorySheetView`, switchable `Keys` / `Arrows` accessory-bar menu, `WorkspaceSheetView`, `MobileSettingsView`).
- `project.yml` — XcodeGen specification generating `GhosttyUnion.xcodeproj` (`io.github.andrewk4758.ghosttyunion`).

## Download & Install from GitHub Releases

Every `v*.*.*` release publishes `ghostty-union-<version>-ios-unsigned.ipa` and `ghostty-union-<version>-ios-unsigned.ipa.sha256` via `.github/workflows/release-ios.yml` with the 3-slice `GhosttyUnionIOSBridge.xcframework` (`libghostty-vt`, `libsodium`, `libs/proto`, and the pure-C ABI bridge) statically linked into the arm64 binary.

1. Download `ghostty-union-<version>-ios-unsigned.ipa` and `.sha256` from the [latest GitHub Release](https://github.com/AndrewK4758/ghostty-union/releases/latest).
2. Verify integrity: `shasum -a 256 -c ghostty-union-<version>-ios-unsigned.ipa.sha256` (or `sha256sum -c`).
3. Sideload onto iOS 17+ with AltStore, SideStore, Sideloadly, TrollStore, or Xcode re-signing.

## Local Verification

```bash
# C ABI bridge + libghostty-vt + Noise_XX/IK round-trip test (Linux or macOS)
cmake -S mobile/ios/Bridge -B build-ios-bridge -DCMAKE_BUILD_TYPE=Release
cmake --build build-ios-bridge -j
ctest --test-dir build-ios-bridge --output-on-failure

# Build 3-slice GhosttyUnionIOSBridge.xcframework (macOS, also runs host CTest)
bash mobile/ios/scripts/build-ios-deps.sh

# Swift Core tests with linked native bridge (macOS)
cd mobile/ios && GHOSTTY_UNION_REQUIRE_NATIVE_BRIDGE=1 swift test

# Generate Xcode project & build iOS Simulator target (macOS)
cd mobile/ios && xcodegen generate
xcodebuild -project GhosttyUnion.xcodeproj -scheme GhosttyUnionIOS \
  -configuration Debug -destination 'generic/platform=iOS Simulator' \
  CODE_SIGNING_ALLOWED=NO build

# Build & verify unsigned Release arm64 iOS IPA (macOS)
bash mobile/ios/scripts/build-ipa.sh --output-dir mobile/ios/dist
```

## Device Archive / TestFlight

The release `.ipa` is unsigned so it can be sideloaded without an embedded certificate. TestFlight and App Store archiving require signing with your Apple Developer team certificate and provisioning profile in Xcode.
