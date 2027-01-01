// swift-tools-version: 5.9
import PackageDescription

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
            path: "Sources/GhosttyUnionCore"
        ),
        .testTarget(
            name: "GhosttyUnionCoreTests",
            dependencies: ["GhosttyUnionCore"],
            path: "Tests/GhosttyUnionCoreTests"
        ),
    ]
)
