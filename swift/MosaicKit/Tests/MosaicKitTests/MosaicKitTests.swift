import Testing

@testable import MosaicKit

@Test func versionIsReported() {
    #expect(!MosaicKit.version.isEmpty)
}

@Test func bundleIdentifiersAreCanonicalized() {
    #expect(FoundationBridging.canonicalBundleIdentifier("COM.Example.App") == "com.example.app")
}
