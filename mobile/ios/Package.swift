// swift-tools-version: 5.9
import Foundation
import PackageDescription

let packageDir = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
let prebuiltBridgePath = packageDir
    .appendingPathComponent(".prebuilt/GhosttyUnionIOSBridge.xcframework")
    .path
let hasNativeBridge = FileManager.default.fileExists(atPath: prebuiltBridgePath)

var coreDependencies: [Target.Dependency] = []
var coreLinkerSettings: [LinkerSetting] = []
var extraTargets: [Target] = []

if hasNativeBridge {
    extraTargets.append(
        .binaryTarget(
            name: "CGhosttyUnionBridge",
            path: ".prebuilt/GhosttyUnionIOSBridge.xcframework"
        )
    )
    coreDependencies.append("CGhosttyUnionBridge")
    coreLinkerSettings = [
        .linkedLibrary("z"),
        .linkedLibrary("c++"),
    ]
}

let package = Package(
    name: "GhosttyUnionCore",
    platforms: [
        .iOS(.v17),
        .macOS(.v14),
    ],
    products: [
        .library(
            name: "GhosttyUnionCore",
            targets: ["GhosttyUnionCore"]
        ),
    ],
    targets: [
        .target(
            name: "GhosttyUnionCore",
            dependencies: coreDependencies,
            path: "Sources/GhosttyUnionCore",
            linkerSettings: coreLinkerSettings
        ),
        .testTarget(
            name: "GhosttyUnionCoreTests",
            dependencies: ["GhosttyUnionCore"],
            path: "Tests/GhosttyUnionCoreTests"
        ),
    ] + extraTargets
)
