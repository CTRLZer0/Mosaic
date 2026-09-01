// swift-tools-version:6.0

import PackageDescription

let package = Package(
    name: "MosaicKit",
    products: [
        .library(name: "MosaicKit", targets: ["MosaicKit"])
    ],
    targets: [
        .target(name: "MosaicKit"),
        .testTarget(
            name: "MosaicKitTests",
            dependencies: ["MosaicKit"]
        ),
    ]
)
