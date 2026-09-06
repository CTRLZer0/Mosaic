import SwiftUI
import CoreGraphics

@MainActor
public protocol NSViewRepresentable: SwiftUI.View where Body == Never {
    associatedtype NSViewType: NSView
    func makeNSView(context: Context) -> NSViewType
    func updateNSView(_ nsView: NSViewType, context: Context)
    func _resetNSView(_ nsView: NSViewType, coordinator: Coordinator, destroy: () -> Void)
    static func dismantleNSView(_ nsView: NSViewType, coordinator: Coordinator)
    associatedtype Coordinator = Void
    func makeCoordinator() -> Coordinator
    func _identifiedViewTree(in nsView: NSViewType) -> SwiftUI._IdentifiedViewTree
    func sizeThatFits(_ proposal: SwiftUI.ProposedViewSize, nsView: NSViewType, context: Context) -> CGSize?
    func _overrideSizeThatFits(_ size: inout CGSize, in proposedSize: SwiftUI._ProposedSize, nsView: NSViewType)
    func _overrideLayoutTraits(_ layoutTraits: inout SwiftUI._LayoutTraits, for nsView: NSViewType)
    static func _modifyBridgedViewInputs(_ inputs: inout SwiftUI._ViewInputs)
    static var _invalidatesSizeOnConstraintChanges: Bool { get }
    static func _layoutOptions(_ provider: NSViewType) -> SwiftUI._PlatformViewRepresentableLayoutOptions
    typealias Context = NSViewRepresentableContext<Self>
    typealias LayoutOptions = SwiftUI._PlatformViewRepresentableLayoutOptions
}

@MainActor
public struct NSViewRepresentableContext<Representable> where Representable: NSViewRepresentable {
    public let coordinator: Representable.Coordinator
    public var transaction: SwiftUI.Transaction { SwiftUI.Transaction() }
    public var environment: SwiftUI.EnvironmentValues { SwiftUI.EnvironmentValues() }
    public init(coordinator: Representable.Coordinator) { self.coordinator = coordinator }
}

extension NSViewRepresentable where Coordinator == () {
    @MainActor public func makeCoordinator() -> Coordinator { () }
}

extension NSViewRepresentable {
    @MainActor public func _resetNSView(_ nsView: NSViewType, coordinator: Coordinator, destroy: () -> Void) { destroy() }
    @MainActor public static func dismantleNSView(_ nsView: NSViewType, coordinator: Coordinator) {}
    nonisolated public static func _makeView(view: SwiftUI._GraphValue<Self>, inputs: SwiftUI._ViewInputs) -> SwiftUI._ViewOutputs { fatalError("Mosaic NSViewRepresentable render bridge") }
    nonisolated public static func _makeViewList(view: SwiftUI._GraphValue<Self>, inputs: SwiftUI._ViewListInputs) -> SwiftUI._ViewListOutputs { fatalError("Mosaic NSViewRepresentable render bridge") }
    @MainActor public func _identifiedViewTree(in nsView: NSViewType) -> SwiftUI._IdentifiedViewTree { .empty }
    @MainActor public func sizeThatFits(_ proposal: SwiftUI.ProposedViewSize, nsView: NSViewType, context: Context) -> CGSize? { nil }
    @MainActor public func _overrideSizeThatFits(_ size: inout CGSize, in proposedSize: SwiftUI._ProposedSize, nsView: NSViewType) {}
    @MainActor public func _overrideLayoutTraits(_ layoutTraits: inout SwiftUI._LayoutTraits, for nsView: NSViewType) {}
    @MainActor public static func _modifyBridgedViewInputs(_ inputs: inout SwiftUI._ViewInputs) {}
    @MainActor public static var _invalidatesSizeOnConstraintChanges: Bool { false }
    @MainActor public static func _layoutOptions(_ provider: NSViewType) -> LayoutOptions { [] }
    @MainActor public var body: Never { fatalError("NSViewRepresentable has no body") }
}

@MainActor
public protocol NSViewControllerRepresentable: SwiftUI.View where Body == Never {
    associatedtype NSViewControllerType: NSViewController
    func makeNSViewController(context: Context) -> NSViewControllerType
    func updateNSViewController(_ nsViewController: NSViewControllerType, context: Context)
    func _resetNSViewController(_ nsViewController: NSViewControllerType, coordinator: Coordinator, destroy: () -> Void)
    static func dismantleNSViewController(_ nsViewController: NSViewControllerType, coordinator: Coordinator)
    associatedtype Coordinator = Void
    func makeCoordinator() -> Coordinator
    func _identifiedViewTree(in nsViewController: NSViewControllerType) -> SwiftUI._IdentifiedViewTree
    func sizeThatFits(_ proposal: SwiftUI.ProposedViewSize, nsViewController: NSViewControllerType, context: Context) -> CGSize?
    static var _invalidatesSizeOnConstraintChanges: Bool { get }
    static func _layoutOptions(_ provider: NSViewControllerType) -> SwiftUI._PlatformViewRepresentableLayoutOptions
    typealias Context = NSViewControllerRepresentableContext<Self>
    typealias LayoutOptions = SwiftUI._PlatformViewRepresentableLayoutOptions
}

@MainActor
public struct NSViewControllerRepresentableContext<Representable> where Representable: NSViewControllerRepresentable {
    public let coordinator: Representable.Coordinator
    public var transaction: SwiftUI.Transaction { SwiftUI.Transaction() }
    public var environment: SwiftUI.EnvironmentValues { SwiftUI.EnvironmentValues() }
    public init(coordinator: Representable.Coordinator) { self.coordinator = coordinator }
}

extension NSViewControllerRepresentable where Coordinator == () {
    @MainActor public func makeCoordinator() -> Coordinator { () }
}

extension NSViewControllerRepresentable {
    @MainActor public func _resetNSViewController(_ nsViewController: NSViewControllerType, coordinator: Coordinator, destroy: () -> Void) { destroy() }
    @MainActor public static func dismantleNSViewController(_ nsViewController: NSViewControllerType, coordinator: Coordinator) {}
    nonisolated public static func _makeView(view: SwiftUI._GraphValue<Self>, inputs: SwiftUI._ViewInputs) -> SwiftUI._ViewOutputs { fatalError("Mosaic NSViewControllerRepresentable render bridge") }
    nonisolated public static func _makeViewList(view: SwiftUI._GraphValue<Self>, inputs: SwiftUI._ViewListInputs) -> SwiftUI._ViewListOutputs { fatalError("Mosaic NSViewControllerRepresentable render bridge") }
    @MainActor public func _identifiedViewTree(in nsViewController: NSViewControllerType) -> SwiftUI._IdentifiedViewTree { .empty }
    @MainActor public func sizeThatFits(_ proposal: SwiftUI.ProposedViewSize, nsViewController: NSViewControllerType, context: Context) -> CGSize? { nil }
    @MainActor public static var _invalidatesSizeOnConstraintChanges: Bool { false }
    @MainActor public static func _layoutOptions(_ provider: NSViewControllerType) -> LayoutOptions { [] }
    @MainActor public var body: Never { fatalError("NSViewControllerRepresentable has no body") }
}

@MainActor
open class NSHostingController<Content>: NSViewController where Content: SwiftUI.View {
    public var rootView: Content
    public init(rootView: Content) {
        self.rootView = rootView
        super.init()
    }
}

@MainActor
open class NSHostingView<Content>: NSView where Content: SwiftUI.View {
    public var rootView: Content
    public required init(rootView: Content) {
        self.rootView = rootView
        super.init()
    }
}
