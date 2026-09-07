/*
 * Mosaic — SwiftTerm terminal presentation adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * SwiftTerm itself remains MIT licensed and is tracked in docs/LICENSING.md.
 */
import Foundation
import UIKit
import SwiftTerm

@objc(MosaicTerminalSurfaceHost)
public protocol MosaicTerminalSurfaceHost: AnyObject {
    func mosaicTerminalSurface(_ surface: MosaicTerminalSurface, send data: Data)
    @objc optional func mosaicTerminalSurface(_ surface: MosaicTerminalSurface,
                                               resizedColumns columns: Int,
                                               rows: Int)
    @objc optional func mosaicTerminalSurface(_ surface: MosaicTerminalSurface,
                                               setTitle title: String)
    @objc optional func mosaicTerminalSurface(_ surface: MosaicTerminalSurface,
                                               openLink link: String)
    @objc optional func mosaicTerminalSurface(_ surface: MosaicTerminalSurface,
                                               copyToClipboard data: Data)
    @objc optional func mosaicTerminalSurfaceClipboardRead(_ surface: MosaicTerminalSurface) -> Data?
}

@MainActor
@objc(MosaicTerminalSurface)
public final class MosaicTerminalSurface: NSObject {
    @objc public weak var host: MosaicTerminalSurfaceHost?
    private let terminalView: MosaicSwiftTermView

    @objc public var view: UIView { terminalView }

    @objc public init(frame: CGRect) {
        terminalView = MosaicSwiftTermView(frame: frame)
        super.init()
        terminalView.surface = self
    }

    @objc public func feedData(_ data: Data) {
        terminalView.feedMosaicData(data)
    }

    @objc public func feedText(_ text: String) {
        terminalView.feedMosaicText(text)
    }

    @objc public func setInputAccessoryView(_ view: UIView?) {
        terminalView.inputAccessoryView = view
        terminalView.reloadInputViews()
    }

    @objc public func focus() {
        // Focusing must never move the terminal viewport. Full-screen TUIs
        // (Codex, vim, etc.) own yDisp/alternate-screen positioning; forcing
        // the scroll view to the bottom here hides their upper rows.
        _ = terminalView.becomeFirstResponder()
    }

    @objc public func synchronizeViewport() {
        terminalView.setNeedsLayout()
        terminalView.layoutIfNeeded()
        terminalView.clampViewportToTerminalWidth()
    }

    @objc public func currentColumns() -> Int {
        max(1, terminalView.terminalDimensions.cols)
    }

    @objc public func currentRows() -> Int {
        max(1, terminalView.terminalDimensions.rows)
    }

    @objc public func scrollToBottom() {
        let minimum = -terminalView.adjustedContentInset.top
        let maximum = max(
            minimum,
            terminalView.contentSize.height - terminalView.bounds.height
                + terminalView.adjustedContentInset.bottom
        )
        terminalView.setContentOffset(CGPoint(x: 0, y: maximum), animated: false)
    }

    @objc public func scrollPage(_ direction: CGFloat) {
        let minimum = -terminalView.adjustedContentInset.top
        let maximum = max(
            minimum,
            terminalView.contentSize.height - terminalView.bounds.height
                + terminalView.adjustedContentInset.bottom
        )
        let target = terminalView.contentOffset.y
            + direction * terminalView.bounds.height * 0.8
        terminalView.setContentOffset(
            CGPoint(x: 0, y: min(maximum, max(minimum, target))),
            animated: true
        )
    }
}

private final class MosaicSwiftTermView: TerminalView, TerminalViewDelegate {
    weak var surface: MosaicTerminalSurface?

    override init(frame: CGRect) {
        super.init(frame: frame)
        configureForMosaic()
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        configureForMosaic()
    }

    private func configureForMosaic() {
        terminalDelegate = self

        // Keep the terminal visually native to Mosaic/macOS rather than using
        // SwiftTerm's raw sample defaults. The neutral near-black background
        // reduces OLED bloom while preserving ANSI contrast and TrueColor.
        nativeForegroundColor = UIColor(white: 0.92, alpha: 1.0)
        nativeBackgroundColor = UIColor(white: 0.045, alpha: 1.0)
        selectedTextBackgroundColor = UIColor.systemBlue.withAlphaComponent(0.28)
        selectedTextForegroundColor = UIColor.white
        // The visual palette is dark, so advertise that semantic fact to
        // terminal applications as well. Modern TUIs query OSC 10/11 and the
        // color-scheme protocol before choosing dim/default text colors.
        updateColorScheme(.dark, notify: false)
        caretColor = UIColor.systemBlue
        caretTextColor = UIColor.white
        font = UIFont.monospacedSystemFont(ofSize: 14, weight: .regular)

        optionAsMetaKey = true
        allowMouseReporting = true
        backspaceSendsControlH = false
        // The viewport itself owns the terminal dimensions. Do not implement
        // visual padding with UIScrollView.contentInset: that makes the text
        // canvas draggable independently from the Mosaic window.
        alwaysBounceVertical = false
        alwaysBounceHorizontal = false
        bounces = false
        isDirectionalLockEnabled = true
        showsHorizontalScrollIndicator = false
        showsVerticalScrollIndicator = true
        indicatorStyle = .white
        scrollsToTop = false
        keyboardDismissMode = .interactive
        contentInsetAdjustmentBehavior = .never
        contentInset = .zero
        scrollIndicatorInsets = UIEdgeInsets(top: 4, left: 0, bottom: 4, right: 1)

        layer.backgroundColor = nativeBackgroundColor.cgColor
        accessibilityIdentifier = "mosaic.system-terminal.swiftterm"
    }


    override func layoutSubviews() {
        super.layoutSubviews()
        clampViewportToTerminalWidth()
    }

    func clampViewportToTerminalWidth() {
        // SwiftTerm intentionally uses UIScrollView for scrollback. Mosaic only
        // permits vertical history scrolling; the terminal grid is always
        // anchored to the window's horizontal viewport.
        if contentOffset.x != 0 {
            setContentOffset(CGPoint(x: 0, y: contentOffset.y), animated: false)
        }
    }

    func feedMosaicData(_ data: Data) {
        let bytes = [UInt8](data)
        feed(byteArray: bytes[...])
        // SwiftTerm renders from a frame snapshot. Under dense alternate-screen
        // updates (Codex and other TUIs), some dirty-row notifications can be
        // coalesced before the UIKit surface consumes the newest snapshot. A
        // selection change forced the missing refresh, making hidden text
        // suddenly appear. Explicitly dirty the frame after each host feed;
        // FrameDriver coalesces these requests to the display cadence.
        requestRedraw()
        setNeedsDisplay(bounds)
    }

    func feedMosaicText(_ text: String) {
        feed(text: text)
        requestRedraw()
        setNeedsDisplay(bounds)
    }

    func send(source: TerminalView, data: ArraySlice<UInt8>) {
        guard let surface else { return }
        surface.host?.mosaicTerminalSurface(surface, send: Data(data))
    }

    func sizeChanged(source: TerminalView, newCols: Int, newRows: Int) {
        guard let surface else { return }
        surface.host?.mosaicTerminalSurface?(surface,
                                             resizedColumns: newCols,
                                             rows: newRows)
    }

    func setTerminalTitle(source: TerminalView, title: String) {
        guard let surface else { return }
        surface.host?.mosaicTerminalSurface?(surface, setTitle: title)
    }

    func hostCurrentDirectoryUpdate(source: TerminalView, directory: String?) {}
    func scrolled(source: TerminalView, position: Double) {}

    func requestOpenLink(source: TerminalView, link: String, params: [String: String]) {
        guard let surface else { return }
        surface.host?.mosaicTerminalSurface?(surface, openLink: link)
    }

    func clipboardCopy(source: TerminalView, content: Data) {
        guard let surface else {
            UIPasteboard.general.setData(content, forPasteboardType: "public.utf8-plain-text")
            return
        }
        if surface.host?.mosaicTerminalSurface?(surface, copyToClipboard: content) == nil {
            UIPasteboard.general.setData(content, forPasteboardType: "public.utf8-plain-text")
        }
    }

    func clipboardRead(source: TerminalView) -> Data? {
        if let surface,
           let value = surface.host?.mosaicTerminalSurfaceClipboardRead?(surface) {
            return value
        }
        return UIPasteboard.general.data(forPasteboardType: "public.utf8-plain-text")
    }

    func rangeChanged(source: TerminalView, startY: Int, endY: Int) {}
}
