// swift-tools-version: 6.0
// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at
// https://mozilla.org/MPL/2.0/.
import Foundation
import PackageDescription

// KiriKit, Shiori's own KiriKiri engine: krkr2's core plus Shiori's environment, renderer and
// host glue, built from Engine/ as ShioriKrkr.framework by Scripts/krkr2/build-framework.sh. This
// package holds its C interface, the loader the app opens it with, and the host's E-mote
// player (KiriKit, on CatSystemKit's renderer).
// The built library, from this version's GitHub release. A build of your own in Vendor/
// (see README) is used instead when it's there.
func builtLibrary(_ name: String, version: String, checksum: String) -> Target {
    if FileManager.default.fileExists(atPath: "\(Context.packageDirectory)/Vendor/\(name).xcframework") {
        return .binaryTarget(name: name, path: "Vendor/\(name).xcframework")
    }
    return .binaryTarget(
        name: name, url: "https://github.com/OWCramer/KiriKit/releases/download/\(version)/\(name).xcframework.zip",
        checksum: checksum)
}

let package = Package(
    name: "KiriKit",
    platforms: [.iOS(.v18), .macOS(.v15), .tvOS(.v18)],
    products: [
        .library(name: "CKiriKit", targets: ["CKiriKit"]),
        .library(name: "KiriKit", targets: ["KiriKit"]),
        // The engine. Linking this loads it when the app launches; see README, Using it.
        .library(name: "ShioriKrkr", targets: ["ShioriKrkrLibrary"]),
        // For the Mac harness (Scripts/krkr2/run-harness.sh), which dlopens it.
        .library(name: "KiriKitEmoteHarness", type: .dynamic, targets: ["KiriKitEmoteHarness"]),
    ],
    dependencies: [
        .package(url: "https://github.com/OWCramer/CatSystemKit.git", from: "0.1.0"),
    ],
    targets: [
        .target(name: "CKiriKit"),
        .target(name: "KiriKit",
                dependencies: ["CKiriKit", .product(name: "CatSystemKit", package: "CatSystemKit")]),
        .target(name: "ShioriKrkrLibrary",
                dependencies: ["CKiriKit", .target(name: "ShioriKrkr", condition: .when(platforms: [.iOS]))]),
        .target(name: "KiriKitEmoteHarness", dependencies: ["KiriKit", "CKiriKit"]),
        // Written by the Release workflow.
        builtLibrary("ShioriKrkr",
                     version: "0.1.4",
                     checksum: "41858bbbb077e0a768994653e2a120792bc3dbd0f27d4de87ee4cab14575d5cd"),
    ]
)
