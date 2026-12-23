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
        .executable(name: "Mach5", targets: ["Mach5"])
    ],
    targets: [
        // The Prism drawing engine's pixel loops, in C so the compiler can vectorise them.
        .target(name: "Mach5Raster", cSettings: [.unsafeFlags(["-O3"])]),
        // The X51 file system, compiled for this Mac: the image tool and the tests run the
        // same source the kernel does.
        .target(name: "Strata", path: "X51/Strata", cSettings: [.unsafeFlags(["-O2"])]),
        // X51's web engine, likewise for the tests; Main.c is the program around it in X51.
        .target(name: "WebEngine", path: "X51/Web", exclude: ["Main.c"], cSettings: [.unsafeFlags(["-O2"])]),
        .target(name: "Mach5Core", dependencies: ["Mach5Raster", "Strata"], swiftSettings: releaseSpeedFlags),
        // Web pages for the Porthole: WebKit views in the Mach5's window, or hidden ones.
        .target(name: "Mach5Web", dependencies: ["Mach5Core"], exclude: ["LICENSE-GuestBrowserHost"], swiftSettings: [.swiftLanguageMode(.v5)]),
        // What is at the other end of the Ethernet cable: a gateway to the Mac's network.
        .target(name: "Mach5Network", dependencies: ["Mach5Core"], swiftSettings: [.swiftLanguageMode(.v5)]),
        .executableTarget(name: "Mach5", dependencies: ["Mach5Core", "Mach5Network", "Mach5Web"], swiftSettings: [.swiftLanguageMode(.v5)]),
        .testTarget(name: "Mach5CoreTests", dependencies: ["Mach5Core", "Mach5Network", "Mach5Raster", "Mach5Web", "Strata", "WebEngine"], swiftSettings: [.swiftLanguageMode(.v5)])
    ]
)
