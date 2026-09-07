# SwiftTerm is an MIT-licensed terminal emulator frontend used by Mosaic.
# Keep it in a separate Swift module so Mosaic-specific PTY/process logic does
# not become coupled to third-party implementation details.
set(MOSAIC_SWIFTTERM_ROOT "${CMAKE_SOURCE_DIR}/third_party/SwiftTerm")
if(NOT EXISTS "${MOSAIC_SWIFTTERM_ROOT}/LICENSE")
    message(FATAL_ERROR "SwiftTerm submodule missing; run git submodule update --init third_party/SwiftTerm")
endif()

file(GLOB MOSAIC_SWIFTTERM_CORE_SOURCES CONFIGURE_DEPENDS
    "${MOSAIC_SWIFTTERM_ROOT}/Sources/SwiftTerm/*.swift")
file(GLOB MOSAIC_SWIFTTERM_APPLE_SOURCES CONFIGURE_DEPENDS
    "${MOSAIC_SWIFTTERM_ROOT}/Sources/SwiftTerm/Apple/*.swift")
file(GLOB MOSAIC_SWIFTTERM_METAL_SOURCES CONFIGURE_DEPENDS
    "${MOSAIC_SWIFTTERM_ROOT}/Sources/SwiftTerm/Apple/Metal/*.swift")
file(GLOB MOSAIC_SWIFTTERM_IOS_SOURCES CONFIGURE_DEPENDS
    "${MOSAIC_SWIFTTERM_ROOT}/Sources/SwiftTerm/iOS/*.swift")

# Build a Mosaic-specific copy of the iOS TerminalView so finger taps can
# activate both OSC-8 and implicitly detected URLs. Keep the pinned upstream
# submodule pristine and apply the small MIT-compatible customization only to
# the generated build source.
set(MOSAIC_SWIFTTERM_IOS_VIEW_SOURCE
    "${MOSAIC_SWIFTTERM_ROOT}/Sources/SwiftTerm/iOS/iOSTerminalView.swift")
set(MOSAIC_SWIFTTERM_PATCHED_DIR "${CMAKE_CURRENT_BINARY_DIR}/SwiftTermMosaic")
set(MOSAIC_SWIFTTERM_PATCHED_IOS_VIEW
    "${MOSAIC_SWIFTTERM_PATCHED_DIR}/iOSTerminalView.swift")
file(READ "${MOSAIC_SWIFTTERM_IOS_VIEW_SOURCE}" _mosaic_swiftterm_ios_view)
set(_mosaic_link_tap_original [=[
        let tapHit = calculateTapHit(gesture: gestureRecognizer).grid
        if let result = linkForClick(at: tapHit, hasCommandModifier: commandActive) {
            terminalDelegate?.requestOpenLink(source: self, link: result.link, params: result.params)
            return
        }
]=])
set(_mosaic_link_tap_custom [=[
        let tapHit = calculateTapHit(gesture: gestureRecognizer).grid
        if let result = linkForClick(at: tapHit, hasCommandModifier: commandActive) {
            terminalDelegate?.requestOpenLink(source: self, link: result.link, params: result.params)
            return
        }
        // Mosaic is touch-first on iPad: a plain URL must be tappable even
        // when there was no prior pointer-hover state. SwiftTerm already owns
        // the URL matcher, so reuse it rather than maintaining a second parser.
        if linkReporting == .implicit,
           let link = withTerminal({ terminal in
               terminal.link(at: .buffer(tapHit), mode: .explicitAndImplicit)
           }) {
            terminalDelegate?.requestOpenLink(source: self, link: link, params: [:])
            return
        }
]=])
string(FIND "${_mosaic_swiftterm_ios_view}" "${_mosaic_link_tap_original}" _mosaic_link_tap_offset)
if(_mosaic_link_tap_offset EQUAL -1)
    message(FATAL_ERROR "SwiftTerm iOS tap customization no longer matches pinned upstream source")
endif()
string(REPLACE "${_mosaic_link_tap_original}" "${_mosaic_link_tap_custom}"
       _mosaic_swiftterm_ios_view "${_mosaic_swiftterm_ios_view}")
file(MAKE_DIRECTORY "${MOSAIC_SWIFTTERM_PATCHED_DIR}")
file(WRITE "${MOSAIC_SWIFTTERM_PATCHED_IOS_VIEW}" "${_mosaic_swiftterm_ios_view}")
list(REMOVE_ITEM MOSAIC_SWIFTTERM_IOS_SOURCES "${MOSAIC_SWIFTTERM_IOS_VIEW_SOURCE}")
list(APPEND MOSAIC_SWIFTTERM_IOS_SOURCES "${MOSAIC_SWIFTTERM_PATCHED_IOS_VIEW}")
# SwiftTerm's SwiftPM target intentionally compiles its Mac directory on Apple
# platforms as well; a few shared stubs (notably AccessibilityService) live
# there and the actual AppKit implementations are protected by os(macOS).
file(GLOB MOSAIC_SWIFTTERM_MAC_SOURCES CONFIGURE_DEPENDS
    "${MOSAIC_SWIFTTERM_ROOT}/Sources/SwiftTerm/Mac/*.swift")

add_library(SwiftTerm STATIC
    ${MOSAIC_SWIFTTERM_CORE_SOURCES}
    ${MOSAIC_SWIFTTERM_APPLE_SOURCES}
    ${MOSAIC_SWIFTTERM_METAL_SOURCES}
    ${MOSAIC_SWIFTTERM_IOS_SOURCES}
    ${MOSAIC_SWIFTTERM_MAC_SOURCES}
    "${CMAKE_CURRENT_SOURCE_DIR}/src/terminal/swiftterm/generated/SwiftTermBuildInfo.swift"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/terminal/swiftterm/generated/SwiftTermTerminfo.swift")
set_target_properties(SwiftTerm PROPERTIES
    Swift_MODULE_NAME SwiftTerm
    XCODE_ATTRIBUTE_PRODUCT_MODULE_NAME "SwiftTerm"
    XCODE_ATTRIBUTE_SWIFT_VERSION "6.0"
    XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET "14.0")

add_library(mosaic_swiftterm ALIAS SwiftTerm)
