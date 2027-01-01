# Ghostty Union iOS Companion App

SwiftUI iOS 17+ companion client reusing the exact C++20 `libs/proto` wire protocol, Noise_XX/IK cryptography, and `libghostty-vt` VT renderer through a pure-C ABI bridge.

## Layout

- `Bridge/` — Pure C ABI wrapper (`GhosttyUnionIOSBridge.{h,cpp}`, `module.modulemap`, `CMakeLists.txt`) reusing `libs/proto` and the shared C++20 bridge sources in `mobile/android/app/src/main/cpp/` (zero duplicated crypto or VT code, zero JNI dependencies).
- `Sources/GhosttyUnionCore/` — Pure Swift 5.9 core package (pairing URI validator with `&direct=`, wire codec `0x01..0x10`, Keychain multi-host store with dedup, `DirectNoiseTcpTransport` + `RelayWebSocketTransport` + `FallbackRelayTransport`, DECCKM-aware `TerminalKeyEncoder`, bounded `CommandHistoryState`, and `SessionStateMachine`).
- `Tests/GhosttyUnionCoreTests/` — Deterministic unit tests runnable with `swift test` (no external SPM packages).
- `App/` — SwiftUI iOS 17+ app (`HostSwitcherView`, `SessionView`, `TerminalCanvasView`, buffered Prompt / Raw toggle, inline history suggestions, searchable `CommandHistorySheetView`, pinned `← ↑ ↓ →` cluster, `WorkspaceSheetView`, `MobileSettingsView`).
- `project.yml` — XcodeGen specification generating `GhosttyUnion.xcodeproj` (`io.github.andrewk4758.ghosttyunion`).

## Local Verification

```bash
# C ABI bridge + libghostty-vt + Noise_XX/IK round-trip test (Linux or macOS)
cmake -S mobile/ios/Bridge -B build-ios-bridge -DCMAKE_BUILD_TYPE=Release
cmake --build build-ios-bridge -j
ctest --test-dir build-ios-bridge --output-on-failure

# Swift Core tests (macOS)
cd mobile/ios && swift test

# Generate Xcode project & build iOS Simulator target (macOS)
cd mobile/ios && xcodegen generate
xcodebuild -project GhosttyUnion.xcodeproj -scheme GhosttyUnionIOS \
  -configuration Debug -destination 'generic/platform=iOS Simulator' \
  CODE_SIGNING_ALLOWED=NO build
```

## Device Archive / TestFlight

Physical device builds require an Apple Developer team certificate and linked `ios-arm64` XCFramework slices for `libghostty-vt`, `libsodium`, and `ghostty_union_ios_bridge`. See `scripts/build-ios-deps.sh`.
