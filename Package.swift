// swift-tools-version: 6.0
import PackageDescription

let releaseSpeedFlags: [SwiftSetting] = [
    .unsafeFlags(["-Ounchecked", "-enforce-exclusivity=unchecked"], .when(configuration: .release)),
    .swiftLanguageMode(.v5)
]

let package = Package(
    name: "Mach5",
    platforms: [.macOS(.v13)],
    products: [
        .library(name: "Mach5Core", targets: ["Mach5Core"]),
        .executable(name: "Mach5", targets: ["Mach5"]),
        .executable(name: "MeridianFontBuilder", targets: ["MeridianFontBuilder"])
    ],
    targets: [
        // The Prism drawing engine's pixel loops, in C so the compiler can vectorise them.
        .target(name: "Mach5Raster", cSettings: [.unsafeFlags(["-O3"])]),
        .target(name: "Mach5Core", dependencies: ["Mach5Raster"], swiftSettings: releaseSpeedFlags),
        .executableTarget(name: "Mach5", dependencies: ["Mach5Core"], swiftSettings: [.swiftLanguageMode(.v5)]),
        .executableTarget(name: "MeridianFontBuilder", swiftSettings: [.swiftLanguageMode(.v5)]),
        .testTarget(name: "Mach5CoreTests", dependencies: ["Mach5Core"], swiftSettings: [.swiftLanguageMode(.v5)])
    ]
)
