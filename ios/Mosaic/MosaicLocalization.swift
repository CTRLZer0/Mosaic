import Foundation

enum MosaicLocalization {
    static let languageDefaultsKey = "MOSAICLanguage"
    static let languageDidChange = Notification.Name("MOSAICLanguageDidChangeNotification")

    private static let manifest: [String: Any] = loadJSON(named: "manifest") ?? [:]
    private static var catalogCache: [String: [String: Any]] = [:]
    private static let lock = NSLock()

    static var availableLanguages: [[String: Any]] {
        manifest["languages"] as? [[String: Any]] ?? []
    }

    static var defaultLanguageCode: String {
        manifest["default_locale"] as? String ?? "en"
    }

    static var currentLanguageCode: String {
        if let explicit = UserDefaults.standard.string(forKey: languageDefaultsKey),
           explicit != "system", languageRecord(for: explicit) != nil {
            return explicit
        }
        for preferred in Locale.preferredLanguages {
            if let record = languageRecord(forPreferredIdentifier: preferred),
               let code = record["code"] as? String {
                return code
            }
        }
        return defaultLanguageCode
    }

    static func setLanguage(_ code: String?) -> Bool {
        if code == nil || code == "system" {
            UserDefaults.standard.removeObject(forKey: languageDefaultsKey)
        } else {
            guard languageRecord(for: code!) != nil else { return false }
            UserDefaults.standard.set(code, forKey: languageDefaultsKey)
        }
        NotificationCenter.default.post(name: languageDidChange, object: nil)
        return true
    }

    static func text(_ key: String) -> String {
        if let value = value(for: key) as? String { return value }
        if let plural = value(for: key) as? [String: String], let other = plural["other"] {
            return other
        }
        NSLog("[MosaicLocalization] missing key: %@", key)
        return "⟦\(key)⟧"
    }

    static func format(_ key: String, _ arguments: CVarArg...) -> String {
        String(format: text(key), locale: Locale(identifier: currentLanguageCode), arguments: arguments)
    }

    static func plural(_ key: String, count: Int) -> String {
        guard let plural = value(for: key) as? [String: String] else { return text(key) }
        let base = currentLanguageCode.split(separator: "-").first.map(String.init)?.lowercased() ?? "en"
        let category: String
        switch base {
        case "ja", "zh": category = "other"
        case "fr": category = (count == 0 || count == 1) ? "one" : "other"
        default: category = count == 1 ? "one" : "other"
        }
        return plural[category] ?? plural["other"] ?? "⟦\(key)⟧"
    }

    private static func value(for key: String) -> Any? {
        let code = currentLanguageCode
        if let value = value(in: catalog(for: code), key: key) { return value }
        if code != defaultLanguageCode {
            return value(in: catalog(for: defaultLanguageCode), key: key)
        }
        return nil
    }

    private static func value(in catalog: [String: Any], key: String) -> Any? {
        var node: Any = catalog
        for component in key.split(separator: ".").map(String.init) {
            guard let dictionary = node as? [String: Any], let next = dictionary[component] else {
                return nil
            }
            node = next
        }
        return node
    }

    private static func normalizedLanguageTag(_ identifier: String) -> String {
        identifier.replacingOccurrences(of: "_", with: "-")
    }

    private static func languageRecord(for code: String) -> [String: Any]? {
        let normalized = normalizedLanguageTag(code)
        return availableLanguages.first {
            guard let candidate = $0["code"] as? String else { return false }
            return candidate.caseInsensitiveCompare(normalized) == .orderedSame
        }
    }

    private static func languageRecord(forPreferredIdentifier identifier: String) -> [String: Any]? {
        let normalized = normalizedLanguageTag(identifier)
        if let exact = languageRecord(for: normalized) { return exact }

        if let specific = availableLanguages.first(where: { record in
            guard let code = record["code"] as? String else { return false }
            return normalized.lowercased().hasPrefix(code.lowercased() + "-")
        }) { return specific }

        let base = normalized.split(separator: "-").first.map(String.init)?.lowercased() ?? ""
        if let generic = languageRecord(for: base) { return generic }

        if base == "zh" {
            let lower = normalized.lowercased()
            let traditional = lower.contains("-hant") || lower.contains("-tw") ||
                lower.contains("-hk") || lower.contains("-mo")
            if traditional { return languageRecord(for: "zh-Hant") }
            let simplified = lower == "zh" || lower.contains("-hans") ||
                lower.contains("-cn") || lower.contains("-sg")
            if simplified { return languageRecord(for: "zh-Hans") }
        }
        return nil
    }

    private static func catalog(for code: String) -> [String: Any] {
        lock.lock()
        defer { lock.unlock() }
        if let cached = catalogCache[code] { return cached }
        guard let file = languageRecord(for: code)?["file"] as? String else { return [:] }
        let name = URL(fileURLWithPath: file).deletingPathExtension().lastPathComponent
        let loaded = loadJSON(named: name) ?? [:]
        catalogCache[code] = loaded
        return loaded
    }

    private static func loadJSON(named name: String) -> [String: Any]? {
        let candidates = [
            Bundle.main.url(forResource: name, withExtension: "json", subdirectory: "locales"),
            Bundle.main.url(forResource: name, withExtension: "json")
        ]
        guard let url = candidates.compactMap({ $0 }).first,
              let data = try? Data(contentsOf: url),
              let object = try? JSONSerialization.jsonObject(with: data),
              let dictionary = object as? [String: Any] else {
            return nil
        }
        return dictionary
    }
}

@inline(__always)
func L(_ key: String) -> String {
    MosaicLocalization.text(key)
}

@inline(__always)
func LF(_ key: String, _ arguments: CVarArg...) -> String {
    String(format: MosaicLocalization.text(key),
           locale: Locale(identifier: MosaicLocalization.currentLanguageCode),
           arguments: arguments)
}
