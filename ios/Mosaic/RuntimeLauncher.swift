import Foundation

enum LaunchOutcome {
    case runtimeUnavailable
    case launched
}

struct RuntimeLauncher {
    static func launch(_ app: GuestApp) -> LaunchOutcome {
        .runtimeUnavailable
    }
}
