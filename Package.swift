// swift-tools-version: 6.0
import PackageDescription

let releaseSpeedFlags: [SwiftSetting] = [
    .unsafeFlags(["-Ounchecked", "-enforce-exclusivity=unchecked"], .when(configuration: .release)),
    .swiftLanguageMode(.v5)
]

let package = Package(
    name: "Mach5",
    platforms: [.macOS("27.0")],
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
        // What game controllers say over USB, for the Raspberry Pi's kernel too.
        .target(name: "Pads", path: "X51/Controllers", cSettings: [.unsafeFlags(["-O2"])]),
        // What runs the scripts of web pages in X51 (MIT).
        .target(name: "QuickJS", path: "X51/Web/QuickJS", exclude: ["LICENSE"], cSettings: [.define("NDEBUG"), .unsafeFlags(["-O2", "-w", "-fwrapv"])]),
        // What reads their sounds (BSD).
        .target(name: "OpusDecoder", path: "X51/Web/Opus", exclude: ["LICENSE"], cSettings: [.define("OPUS_BUILD"), .define("VAR_ARRAYS"), .define("DISABLE_DEBUG_FLOAT"), .headerSearchPath("celt"), .headerSearchPath("silk"), .headerSearchPath("src"), .unsafeFlags(["-O2", "-w"])]),
        // X51's web engine, likewise for the tests; Main.c is the program around it in X51, GpuCard.c for the Raspberry Pi 5's GPU, AgxCard.c for the M1's.
        .target(name: "WebEngine", dependencies: ["OpusDecoder", "QuickJS"], path: "X51/Web", exclude: ["Main.c", "Fetch.c", "Machine.c", "GpuCard.c", "AgxCard.c", "CardHost.c", "QuickJS", "Opus", "Jit"], cSettings: [.headerSearchPath("../Shared"), .unsafeFlags(["-O2"])]),
        // X51's .zip archives, for the tests and for Arcade.
        .target(name: "Archive", path: "X51/Archive", publicHeadersPath: ".", cSettings: [.unsafeFlags(["-O2"])]),
        // X51's arcade boards, for the tests; X51/Apps/Arcade.c is the window around them.
        .target(name: "Arcade", dependencies: ["Archive"], path: "X51/Arcade", exclude: ["Games"], publicHeadersPath: ".", cSettings: [.unsafeFlags(["-O2"])]),
        .target(name: "Mach5Core", dependencies: ["Mach5Raster", "Pads", "Strata"], swiftSettings: releaseSpeedFlags),
        // Web pages for the Porthole: WebKit views in the Mach5's window, or hidden ones.
        .target(name: "Mach5Web", dependencies: ["Mach5Core"], exclude: ["LICENSE-GuestBrowserHost"], swiftSettings: [.swiftLanguageMode(.v5)]),
        // What is at the other end of the Ethernet cable: a gateway to the Mac's network.
        .target(name: "Mach5Network", dependencies: ["Mach5Core"], swiftSettings: [.swiftLanguageMode(.v5)]),
        .executableTarget(name: "Measure", dependencies: ["Mach5Core", "Mach5Network", "Mach5Raster"], swiftSettings: [.swiftLanguageMode(.v5)]),
        .executableTarget(name: "Mach5", dependencies: ["Mach5Core", "Mach5Network", "Mach5Web", "Pads"], swiftSettings: [.swiftLanguageMode(.v5)]),
        // The web engine's shaders, for FacetTests.
        .target(name: "ShaderBridge", dependencies: ["WebEngine"], path: "Tests/ShaderBridge", cSettings: [.headerSearchPath("../../X51/Web")]),
        .testTarget(name: "Mach5CoreTests", dependencies: ["Arcade", "Archive", "ShaderBridge", "Mach5Core", "Mach5Network", "Mach5Raster", "Mach5Web", "Pads", "Strata", "WebEngine"], swiftSettings: [.swiftLanguageMode(.v5)])
    ]
)
