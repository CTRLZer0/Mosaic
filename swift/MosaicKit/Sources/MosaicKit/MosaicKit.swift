public enum MosaicKit {
    public static let version = "0.1.0"

    public static func activate() {
    }
}

public enum FoundationBridging {
    public static func canonicalBundleIdentifier(_ identifier: String) -> String {
        identifier.lowercased()
    }
}
